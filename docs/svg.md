# Drawings

A book can contain drawings in SVG format, and the code in `draw/` renders them.
The renderer parses the file's tags, flattens each shape's outline into straight lines in pixels, and fills the area inside them with a gray.
It draws shapes, strokes, linear gradients, and elements that the file defines once and uses in many places.
It does not draw text or embedded images, but reports them.

A drawing can be far larger than the device's memory: the outline of an engraving is one attribute of several megabytes.
So each part of the code receives its input in pieces of any size, and keeps only what it needs for the next piece.

The processor of the X4 and the X3 has no floating-point unit, so all of this code uses fixed-point integers (`draw/fixed.h`).
It computes sines, cosines, and angles with shifts and additions (CORDIC).
The code clamps a result that is too large for its type, and reports this to the caller.

This document describes path data first, then the filler and the stroker, then the renderer for a whole file, and last the code that makes a picture for a page.

## Path data

The `d` attribute of a `<path>` contains path data: a list of commands, such as `M` (move) and `L` (line), that describes an outline.

- `SvgPathReader` (`draw/svg_path.h`) parses it, and passes its commands to a `PathSink` in a simpler form.
  It makes every coordinate absolute, separates repeated commands, and adds the control points that the shorthand curves omit.
- `ParseSvgTransform` (`draw/svg_transform.h`) converts a `transform` attribute to a matrix.
- `PathFlattener` (`draw/flatten.h`) is a `PathSink` that applies a matrix to each point, and divides each curve into lines that stay within a tolerance of the curve.
  It passes each line to a `LineSink`, and stores none.
  `KeepTo()` sets the part of the picture that the caller draws.
  The flattener then passes a curve that is completely outside that part as a single line, which does not change the part's pixels.

The flattener lengthens an arc's radii if they are too short to reach the end point, as SVG requires.
It replaces an arc that is within the tolerance of a straight line with that line, so a radius of any size is safe.

If the data has an error, the path reader passes on every command before the error and nothing after it, as SVG requires.
`ErrorOffset()` returns the position of the error.

Each call does a limited amount of work, for any data.
`SvgPathReader::Step()` passes on at most one command more than the caller requests, and each command makes at most `kMostLinesPerCurve` or `kMostLinesPerArc` lines.

**Limits and precision**: a position is a multiple of 1/4096, up to ±524,287, and a scale factor is at most ±2,047.
The path reader adds relative coordinates with a much higher precision, so thousands of small moves still end at the right point.
It applies a number's exponent before it clamps the number, so `99999999999e-9` is just under 100.

`bn-svg path` prints each command of the path data in a file, and under it the lines that the command produced, in pixels:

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
 ...
Z
 z
