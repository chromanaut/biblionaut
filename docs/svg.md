# Drawings

A book can contain a drawing in SVG format, and `draw/` renders it.
The renderer parses the file's tags and computes where each shape goes.
It reads each shape's outline, which SVG writes as path data (the `d` attribute of a `<path>`), and flattens the outline into straight line segments in pixel coordinates.
It then fills the area those segments enclose with a gray, one strip of the picture at a time.
It supports shapes and their fills, shapes that are defined once and reused in many places as well as shapes written where they are drawn, and strokes of some width along an outline.
It does not render text or embedded images: the drawing comes out without them, and the renderer reports that the drawing contains them.

This document describes the parts from the inside out: path data first, then filling an outline and stroking one, then rendering a whole file.

The device's processor has no floating-point unit, so all of this code uses fixed-point integer arithmetic (`draw/fixed.h`).
A position counts 4096ths of a drawing unit or of a pixel.
A scale factor counts 1,048,576ths, a sine counts 2^30ths, and an angle is a fraction of a full turn.
The code computes sines, cosines, and the angle of a point with shifts and additions (CORDIC).
The bit width of the largest coordinate magnitude gives the shift that scales the point for the angle calculation.
The integer square root starts at the highest bit of the result, which the bit width of the input determines.
No calculation can overflow: a result too large for its type saturates at the largest value that fits, and the code reports this to the caller.

- `SvgPathReader` (`draw/svg_path.h`) parses path data and passes the commands it finds to a `PathSink`.
  The caller supplies the data in pieces of any size, split at any byte, so a path never has to be in memory all at once: a path in a book can be several megabytes long.
  The commands the sink receives are simpler than the commands in the source.
  `SvgPathReader` converts every relative coordinate to an absolute one, splits a command with several sets of parameters into one command per set, and supplies the control point that the shorthand curve commands omit.
- `ParseSvgTransform` (`draw/svg_transform.h`) parses a `transform` attribute, a list of `matrix`, `translate`, `scale`, `rotate`, `skewX`, and `skewY`, into a single matrix.
- `PathFlattener` (`draw/flatten.h`) is a `PathSink` that transforms each point by a matrix and flattens each curve into line segments.
  It uses as many segments as it needs so that none lies further from the curve than a tolerance, which is a quarter of a pixel unless the caller sets another.
  It passes each segment to a `LineSink` as soon as it computes it, and keeps none.
  When the caller passes it the part of the picture that is being drawn (`KeepTo()`), it emits a curve that lies wholly above, below, or to one side of that part as a single segment, which does not change any pixel drawn there.
- **Arcs**: the flattener draws an arc as SVG defines it, whatever the matrix does to it.
  If the radii are too short to reach from one endpoint to the other, it scales them up until they are just long enough, and an arc with a zero radius is a straight line.
  It draws an arc so shallow that it stays within the tolerance of a straight line as that line, so a radius of any size is harmless: an arc in a book can have a radius many digits long.
- **Memory**: on the device the path reader is 176 bytes and the flattener 128 bytes, and flattening a curve uses about half a kilobyte of stack.
  The path reader and the flattener allocate nothing, and their memory does not grow with the length of the path.
- **Flash**: 19 KB, as compiled for the device.
- **Speed**: not measured on a device.
- **Bad input**: the path reader does not trust the data.
  Whatever bytes the data contains, reading ends with a status.
  When path data contains an error, the path reader passes on every command before the one with the error and nothing after it, as SVG requires.
  `ErrorOffset()` reports where the error is.
- **What a call can cost**: the data cannot make a call take long.
  The path reader examines each byte once, and its `Step()` returns as soon as it has passed the sink the number of commands that the caller requested, or one more.
  Whatever its parameters, one command produces one line segment, a curve of at most 1,024 segments, or an arc of at most 32,768.
  So a caller that reads a path one piece at a time decides how much one piece may draw.
- **Limits**: a position has a resolution of 1/4096 and a range of ±524,287, and a scale factor has a range of ±2,047.
  The code clamps a number beyond its range to the range's end, and reports that it did.
  It applies a number's exponent to the digits as written before it clamps, so `99999999999e-9` is just under 100.
  It keeps the first 22 significant digits, enough for ten whole digits and twelve fractional places.
  Leading zeros move the decimal point without using up those digits, so `0.0000000000001e14` gives 10.
- **Precision**: every segment is within the tolerance of its curve.
  A matrix's coefficients are exact to one part in a million, so the far edge of a drawing 32,000 units wide lands within a fiftieth of a pixel of its true position.
  When a path uses relative coordinates, the path reader accumulates them with far more precision than a position holds, so thousands of small relative moves still end at the right point.

`bn-svg` runs the same code on the desktop.
Given path data in a file, it prints each command with its parameters as absolute coordinates, and under each command the line segments it produced, in pixels:

```
./build/host/tools/svg/bn-svg path outline.d --transform 'scale(2)'
```

```
M 10.0000 20.0000
 m 20.0000 40.0000
L 40.0000 20.0000
 l 80.0000 40.0000
A 15.0000 15.0000 0.0000 0 1 10.0000 20.0000
 l 79.4180 45.8796
 l 77.7161 51.4802
 l 74.9592 56.6436
 l 71.2129 61.2129
 l 66.6436 64.9592
 l 61.4800 67.7161
 l 55.8792 69.4177
 l 49.9990 69.9995
 l 44.1191 69.4175
 l 38.5188 67.7156
 l 33.3552 64.9587
 l 28.7861 61.2124
 l 25.0396 56.6431
 l 22.2830 51.4797
 l 20.5811 45.8794
 l 20.0000 40.0000
Z
 z
4 commands, 17 lines, 27 bytes
```

The input is `M10 20h30a15 15 0 0 1-30 0z`, a line and half a circle.
`--tolerance` sets the largest distance a segment may lie from its curve, `--pieces` passes the data to the path reader a few bytes at a time, and `--count` prints only the last line.