4 commands, 17 lines, 27 bytes
```

The input is `M10 20h30a15 15 0 0 1-30 0z`, a line and half a circle.

## Filling an outline

`Filler` (`draw/fill.h`) is a `LineSink` that fills outlines with a gray.
It draws into a *strip*, a group of consecutive rows of the picture, with one byte per pixel.
The filler antialiases edges: a pixel on the outline gets the gray in proportion to the area that the shape covers.

**How it works**: the filler stores no lines.
It stores a row of cells for each row of the strip, with one cell per pixel.
Each line adds to the cells of the pixels that it crosses.
The sum of the cells from the left edge to a pixel is the pixel's winding number (how many times the outline goes around the pixel), in 256ths.
At an edge, this number is a fraction.
The fill rule, `nonzero` or `evenodd`, converts that sum to coverage.

**Memory**: the memory depends on the size of the strip, not on the drawing.
A cell is two bytes, and each row has two more cells than pixels.
To draw a picture that is taller than the strip, the caller passes the whole outline again for each strip.
The division into strips does not change any pixel.

**Clipping**: `Fill()` accepts a clip rectangle.
If an edge of the rectangle crosses a pixel, the filler reduces the pixel's coverage to the fraction inside.
The renderer clips the contents of an `svg` element in this way.

**Gradients**: `Fill()` accepts a `GrayRamp` in place of a gray.
The ramp contains the position of the first pixel's center along the gradient, and the change in position for each pixel to the right and down.
So each pixel costs only a few additions, a search of the stops, and a multiplication.

**Work per call**: a line adds to at most `MostCellsPerLine()` cells, and `Fill()` examines each pixel at most once.

**Limits**: a cell stores how much of its pixel the shape covers, but not which part.
So coverage is inexact where two edges cross or coincide within a pixel.
For example, if an outline contains the same shape twice, the pixels on the shape's edge get too much coverage.
With `nonzero`, a pixel whose winding number is a multiple of 256 is empty.

**Precision**: the filler rounds points to 1/256 of a pixel, and a pixel's coverage is within 3/255 of the exact area.
Most of the error in a drawing comes from the flattener's tolerance instead.
In an engraving at the width of the X4's page, a tolerance of a quarter of a pixel makes the worst pixel wrong by 57/255.
A tolerance of a sixteenth reduces that error to 13/255.
So the renderer uses a sixteenth (`SvgRenderer::kDefaultTolerance`) instead of the flattener's default of a quarter.

`bn-svg fill` fills the outline that path data describes, in strips of `--rows` rows, and prints the cost:

```
./build/host/tools/svg/bn-svg fill outline.d --size 100x80 --transform 'scale(2)' --rows 16 --out outline.pgm
```

```
100 by 80 in 5 strips of 16 rows: 4 commands, 49 lines and 200 cell updates in all, 3264 bytes of cells
```

## Stroking an outline

`Stroker` (`draw/stroke.h`) converts the lines of an outline into the outline of a stroke, which the filler fills with the nonzero rule.
A flattener without a matrix passes the lines to the stroker in the shape's own coordinates, and a second flattener applies the matrix to the result.
So a matrix that scales one axis more than the other also makes the stroke wider in one direction, as SVG requires.

**How it works**: the stroker makes a closed piece for each line, a piece for each corner, and a cap for each open end.
All pieces have the same winding direction, so the nonzero rule fills them as one shape.
The stroker supports the joins, the caps, the miter limit, and the dashes of SVG.
It approximates a round join or cap with a polygon that has `kRoundSteps` sides for a full circle.

**Corners**: if the edges of two overlapping pieces cross the same pixel, the filler counts coverage twice (Limits, above).
So two pieces that meet at a corner both end at the line that bisects the corner, and share that edge.
Overlapping pieces would make the inner edge of a stroked circle up to a third too dark.
If a corner is too sharp for the length of its lines, the inner sides of the two pieces would meet beyond the middle of a line.
The pieces then end square and overlap, and the pixels where their edges cross are too dark.

**Dashes on a closed subpath**: if the subpath ends and begins within a dash, the stroker joins the two parts into one dash.
SVG 2's algorithm gives each part its own caps, but `rsvg-convert` and Skia, which Chrome uses, join them too.

**Memory and work**: the stroker keeps only the first and last lines of the current dash or subpath, and the first line of a subpath's first dash.
A line makes at most `kMostLinesPerLine` lines, and the end of a dash or a subpath at most `kMostLinesPerEnd`.
After `kMostDashesPerOutline` dashes, the stroker makes the rest of the stroke solid, so a pattern of tiny dashes cannot demand endless work.

## A whole file

`SvgRenderer` (`draw/svg_render.h`) renders an SVG file that the caller passes in pieces.
It draws into a `Canvas`, an interface that two classes implement:

- A `Filler` draws one strip, so the caller passes the whole file again for each strip.
- A `SpoolWriter` records the drawing in one pass over the file, and the caller then draws every strip from the recording ([The drawing spool](drawing-spool.md)).

### Reading the tags

`SvgTagReader` (`draw/svg_tags.h`) parses the part of XML that a drawing needs.
Expat, which parses a book's other XML, keeps a whole tag in memory.
A drawing can have a tag of several megabytes, because an outline and an embedded image are both single attributes.
`SvgTagReader` returns an attribute's value in pieces.
It does not check that an end tag matches its start tag, and it drops entities that the file declares.

A piece has at most `kLongestPiece` bytes.
If the renderer consumes only the front of a piece, the tag reader scans the rest again in the next call.
Without the limit on a piece, the X4 needs about a third more time for a large engraving.

`SvgSizeReader` (`draw/svg_size.h`) reads the drawing's size from the first tag.
It is separate from the renderer because the importer also records that size ([Pictures](pictures.md#a-pictures-size)), and has no memory for a renderer.

The parsers for attribute values are in `draw/svg_values.h`.
They support every SVG unit, `#rgb`, `#rrggbb`, `rgb()`, and the color keywords, but not `hsl()` or the newer color functions of CSS.
They convert a color to the gray that has the same luma.

### Style sheets

`SvgSheetReader` (`draw/svg_sheet.h`) parses a `<style>` element as it arrives.
It supports the selectors that the drawings in books use: a class (`.st0`) and an element name (`path`).
It skips a rule with any other selector, as CSS skips a rule with a selector that it does not understand, and it skips `@` rules.
`SvgDeclarationReader` (`draw/svg_declarations.h`) parses declarations for both a sheet and a `style` attribute, so a declaration has the same meaning in both.

The renderer applies these rules of the cascade:

- A rule overrides an attribute such as `fill`, and the `style` attribute overrides a rule.
  Between rules, a class overrides an element name, and a later rule overrides an earlier one.
- A declaration with `!important` overrides every declaration without it.
  `!important` is not valid in an attribute such as `fill` (SVG 2, section 6.6).
- A declaration with an invalid value overrides nothing, and the renderer reports it.
  So an earlier declaration, such as a fallback color, still applies.
  The exception is an invalid `stroke-dasharray`, which makes the stroke solid.
- `inherit`, `initial`, `unset`, `revert`, and `revert-layer` have their CSS meanings.
  `revert-layer` undoes only the earlier declarations of the same property in the same `style` attribute.

A sheet applies only to the elements that the renderer draws after it, because the renderer reads the file in order.
The renderer reports a sheet that comes after a shape, or after a gradient stop that one of the sheet's rules could style.
It examines only the first `kLongestClasses` bytes of a `class` attribute, and reports a longer attribute if the file has rules.

### What the renderer draws

- **Groups**: `svg`, `g`, `a`, and `switch`, each with properties that its contents inherit.
  Each can have a `transform`, except `svg`, where the renderer ignores it.
- **Shapes**: `path`, `rect`, `circle`, `ellipse`, `line`, `polygon`, and `polyline`, each with a fill, except `line`, and a stroke over the fill.
- **Nested `svg` elements**, each with its own position, size, and `viewBox`.
  The renderer clips the contents to all four edges, unless `overflow` makes them visible in both directions.
- **Hidden elements**: `display:none` hides an element and its contents.
  `display:contents` hides a shape or the outermost `svg`.
  For any other group or a `use`, it removes only the element's placement, clip, and opacity.

The renderer draws an element with an invalid `transform` as if it had none, as SVG 2 (section 4.2) requires.
It leaves out an element whose `transform` is too long to hold, because the element would be in the wrong place.
It also leaves out a drawing or a nested `svg` that needs a scale or a position beyond a matrix's range.

### Definitions and `use`

A drawing of a formula often defines the outline of each glyph once in `defs`, and draws each glyph with a `use`.
So the renderer must keep the definitions until a `use` needs them.
Their size depends on the file, so the caller supplies the memory for them (`KeepDefinitionsIn()`).
The same memory holds the rules of the style sheets and the gradients.

The renderer copies the tags inside `defs` into that memory, and adds a record for each element with an `id`.
It omits the text between the tags and, for an element that it never draws, every attribute value except the `id`.
So an embedded font or image, or a drawing program's metadata, needs almost no memory.
For a `use`, a separate tag reader reads the element again from the copy, as if the element were in the place of the `use`.

SVG also lets a `use` draw an element inside a hidden group, so the renderer copies the contents of hidden groups.
It stops copying hidden groups when `1 / kHiddenShare` of the memory is in use, which leaves the rest for `defs`, rules, and gradients.

The renderer draws nothing for a `use`, and reports it, in these cases:

- The element comes after the `use`, or is outside `defs` and hidden groups.
- The element did not fit in the memory, or is inside too many other named elements (`kDeepestNamed`).
- The `use` is inside `kDeepestUse` others, or the renderer has already read `kMostReused` bytes of definitions again in this pass.
  Without these limits, a few kilobytes of elements that use each other could demand hours of work.

A `symbol` is visible only through a `use`, which draws it like a nested `svg`.

### Gradients

The renderer fills a shape with a `linearGradient` that comes earlier in the file, inside `defs` or not.
The ends and the transform may be in fractions of the shape's bounding box or in the shape's own coordinates.
The renderer's bounding box also encloses the control points of curves, so it can be slightly larger than the box that SVG defines.

A gradient inherits what it does not set, including its stops, from the gradient that its `href` names.
That gradient may be a `radialGradient`, and may have an `href` too.
In such a chain, at most one gradient may come later in the file than the gradient that refers to it.
If the renderer cannot find a gradient of the chain, it uses only the gradients before it in the chain, and reports that.

A stop with `currentColor` uses its own `color`, or the `color` of the group around the gradient.
It ignores a `color` of the `linearGradient` element or of `defs`.

### What it leaves out

`SvgReport` lists what the renderer left out:

- Text, images, radial gradients, patterns, and strokes with any gradient.
- Clip paths, masks, filters, and markers.
- Style sheet rules that it does not support.
- A `transform`, a position, or a size that CSS sets, because the renderer reads these only from attributes.
- A `vector-effect`, and a `paint-order` that puts the stroke before the fill.

It draws three things differently from SVG, and reports each:

- It applies the `opacity` of a group or a `use` to each shape separately, which is visible where shapes overlap.
- It draws every child of a `switch`, where SVG draws only the first suitable child.
- It does not clip a nested `svg` that is skewed, or rotated by an angle that is not a multiple of a quarter turn.

### The order of attributes

A shape's `transform`, stroke, or class can follow its path data in the tag, and a shape with both a fill and a stroke needs the data twice.
So the renderer holds the data until the end of the tag.
It uses its own `kHeldPathData` bytes or, for longer data, the free part of the memory for definitions.

If the data does not fit there either, as in an engraving, the renderer draws the outline as the data arrives:

- It strokes the outline if the shape has a stroke and no fill at that point.
  The attributes before the path data, and the style sheet rules that match so far, determine this.
  Otherwise, it fills the outline.
- If the shape also needs the other of the two, the renderer leaves that out and reports it.
  It also leaves out and reports a stroke that a later attribute changes.
- It leaves out the whole shape if a `transform` follows the data.

### Placement

The renderer fits the drawing to the size that the caller specifies, with the `viewBox` and the `preserveAspectRatio` of the file.
`PlaceOn()` then maps the drawing through a matrix, for example to the middle of a page, or onto a panel that is mounted rotated.
The renderer clips the drawing to its own area, unless the matrix rotates the drawing by an angle that is not a multiple of a quarter turn.
If the matrix rotates the drawing by a multiple of a quarter turn, each pixel is within 2/255 of the corresponding pixel in the upright picture.

### Thin strokes

At the width of a page, most strokes in a book's drawings are less than a pixel wide.
Such a stroke is light gray, and a panel with two or four gray levels shows it as a broken line.
So `SetThinnestStroke()` sets a minimum width in pixels, and `SvgReport::widened` counts the strokes that the renderer widened.
By default, every stroke keeps the width that the file specifies.

The renderer measures a stroke in the direction in which the shape's matrix scales least, so a rotation or a mirroring does not affect the measurement.
If the matrix scales one axis more than the other, the stroke becomes wider than necessary in the other direction.

### Work per call, and bad input

Each call to `Step()` does a limited amount of work, for any file.
It reads at most `kTokensPerStep` tokens, draws at most `kMostCommandsPerStep` path commands, fills at most one shape or one stroke, and searches the definitions at most `kMostLooksPerStep` times.
Those commands can still make many lines, so a caller that needs shorter steps passes a `Steps` object to `Begin()`, and calls `Continue()` between the calls to `Step()`.