The unit tests compare the fixed-point arithmetic with floating point.
They compare sines and angles with the C library's, and they compare the segments produced for curves, and for arcs of every shape, with the true curve, computed from the formula that defines it.
An end-to-end test (`tests/e2e/svg_tool.py`) compares `bn-svg` with a second path-data parser that shares none of its code, written in Python with regular expressions.
It generates random paths in every form that SVG allows, and requires the commands to match and the segments to lie within the tolerance of the true curves.

## Filling an outline

`Filler` (`draw/fill.h`) is a `LineSink`, so the flattener passes its line segments straight to it.
Given the segments of a shape, the filler draws the shape in a gray over a strip of a picture, which holds one byte per pixel.
Edges are antialiased: a pixel that the outline crosses receives the gray in proportion to the shape's coverage of that pixel.

- **How it works**: the filler keeps no outline.
  As each segment arrives, the filler adds it into a row of cells, one cell per pixel.
  The segment adds its contribution to the coverage of the pixels it crosses and of every pixel to their right.
  Summing the cells along a row then yields how much of each pixel the outline has gone around, in 256ths, counted once for each time around, and the fill rule converts that into coverage.
  The filler supports both of SVG's fill rules, `nonzero` and `evenodd`.
- **Memory**: the strip determines the memory, not the drawing.
  In addition to the strip itself, the cells occupy two bytes per pixel and four bytes per row: 30,848 bytes for 32 rows of 480 pixels.
  An outline of 100,000 segments needs no more memory than an outline of three.
  The object is 68 bytes on the device.
- **Strips**: the caller draws a picture taller than the available memory as several strips, and reads the drawing once for each strip.
  The result is the same, byte for byte, however the picture is divided into strips.
- **Compositing**: the filler draws a shape over whatever the strip already holds, and with an opacity below full (255), what lies underneath shows through.
- **Segments outside the strip**: segments may lie anywhere.
  The filler skips a segment above or below the strip, a segment to the right of it changes nothing, and a segment to the left of it contributes only through its vertical extent.
- **Clipping**: the caller can pass `Fill()` a clip rectangle within the picture.
  The filler draws nothing outside it, and a pixel that an edge of the rectangle crosses keeps its coverage scaled by the fraction of the pixel that lies inside the rectangle.
  The renderer uses this to clip the contents of an `svg` element to the edges of that `svg`.
  The filler draws a pixel that lies wholly inside the rectangle as if there were no clip, with no extra computation: every drawing placed by quarter turns has a clip rectangle the size of its picture, so this applies to nearly every pixel drawn.
- **Gradients**: the caller can pass `Fill()` a `GrayRamp` instead of a single gray.
  The ramp holds the position along the ramp of the center of the picture's first pixel, how much that position increases for each pixel to the right and for each pixel down, and up to eight stops.
  Each stop is a position along the ramp with a gray and an opacity.
  Between two stops the gray changes linearly from one to the other, and two stops at the same position make a hard step.
  Beyond the ends, the ramp uses the end stop's gray (pad), repeats the ramp in alternating directions (reflect), or repeats it from its start (repeat).
  That makes it a linear gradient.
  Each pixel costs a few additions, a search through the stops, and a multiplication.
  The ramp is 208 bytes.
- **What a call can cost**: wherever a segment runs, it updates no more cells than `MostCellsPerLine()`, which is a little more than the strip's width plus four for each of its rows.
  `Fill()` visits each pixel of the strip at most once.
- **Limits**: a strip is at most 16,384 pixels wide and 16,384 rows high.
  The filler accumulates coverage for each pixel as a whole, without knowing which part of the pixel is covered.
  That is exact where one edge of a shape crosses the pixel, or a corner, or the edge between two overlapping parts.
  It is inexact only near a point where an outline crosses itself within the pixel or runs twice along the same edge: a shape drawn twice in one outline comes out with a heavier edge.
  A cell cannot count a winding number above 127 in the same direction.
- **Precision**: the filler places segments to 1/256 of a pixel, and a pixel's coverage comes out within 3/255 of the area of the shape that lies in it.
  The remaining error comes from the flattener's tolerance.
  An engraving that is a single outline of 2.4 MB and 102,891 commands shows how large that error is.
  The comparison draws it 480 pixels wide and compares it with the same drawing rendered at eight times the size by `rsvg-convert` and downsampled by averaging.
  At a tolerance of a quarter of a pixel, the worst pixel is off by 57/255 and the average by 2.0.
  At an eighth, they are off by 29 and 1.1, at a sixteenth by 13 and 0.5, and at a fiftieth by 5 and 0.3.
  `rsvg-convert`'s own rendering at that size is off by 34 and 1.8.
  So a drawing with antialiased edges needs a finer tolerance than the flattener's default of a quarter of a pixel.
- **Flash**: 7 KB, as compiled for the device.
- **Speed**: not measured on a device.
  At a tolerance of a quarter of a pixel, that engraving flattens to 139,129 segments, which update cells 495,500 times.
  When the picture is drawn in strips, the caller reads the whole outline again for each strip, and a curve outside a strip still costs one segment: in 22 strips of 33 rows the total is 1,957,022 segments.

`bn-svg fill` fills path data into a picture, in strips of the number of rows given, and prints what that cost:

```
./build/host/tools/svg/bn-svg fill outline.d --size 100x80 --transform 'scale(2)' --rows 16 --out outline.pgm
```

```
100 by 80 in 5 strips of 16 rows: 4 commands, 49 lines and 200 cell updates in all, 3264 bytes of cells
```

The input is the same path as above, and the output picture is a PGM file.
`--rule` chooses `nonzero` or `evenodd`, `--gray` sets the fill's gray, and `--opacity` sets how much of what lies underneath shows through.

The unit tests compare each pixel with the coverage it should have, computed in two other ways.
For convex shapes, they clip the shape to the pixel and measure the area that remains.
For self-intersecting shapes, they sample a grid of points in each pixel.
The tests also require the same picture however it is divided into strips, with or without `KeepTo()`.
The end-to-end test fills random shapes made of lines, curves, and arcs, and compares `bn-svg`'s pictures with a second filler written in Python.
That filler flattens the outline very finely and runs several scanlines through each row of pixels to find which parts of each scanline lie inside the shape.