A call can leave work for the next call, such as the rest of an outline.
Before `Finish()`, the caller must call `Step()` without bytes until `Pending()` returns false.

Any bytes end in a status: `ok`, `not svg`, `malformed`, or `truncated`.
The renderer draws everything before an error, and every complete shape of a truncated file.
It skips groups nested deeper than `kDeepest`, and reports them.

The renderer allocates nothing.
Two features cost the most time: the renderer parses a definition again for every `use`, and each line of a stroked outline becomes about ten lines.

### Drawing a file with `bn-svg`

`bn-svg draw` renders a file into a picture, in strips of `--rows` rows, and prints the cost and what the renderer left out:

```
./build/host/tools/svg/bn-svg draw drawing.svg --width 240 --rows 32 --out drawing.pgm
```

```
a drawing of 60 by 40, as 240 by 160 in 5 strips of 32 rows: 6 elements, 3 shapes filled, 0 stroked, 20 commands, 267 lines in all, 15488 bytes of cells
left out, or not drawn as written: text
```

The input is this file:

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

For other files, the tool also prints lines about the memory for definitions, the strokes that the renderer widened, and the rules and gradients:

```
definitions: 190 bytes stored of 32768, and 452 read again in a strip
strokes: 1 of 2 widened to the minimum width
style: 3 style sheet rules and 1 linear gradients stored
```

`--definitions` sets the size of the memory for definitions, `--thinnest` sets the minimum stroke width, and `--spool` draws from a recording.

## Making a drawing

`DrawingMaker` (`draw/drawing_maker.h`) makes a page's picture from an SVG file, as `PictureMaker` does from a PNG, a JPEG, or a GIF ([Making a picture](pictures.md#making-a-picture)).
It renders the drawing on white, dithers it to the panel's gray levels, and outputs its rows from the top.
The book viewer makes the drawings of a page with it ([Page pictures](page-pictures.md)).

- **One pass**: the maker reads the file once, and outputs no row before the end.
  So a source that checks its bytes, such as an entry of an EPUB, can report a wrong checksum before the maker outputs a row.
- **A small picture**, of at most `kMostWhole` pixels, fits in memory, and the maker renders it there in one piece.
- **A larger picture** needs a `SpoolStore`, which the caller supplies.
  The maker records the drawing there ([The drawing spool](drawing-spool.md)), and then draws the picture from the recording, one band of rows at a time.
- **Limits**: the maker outputs nothing for a drawing whose recording exceeds `kMostRecorded`, or that has `kMostLines` lines or more.
  The second limit is necessary because a file of a few kilobytes can demand more than a billion lines above or below the picture, which the recording does not contain.
- **Strokes** are at least a pixel wide (Thin strokes, above).
- **A damaged file**: the picture shows what the renderer drew before the error.
  The maker outputs nothing for a file that is not an SVG.
- **Memory**: the caller supplies all of it (`DrawingMaker::Memory`).
  The maker uses the memory for a band's cells only after the end of the file, so the caller may supply memory that the source uses, such as an inflater's window.
- **Work per step**: a step reads the file once, advances the renderer, draws from one chunk of the recording, or outputs one row.
  The maker can pause within a curve, between dashes, and while it records a line that crosses many bands.
  So a single path command with thousands of dashes does not make a step long.

## Tests

The unit tests are in `tests/unit/draw/`, and each piece has its own test file:

```
./build/host/tests/draw_tests --gtest_filter='Svg*:DrawingMaker.*'
```

Three end-to-end tests compare the tool and the application with other implementations:

- `tests/e2e/svg_tool.py` compares `bn-svg path` and `bn-svg fill` with a path parser and a filler in Python.
- `tests/e2e/svg_draw.py` generates random drawings, and compares `bn-svg draw` with a picture that the test computes in Python from the drawing.
- `tests/e2e/drawing_viewer.py` compares the pictures on the desktop application's simulated panel with the pictures that the tools draw.

The fuzz targets are `svg`, `svg_path`, `svg_sheet`, `svg_tags`, `svg_values`, and `drawing_maker` ([Fuzzing](fuzzing.md)).