## Stroking an outline

`Stroker` (`draw/stroke.h`) draws a stroke of a given width along an outline.
Like the filler, it is a `LineSink`.
A flattener with no matrix passes it the outline's line segments in the coordinates the path was written in.
The stroker passes the outline of the stroke through a second flattener, with the outline's matrix, to the filler, which fills it with the nonzero rule.
So the stroke has the width SVG specifies in the outline's own coordinate system, and a matrix that scales one axis more than the other makes the stroke wider in one direction than the other, as SVG requires.

- **How it works**: the stroker turns each segment of the outline into a piece as wide as the stroke.
  At each corner between two segments it adds a piece that fills the corner's outer side as `stroke-linejoin` specifies: a miter, a round join, or a bevel.
  A miter extends as far as `stroke-miterlimit` allows, and the stroker draws a bevel beyond that.
  Where the outline turns straight back on itself, a round join is half a circle, whatever the caps are, and a miter or a bevel adds nothing.
  At each open end it adds a cap as `stroke-linecap` specifies: butt, round, or square.
  A subpath of zero length becomes a dot if its caps are round or square.
  Every piece has the same winding direction, so that the nonzero rule fills overlapping pieces as one shape.
  `stroke-dasharray` and `stroke-dashoffset` divide the stroke into dashes, each with its own caps, and the stroker draws a corner within a dash as a join.
  The stroker approximates a round join, cap, or dot by a polygon whose sides each span at most a sixty-fourth of a full turn: for a stroke 100 pixels wide, the sides lie at most 0.06 of a pixel inside the true circle.
- **Where pieces meet**: the filler counts a pixel twice where the edges of two overlapping pieces cross it (see its limits, above).
  To avoid that, the pieces of two segments that meet both end along the line that bisects the corner, and share that edge, and the join's own piece shares its edges with both of them.
  So along an outline no pieces overlap, and the filler counts every pixel once.
  A stroke 12 pixels wide around a circle 40 pixels across, given as the 64 segments that the curve flattens to, is within 0.012 of each pixel's correct coverage; pieces that overlapped at every corner would make its inner edge up to 0.35 too dark.
  The exception is a corner too sharp for the segments beside it, where the bisector would extend past the midpoint of either segment.
  There the pieces end square and overlap on the inner side of the corner.
  At such corners, and where a stroke crosses itself, the pixels where edges cross come out darker than they should, and never lighter.
- **A closed subpath with dashes**: where the subpath ends within a dash and begins within one, the two are one dash, with a join and no caps where the subpath begins and ends.
  A dash longer than the whole subpath is drawn as the subpath without dashes.
  SVG 2's algorithm for the shape of a stroke gives each dash its own caps, there as elsewhere; `rsvg-convert` and Skia, the library that Chrome draws with, join the two, and the stroker does as they do.
  A dash that begins or ends exactly at a corner of the outline, or exactly where a closed subpath begins, has a cap there, and the stroker draws no join at that corner.
- **Memory**: the stroker keeps only the first and last segments of the current dash or subpath, until it knows how that begins and ends, and the first segment of a subpath's first dash, until the subpath ends.
  The object is 400 bytes on the device, and its code 10 KB.
- **What a call can cost**: one segment passed to the stroker becomes at most 40 segments (`kMostLinesPerLine`), and the end of a dash or of a subpath at most 117 (`kMostLinesPerEnd`).
  The stroker begins at most 4,096 dashes in one outline (`kMostDashesPerOutline`).
  Beyond that the stroke is solid, and the stroker reports it, so that a dash pattern too fine to see cannot demand endless work.

The unit tests draw strokes through the filler and compare them with the expected stroke, computed another way.
For round joins and caps, the expected stroke is every point within half the stroke width of the outline, sampled at 256 points in each pixel.
For the other joins and caps, the tests compute the shape of each corner and end.
For random outlines that cross themselves and turn sharply between short segments, no pixel comes out lighter than expected by more than the reference method can resolve.

## A whole file

`SvgRenderer` (`draw/svg_render.h`) renders an SVG file into a strip of a picture.
The caller passes it the file's bytes one piece at a time, and a `Filler` set up for the strip.
Drawing into a `Filler`, the renderer reads the file from start to end once for each strip; a `SpoolWriter` in its place keeps the whole drawing instead ([The drawing spool](drawing-spool.md)).
It keeps none of the file from one strip to the next, and within a strip it keeps only what the file defines for later use.

- **Tags**: `SvgTagReader` (`draw/svg_tags.h`) parses as much of XML as a drawing needs.
  The expat library, which parses a book's other XML, holds a whole tag in memory at once, and a drawing can have a tag of several megabytes: the outline of an engraving is a single attribute, and so is an embedded image in a cover.
  So this reader passes an attribute's value on in pieces as it arrives, and keeps none of it.
  A piece is at most 512 bytes (`kLongestPiece`), however much input the tag reader has at once.
  The renderer consumes the front of a piece and hands the rest back, and without that limit the tag reader would scan the rest again on every call.
  On the X4, with the renderer reading 8 KB at a time, an engraving of 3.5 MB takes 7.0 s to render with the limit and 9.6 s without it.
  The tag reader handles elements and attributes, the five predefined entities, numeric character references, and CDATA sections, and skips comments, processing instructions, and a document type declaration, with the comments and processing instructions inside its square brackets.
  It does not check that an end tag matches its element's name, and an entity that a file declares for itself expands to nothing.
- **Style sheets** (`draw/svg_sheet.h`): `SvgSheetReader` parses the text of a `<style>` element as it arrives, in pieces split anywhere.
  For each rule it reports the selectors, then each declaration, then the end of the rule.
  The style sheets inside the drawings in books select by class (`.st0`) or by element name (`path`), so those are the selectors it supports.
  It skips a whole rule that has any other selector, as CSS skips a rule with a selector it does not understand, and it skips `@` rules too.
  It skips comments outside strings, and the `<!--` that a sheet is written inside.
  It holds one rule's selectors and one declaration at a time, and is 400 bytes on the device.
- **Declarations** (`draw/svg_declarations.h`): `SvgDeclarationReader` parses `name: value` declarations a byte at a time.
  `SvgSheetReader` parses the declarations of a rule with it, and the renderer those of a `style` attribute, so a declaration means the same in both places.
  A semicolon inside a string or parentheses does not end a declaration.
  It skips a declaration that has a block (`{ ... }`) in it, and continues after the block, as CSS does.
  A name has at most 32 bytes and a value at most 192, and each reader reports a longer one in its own way: the sheet reader as something it dropped, and the renderer as a bad value if it knows the property.
  The caller provides the memory for the value, so that the renderer can use the memory that holds any other attribute's value.
  The object is 48 bytes on the device.
- **Size** (`draw/svg_size.h`): `SvgSizeReader` reads the `width`, the `height`, and the `viewBox` of a file's first tag from the items that `SvgTagReader` reports, and is 256 bytes on the device.
  The renderer fits a drawing to the size that it reads, and the importer records that size for the drawing ([Pictures](pictures.md#a-pictures-size)).
  The importer reads the size without the renderer, so the memory that it reserves for reading pictures' sizes does not have to hold one.
- **Attribute values** (`draw/svg_values.h`): the code parses a length in any SVG unit and a list of lengths, a color, a paint, an opacity, a `viewBox`, and the `preserveAspectRatio` that fits a `viewBox`.
  A color is `#rgb` or `#rrggbb`, `rgb()`, or one of the 147 color keywords of SVG 1.1 or `rebeccapurple`, in letters of either case.
  The code does not parse `hsl()` or CSS's other color functions, nor the names of a system's colors.
  SVG ignores a color that is not valid, so a shape with such a `fill` or `stroke` keeps the paint it inherits: a black fill and no stroke, unless an element around it sets another.
  The renderer reports the value (`SvgLeftOut::kBadValue`).
  `ParseSvgColour` converts a color to its luma, with the ITU-R BT.601 weights applied to the color's stored components: 0.299 of its red, 0.587 of its green, and 0.114 of its blue.
- **What it draws**:
  - `svg`, `g`, `a`, and `switch` are groups.
    Each has a `transform` and paint properties, which the elements inside inherit unless they set their own.
    A `transform` of `none` moves nothing.
    An element whose `transform` cannot be parsed is drawn as if it had none, as SVG 2 (section 4.2) requires, and the renderer reports the value.
    The renderer does not draw an element whose `transform` is longer than 192 bytes, since it cannot tell where the element belongs, and reports that too.
  - `path`, `rect` (with rounded corners), `circle`, `ellipse`, `polygon`, and `polyline` are shapes.
    The renderer fills them as `fill`, `fill-rule`, `fill-opacity`, and `opacity` specify, each written as an attribute, in a `style` attribute, or in a rule of the drawing's style sheet.
    An `ellipse` with only one of `rx` and `ry` is a circle of that radius, and a `rect` with only one has round corners of that radius.
    A negative radius counts as one that is not given.
  - A rule overrides an attribute, and `style` overrides a rule.
    Between rules, a class selector overrides an element name, and a later rule overrides an earlier one.
    A declaration with `!important`, in a rule or in `style`, overrides every declaration without it.
    Between two that have it, the same order applies: `style` overrides a rule, and a class selector overrides an element name.
    SVG 2 (section 6.6) allows `!important` only in a declaration, so it makes the value of an attribute such as `fill` invalid.
    A declaration in `style` or in a rule whose value is not valid overrides nothing: whatever else sets the same property applies, such as an earlier color that the sheet gives for programs that do not know a newer one.
    The renderer reports the value, for a rule once it draws an element that the rule selects.
    The exception is a `stroke-dasharray` that the renderer cannot read, which makes the stroke solid.
    `initial` stands for a property's initial value, and `unset` for its parent's value if SVG inherits the property and for its initial value otherwise.
    `revert` stands for the value a property has where the drawing styles nothing, which is the same as `unset` for all but the `overflow` of a nested `svg`.
    In a `style` attribute, `revert-layer` undoes earlier declarations of the same property in that attribute and leaves the rule or the presentation attribute in effect.
  - The renderer accepts property names in either case in a `style` attribute and skips comments (`/* ... */`) outside quoted strings.
    In both a sheet and a `style` attribute a comment keeps the words on its two sides separate, so `inline/**/flex` reads as two keywords.
    A comment can separate the dot of a class selector from its name, so `./**/a` is `.a`.
    The reader never joins parts of a name, `<!--` or `-->` across a comment.
    Within a string it keeps comment markers, semicolons, and parentheses as written.
    An attribute's own name is XML's, which distinguishes the cases.
  - A rule selects by the first 64 bytes of an element's `class`.
    The renderer ignores a name that ends beyond them, and reports it in a file with a style sheet.
  - A style sheet applies to what comes after it in the file.
    The renderer reads the file once per strip and reports a sheet that comes after a shape or could style a gradient stop it already read.
    Among such rules it counts one that sets `color`, once a stop it has read uses `currentColor`.
  - The renderer strokes shapes and `line` elements as `Stroker` strokes an outline (above), as `stroke`, `stroke-width`, `stroke-opacity`, `stroke-linejoin`, `stroke-linecap`, `stroke-miterlimit`, `stroke-dasharray`, and `stroke-dashoffset` specify, written in any of the same three ways.
    It draws the stroke over the fill.
  - `color:currentColor` takes the parent element's color and alpha, just as `color:inherit` does.
    An explicit `opacity:inherit` takes the parent's own opacity before the renderer multiplies it by the opacities of the enclosing groups.
  - `display` and `visibility` hide elements.
    The renderer accepts a `display` of one keyword or several (`inline flow-root`).
    `display:none` hides the element and all its children.
    `display:contents` hides a shape or the outermost `svg`.
    For a group, a nested `svg`, or a `use`, the renderer draws the children with the paint they inherit but skips the container's placement, clipping, and opacity.
  - An `svg` inside another has its own position, size, and `viewBox`, and the renderer clips its contents to its edges unless its `overflow` allows them to show outside.
    A nested `svg` takes its parent's `overflow` only when it specifies `inherit`, and `revert` clips it.
    Where `overflow` specifies one value for each direction, the renderer clips to all four edges unless both values let the contents show.
  - The renderer fits the whole drawing to the picture by its `viewBox` and `preserveAspectRatio`, and draws nothing outside the picture, whatever its `overflow` specifies, unless `PlaceOn()` turns the picture by other than a multiple of a quarter turn.
    When the caller places the picture in a larger one, as the viewer places it on the page, the drawing covers its own area and no more.
  - The renderer draws nothing of a drawing whose fit needs a scale or a position beyond what a matrix holds ("Limits", above), and reports the number.
    A square `viewBox` a hundredth of a unit across, drawn into a 40 by 40 pixel picture, needs a scale of 4,000, about twice the largest a matrix holds.
    With the default `meet` fit, only the smaller of the two scales needs to fit in the matrix.
    The renderer leaves out a nested `svg` in the same way, and draws the rest of the drawing.
- **Definitions**: `use` draws an element that `defs` or a hidden group holds.
  The renderer translates the element by the `use` element's `x` and `y` and then applies the `use` element's `transform`, so `x` and `y` are in the coordinates that the `transform` sets up.
  It paints the element with the `use` element's paint properties wherever the element sets none of its own.
  The renderer draws a `symbol` only through a `use`, as an `svg` of the size that the `use` specifies.
  The symbol instance always has `display:inline`, whatever the file specifies for the `symbol`.
  A formula uses definitions this way: it holds the outline of each glyph once in `defs`, and a `use` wherever the glyph appears.
  The renderer must keep a definition until it is used, and that is the only memory here whose size the file determines, so the caller provides that memory (`KeepDefinitionsIn()`).
  The renderer copies the tags inside `defs` into it as the bytes go by, exactly as written, with eight extra bytes for each element that has an `id`.
  It copies neither the text between the tags nor, for an element that it never draws, the value of any attribute but the `id`.
  So a font inside a style sheet, an `image`, or a drawing program's `metadata` takes none of the room that the rest needs, however long it is.
  The renderer keeps each rule of a style sheet, inside `defs` or not, as a record in the same memory.
  The renderer fills that memory in the order of the file, so what fits does not depend on how the file is divided into pieces.
  For a `use`, the renderer reads the element again from the copy, with a separate tag reader, as if the element stood where the `use` does.
  SVG lets a `use` refer to an element inside a group that `display` hides, so the renderer copies the contents of a hidden group as it does those of `defs`.
  It stops once a quarter of the memory is in use (`kHiddenShare`), so that a hidden layer of a drawing leaves most of the memory for `defs`, style sheets, and gradients.
  The drawings in books keep less than 24 KB of definitions.
  What they read again for a strip is far less than the limit of a megabyte (below).
  A `use` of an element that its own `display` hides draws nothing, as SVG requires.
  There are three limits, each reported and none a failure:
  - A `use` can refer only to an element inside `defs` or a hidden group that comes before it, by `#` followed by its `id`.
  - The renderer does not draw an element where it is used if the element did not fit in the memory, or if it is a named element nested inside more than eight other named elements.
  - The renderer reads at most a megabyte of definitions again for one strip, and follows a `use` inside another at most four deep, so that a few kilobytes of elements that use each other cannot demand hours of work.
- **Gradients**: the renderer draws a `fill` of `url(#name)` that refers to a `linearGradient` earlier in the file, inside `defs` or not, as a linear gradient.
  The renderer computes each pixel's gray from where the pixel's center lies along the gradient.
  The gradient's endpoints and its transform can be anything, in the shape's bounding box or in the user space the shape is drawn in.
  A gradient inherits whatever it does not set itself, its stops included, from the gradient that its `href` refers to, and through it from the gradient that one refers to.
  Any of them may be a `radialGradient`, which passes on its stops, its units, its transform, and its spread method.
  At most one of them may come later in the file than the gradient that refers to it: the renderer looks for that one when it fills a shape.
  Where the renderer does not find a gradient that an `href` refers to, it draws what the gradient has without it, and reports it.
  A stop's `stop-color` and `stop-opacity` are written as attributes, in a `style` attribute, or in a rule of the style sheet that selects the stop by its class or by the name `stop`, with the same precedence as a shape's paint.
  A `stop-color` of `currentColor` is the stop's own `color` if it sets one, and otherwise the `color` of the innermost group that the renderer is drawing where the gradient is written.
  The renderer does not read a `color` set on the `linearGradient` element or on `defs`.
  On a stop, `color:inherit` restores the group's color and alpha, and `inherit` on `stop-color` or `stop-opacity` restores black or full opacity, respectively.
  The renderer keeps each gradient in the memory for definitions, as a record of 13 bytes, its name, four bytes per stop, nine bytes for each end that is set, and 24 bytes for a transform.
  In SVG a shape's bounding box encloses the shape itself; here it encloses the outline's points and its curves' control points, so it can be a little larger where a curve does not reach its control points.
- **What it leaves out**, each of which the report lists (`SvgReport`): text, images, radial gradients and patterns (and a stroke painted with any gradient), style sheet content that the sheet reader does not support, clip paths, masks, filters, and markers.
  CSS can also set what the renderer reads only from attributes: a `transform`, and the position and the size of an element that has them as properties (`x`, `y`, `width`, `height`, `rx`, `ry`, `cx`, `cy`, and `r`).
  The renderer does not apply those where `style` or a rule sets them, nor a `vector-effect`, nor a `paint-order` that puts the stroke before the fill, and reports each as an unsupported style property (`SvgLeftOut::kProperty`).
  It reports none of them where the value changes nothing, such as `vector-effect: none`, which drawing programs often write.
  The renderer draws three things approximately.
  The renderer applies `opacity` on a group or a `use` to each shape inside it separately, which produces a different result where the shapes overlap.
  It draws every child of a `switch`, not only the first that suits, and reports that it did (`SvgLeftOut::kSwitch`).
  And it does not clip a nested `svg` that a transform has rotated by other than a multiple of a quarter turn, or skewed, because its edges then do not lie along pixel boundaries.
- **Attribute order**: attributes may come in any order.
  A shape's `transform`, its stroke, or its class can follow its path data in the tag, and the renderer reads the data twice for a shape that is both filled and stroked.
  So it holds a shape's path data until the tag ends, and then reads it once for the fill and again for the stroke.
  It holds 512 bytes of path data itself (`kHeldPathData`).
  Longer data goes in the memory for definitions, in what the file's definitions have left free there, which the renderer uses for nothing else until it has drawn the shape.
  With the 24 KB that the book viewer provides, that is enough for nearly every outline in a book's drawings; the outline of an engraving can be longer.
  The renderer draws an outline that is longer than all of that as its data arrives, and then the order matters:
  - It leaves out and reports a shape whose `transform` follows its path data.
  - It either fills or strokes the outline: it strokes it if by then the shape has a stroke and no fill, and fills it otherwise.
    Before it chooses, it applies the style sheet's rules for the element's name and for the classes that the tag has specified so far, so a sheet that sets `fill: none` and a stroke for a class paints an outline whose tag names the class before its path data.
  - It leaves out and reports a stroke or fill that the shape turns out to have later, and a stroke that changes after the path data has begun: by a later attribute, or by a rule for a class that the tag names after the data.
- **Placement**: the renderer fits the drawing to the size that the caller specifies, and `PlaceOn()` then maps it through a matrix into the strips' pixels.
  The matrix can move the drawing to the middle of a page, or rotate it into the rows of a panel that is mounted rotated in its device.
  The renderer clips a nested `svg` to its edges after a quarter-turn rotation as it does without one.
  A picture rotated by any multiple of a quarter turn matches the unrotated picture rotated, within 2/255, gradients and clipping included.
- **Size**: a drawing's first tag specifies its size, and `Size()` returns it as soon as the renderer has read that tag, so the code that shows the drawing can choose the picture's size before the renderer draws any of it.
- **Tolerance**: the renderer flattens curves to a tolerance of a sixteenth of a pixel, not the flattener's default of a quarter, because the edges are antialiased ("Precision", above).
- **Memory**: the renderer is 8,768 bytes on the device.
  - Half of it is the state that each of up to 32 open groups passes on to its contents, 124 bytes per group, of which the stroke style is 52.
  - To undo a declaration in `style`, it keeps the values the element had when the attribute began.
  - A thirteenth is the reading of a style sheet and one of its rules.
  - A seventeenth is the stroking: the stroker and the flattener it draws through.
  - A seventeenth is the path data that it can hold itself.
  - A seventeenth is the reading of a gradient and the ramp a shape is filled with.
  - A twentieth is the four tag readers, 80 bytes each, that read elements used inside other used elements.

  The renderer allocates nothing, and nothing grows with the file except its definitions, its style sheet's rules, and its gradients, which the renderer keeps in the memory that the caller provides for them.
- **Flash**: as compiled for the device, the renderer is 45 KB, the stroker 10 KB, the attribute value parsers 11 KB, and the readers of style sheets and declarations 4 KB together.
  The table of color keywords occupies 3 KB of the value parsers' flash.
  The code that lays out a gradient occupies 4.7 KB of the renderer's flash.
- **Thinnest stroke**: `SetThinnestStroke()` sets the minimum stroke width, in pixels.
  The renderer draws a stroke that would come out thinner, measured in the direction in which its shape's matrix scales things down most, at that width, and the report counts it (`widened`).
  Turning or mirroring a shape does not change that measure, so a stroke as wide as the minimum is drawn as written at any angle.
  Under a matrix that scales one axis more than the other, this widens the stroke more than necessary in the other direction.
  With no minimum set, the default, every stroke keeps its own width, and a stroke under a pixel wide comes out a light gray, which a panel with two or four gray levels shows as a broken line.
  Drawn 480 pixels wide, the width of a page on the X4, nearly every stroke in a book's drawings is under a pixel wide.
- **Speed**: not measured on a device.
  The renderer reads a used element again, tags and path data both, for every use and every strip, and that is most of what a drawing costs.
  The renderer flattens a stroked outline's curves in every strip, but a filled outline's curves only in the strips they cross, and each segment becomes about ten segments of the stroke.
  A drawing with 2,632 strokes produces 5.8 million segments and takes 540 ms on the desktop drawn 480 pixels wide in strips of 16 rows, and 25 ms in one strip.
  Without its strokes it takes 300 ms in those strips, and 21 ms in one; the segments its strokes pass to the filler cost a tenth of the rest.
- **What a call can cost**: `Step()` reads at most sixteen tokens from the tags, either the file's or those of a kept definition, and reads at most 1,024 bytes of the definitions it has kept and 512 bytes of the path data it holds.
  Whatever the file holds, it passes the current outline at most nineteen commands and fills one shape or one stroke.
  The number of segments those commands produce is bounded (`kMostLinesPerStep`), including a stroke's dashes.
  The renderer draws a shape's stroke in the call after its fill.
  It searches the records of kept definitions at most three times: once to find what a gradient's `href` refers to, once to style a gradient's stop, and twice to style an element and find the gradient it is filled with.
  A third search finds the element that a `use` refers to, or, for a shape, the later gradient that its gradient's `href` refers to.
  The call that begins to draw path data too long to hold searches once, to style the shape, and then returns.
  It parses a piece of a style sheet's text in the call that the piece arrives in.
- **The end of the file**: a call can leave work for the next one: the rest of an outline, a stroke, or an element that a `use` draws again.
  A file that is cut off right after a shape's tag ends with such work left.
  So before `Finish()` the caller calls `Step()` with no bytes for as long as `Pending()` returns true.
- **Bad input**: the renderer does not trust the file.
  Whatever its bytes, rendering ends in a status (`ok`, `not svg`, `malformed`, `truncated`), and the renderer has drawn everything before an error, and every whole shape of a file that is cut off.
  The renderer skips groups nested deeper than 32, with their contents, and reports them.

`bn-svg draw` renders a file into a picture, in strips of the number of rows given, and prints what that cost and what it left out:

```
./build/host/tools/svg/bn-svg draw drawing.svg --width 240 --rows 32 --out drawing.pgm
```

```
a drawing of 60 by 40, as 240 by 160 in 5 strips of 32 rows: 6 elements, 3 shapes filled, 0 stroked, 20 commands, 267 lines in all, 15488 bytes of cells
left out, or not drawn as written: text
```

The input is this file, in which a group translates and paints a rounded rectangle and a circle, a path sets its paint in `style`, and a `text` element holds a label:

```
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 60 40">
  <g fill="#666" transform="translate(4 4)">
    <rect width="24" height="16" rx="4"/>
    <circle cx="40" cy="8" r="8" fill="black"/>
  </g>
  <path d="M6 30h48l-24 8z" style="fill: #999"/>
  <text x="6" y="28">A label</text>
</svg>
```

With `--width` or `--height`, the picture keeps the drawing's aspect ratio, and with neither, the picture has the size the drawing specifies.
`--pieces` passes the file to the renderer a few bytes at a time.

For a drawing with a style sheet or gradients, `bn-svg` prints how many of each the renderer kept.
In this one a style sheet fills the sky with a gradient, the hill with a gray, and every `path` at a fill opacity of four fifths:

```
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 60 40">
  <style>
    .sky { fill: url(#dusk) }
    .hill { fill: #555 }
    path { fill-opacity: .8 }
  </style>
  <linearGradient id="dusk" x2="0" y2="1">
    <stop offset="0" stop-color="#222"/>
    <stop offset="1" stop-color="#ddd"/>
  </linearGradient>
  <rect class="sky" width="60" height="40"/>
  <path class="hill" d="M0 40c10-14 22-14 32-4s18-10 28-6v10z"/>
</svg>
```

```
a drawing of 60 by 40, as 240 by 160 in 5 strips of 32 rows: 7 elements, 2 shapes filled, 0 stroked, 10 commands, 162 lines in all, 15488 bytes of cells
style: 3 style sheet rules and 1 linear gradients stored
```

All but 57 of its 38,400 pixels are within one gray level of `rsvg-convert`'s rendering, and the worst, on the edge of the hill, is off by 7/255.

`bn-svg` counts strokes next to the shapes filled.
Here a river has round caps, a road is dashed, a roof has round joins, and a wheel is filled and stroked:

```
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 60 40">
  <path d="M2 30c12-10 22 6 34-4s16-14 22-12" fill="none" stroke="#999"
        stroke-width="3" stroke-linecap="round"/>
  <path d="M4 8h52" stroke="#000" stroke-dasharray="4 2"/>
  <polygon points="10,24 18,16 26,24" fill="#ddd" stroke="#333"
           stroke-width="1.5" stroke-linejoin="round"/>
  <circle cx="46" cy="28" r="5" fill="#fff" stroke="#000" stroke-width="2"/>
</svg>
```

```
a drawing of 60 by 40, as 240 by 160 in 5 strips of 32 rows: 5 elements, 3 shapes filled, 4 stroked, 27 commands, 5921 lines in all, 15488 bytes of cells
```

The road's path data encloses no area, so its fill covers nothing.
Of the 38,400 pixels, 37,423 are identical to `rsvg-convert`'s, all but 7 are within 8/255, and the worst is off by 11.

`--thinnest` sets the minimum stroke width, in pixels, and an extra line of output reports how many strokes were drawn wider.
Drawn 240 pixels wide, this page's rules, a tenth of a unit wide, are 0.4 of a pixel, and its frame is 4 pixels:

```
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 60 40">
  <path d="M4 10h52M4 20h52M4 30h52" stroke="#000" stroke-width=".1"/>
  <rect x="20" y="5" width="20" height="30" fill="none" stroke="#000"/>
</svg>
```

```
./build/host/tools/svg/bn-svg draw ruled.svg --width 240 --rows 32 --thinnest 1 --out ruled.pgm
```

```
a drawing of 60 by 40, as 240 by 160 in 5 strips of 32 rows: 3 elements, 1 shapes filled, 2 stroked, 17 commands, 220 lines in all, 15488 bytes of cells
strokes: 1 of 2 widened to the minimum width
```

For a file that defines elements and uses them, `bn-svg` also prints how much the renderer kept, and how much of that it read again for a strip.
This one defines a leaf and a sprig of two leaves, draws the sprig twice, and clips a circle to the edges of an `svg`:

```
<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 60 40">
  <defs>
    <path id="leaf" d="M0 0c4-6 10-6 14 0c-4 6-10 6-14 0z"/>
    <g id="sprig">
      <use href="#leaf"/>
      <use href="#leaf" transform="translate(0 8) rotate(-20)"/>
    </g>
  </defs>
  <use href="#sprig" x="6" y="10"/>
  <use href="#sprig" x="30" y="10" fill="#999"/>
  <svg x="4" y="26" width="52" height="8">
    <circle cx="26" cy="4" r="30" fill="#ccc"/>
  </svg>
</svg>
```

```
a drawing of 60 by 40, as 240 by 160 in 5 strips of 32 rows: 20 elements, 5 shapes filled, 0 stroked, 22 commands, 734 lines in all, 15488 bytes of cells
definitions: 190 bytes stored of 32768, and 452 read again in a strip
```

`--definitions` sets the size of the memory for definitions.
With 100 bytes there is room for the leaf but not for the sprig, so the renderer draws neither use of the sprig:

```
a drawing of 60 by 40, as 240 by 160 in 5 strips of 32 rows: 10 elements, 1 shapes filled, 0 stroked, 6 commands, 260 lines in all, 15488 bytes of cells
definitions: 92 bytes stored of 100, and 0 read again in a strip
left out, or not drawn as written: a use of an undefined element, definitions that did not fit
```

The unit tests draw files small enough that every pixel's expected value can be written by hand, or compare a drawing with another drawing that must come out the same.
For example, they compare a circle with the four arcs that make one, and a path with the same path data passed straight to the flattener and the filler.
They pass the tag reader 20,000 files and the renderer 6,000, made of randomly combined byte sequences that are meaningful to them (and, for a quarter of the tag reader's, of any bytes at all), and check each call against its bound.
They compare each used element with the same element written where it is used, and require the two to match byte for byte.
They shrink the memory for definitions to one byte less than a file needs, and further.
With a style sheet inside `defs`, they shrink it to where one of the sheet's rules just fits and to one byte less, with the file passed in pieces of seven different sizes, and require the same result each time.
They put a font, a picture, and notes of 40,000 bytes each in `defs`, with 1,000 bytes of memory, and require everything after them to be drawn.
And they check that the renderer stops a five-kilobyte file that demands tens of megabytes of re-reading at the limit.

An end-to-end test (`tests/e2e/svg_draw.py`) generates random drawings and writes each out as a file in one of the many forms SVG allows.
The drawings contain nested groups, every shape, transforms, paint set by attributes, by `style`, and by the rules of a style sheet (in some drawings inside `defs`), hidden elements, elements defined and used, `svg` elements that clip their contents, linear gradients of every kind, and strokes of many widths with round joins and caps.
Twenty of them have path data too long for the renderer to hold itself, with the shape's paint, stroke, and transform before or after it.
The test computes the expected picture in Python from the drawing, not from the file.
It multiplies out the matrices, flattens outlines very finely, and draws each used element where it is used.
It applies the winning rule for each shape, and finds a gradient's gray at the center of each pixel by mapping the pixel back through the matrices into the gradient's own space.
It computes a stroke as every point within half the stroke width of the outline in the shape's own coordinate system, and composites each shape over the previous ones.
A unit test does the same for one gradient under a skewing, non-uniformly scaling transform.
`bn-svg` must agree with the expected picture with any division into strips and pieces, and must report each feature of the drawing that it does not draw.
The tag reader, the style sheet reader, the attribute value parsers, the path data parser, and the renderer each have a fuzz target ([Fuzzing](fuzzing.md)), and the renderer's target places its picture by one of four turns that the input chooses: none, a quarter turn either way, or a half turn.

Another end-to-end test (`tests/e2e/drawing_viewer.py`) runs the desktop application over a folder of drawings and images (a PNG, a JPEG, and a progressive JPEG), and steps from one to the next and back around to the first.
It compares each picture that the simulated panel shows with `bn-svg`'s rendering of the same file, or with `bn-png`'s or `bn-jpeg`'s decoding of it, at the size it should have on the page and rotated onto the panel.
The viewer's log line must report that it read the progressive JPEG at its own size, as it does only from every scan.
The comparison works in blocks of 16 by 16 pixels: each block must be within a fifth of its expected darkness, and all of them together within a hundredth.

## Making a drawing

`DrawingMaker` (`draw/drawing_maker.h`) makes an SVG file at a size and in a panel's levels, as `PictureMaker` makes a PNG, a JPEG, or a GIF ([Making a picture](pictures.md#making-a-picture)).
It renders the drawing, dithers it, and outputs its rows from the top, on white.
The book viewer makes a page's drawings with it ([Page pictures](page-pictures.md)).

- **It reads the file once**, from start to end, and outputs no row before the end.
  So a caller whose source checks its bytes, as an EPUB's entry does, learns of a wrong checksum before any row.
- **A small picture**, of at most about 8,000 pixels, fits in memory whole, and the maker renders it there.
- **A larger picture** goes through a recording ([The drawing spool](drawing-spool.md)), which the caller supplies a store for.
  The maker records the drawing as it reads the file, and then draws each band of the picture from the recording.
  A band is 33 rows high for a picture 480 pixels wide.
  A recording holds at most 2 MB, and the maker stops at a drawing that needs more.
- **A drawing of more than four million lines** (`kMostLines`) comes out with no row.
  Its curves and the edges of its strokes become short straight lines, and a file of 8 KB can demand more than a billion of them, all outside the picture, where they add nothing to the recording.
  An engraving of 3.5 MB makes fewer than 600,000, even 1,600 pixels wide.
- **Strokes** are at least a pixel wide, as in the [drawing viewer](drawing-viewer.md).
- **A file with an error** comes out as far as the renderer drew it, and a file that is not an SVG comes out with no row.
- **Memory**: the caller supplies 32 KB for what the drawing defines (24 KB), the band number of each chunk (4 KB), and a batch of lines waiting to be recorded (4 KB), `RowBytesFor()` for each band's chunk in progress, a buffer to read the file into, and the ditherer's rows.
  It also supplies the memory for a band's cells, which the maker uses only after the file's end, so an inflater's window can serve for it.
  The maker occupies 13,200 bytes on the device, including the renderer and the state needed to resume an outline.
  Its own code and constants occupy 3.5 KB of flash.
- **Work per call** is limited even for a single path command that draws thousands of dashes.
  A step reads the file once, advances the renderer, replays at most one chunk, or dithers and outputs one row.
  The maker can pause while dividing a curve, between dashes, and while recording a line that crosses many bands.
  It appends at most eight 512-byte chunks per step, including when it writes the last chunks after the file ends.

The unit tests compare the pixels of pictures of many sizes with the same drawing rendered in one strip and dithered, and check what the maker does with a file that is damaged, a source or a store that fails, and a size that it cannot make.
The fuzz target `drawing_maker` makes the same comparison for any file ([Fuzzing](fuzzing.md)).

```
./build/host/tests/draw_tests --gtest_filter='DrawingMaker.*'
```
