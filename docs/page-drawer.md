# Drawing a book's page

`reader::PageDrawer` (`reader/page_drawer.h`) draws a page of a book's chapter for the [book viewer](book-viewer.md).
It takes as input the lines that the [pager](chapter-pager.md) chose for the page.
It places their glyphs, dropped capitals, markers, rules, lines under and through text, and pictures in the page's list of glyphs, which the viewer then shows on the panel ([Trying faces on the panel](text-viewer.md) describes how a page is kept as that list).
For each page, the viewer gives it the chapter's reader with the chapter open, the page's lines, where to draw the page, the margin and the page's height, and the drawer draws the page a step at a time.

## What it does

- **The drawer draws a page by reading the chapter again.**
  The pager records which lines are on a page, but not their text.
  So the drawer reads the blocks that the lines belong to again: the first by the chapter's index, and the rest in order after it.
  It asks the face setting about each block's record and then about its runs in the same order that the pager asked, so that each run gets the face the pager laid it out in.
  It gives each line's text to the line placer ([Where a line's glyphs go](line-placer.md)), with the pen at the block's margin, the baseline where the line's top and the block's line height put it, and, for a justified line, the extra space it has to spread.
  A line is aligned left, right or center as its block specifies.
- **A row of a table laid out side by side** is drawn as the pager placed it.
  Each line is drawn in its cell, at its own top, with the pen where its block's lines begin in that cell and with as much room as its block's lines may be wide in the cell.
  The block's first line is made narrower by its indent and, in a left-to-right block, moved further by it.
  A picture in such a row is drawn within its cell's columns.
  A picture wider than those columns is scaled down to their width, and its height is reduced in proportion; it is drawn at the top of its line, and the line keeps the height the picture would have across the full page.
  A rule's line in such a row is drawn within its cell's columns.
  The drawer draws no marker before a list item in such a row.
- **A dropped capital is drawn beside its lines**, as the face setting lays it out ([A book's blocks in an image's faces](face-setting.md#drop-capitals)).
  The drawer finds its characters in the block's text the same way the pager found them.
  It fills the capital's picture from its outline, a strip of 16 rows per step ([Fonts](fonts.md), "Outlines, for letters larger than text"), and places it with the page's glyphs.
  The capital's top is level with the cap height of the first line, and it stands on the baseline of the last line beside it.
  The lines beside it begin as far in as the capital is wide or, in a block read from right to left, end that far short of the right edge.
  The drawer logs each capital's layout and how long its picture took to fill.
  The viewer provides 16 KB for the page's own pictures, and the drawer makes the pictures of the page's capitals there.
  That is enough for one capital as large as a capital can be, or for several smaller ones.
  A glyph of a capital that does not fit in the remaining space is not drawn, and the drawer counts it (`Left()`), which the viewer's log line for the page reports.
- **The marker before a list item** is placed with the item's first line, if that line is on the page, as the face setting lays it out and positions it ([A book's blocks in an image's faces](face-setting.md#a-lists-marker)).
  It sits one space before the start of the line, on the line's baseline.
  It may reach into the margin as far as the panel's edge, and no further.
  The face setting knows the margin, and where an item's marker would reach past the panel's edge, it moves the item's lines inward by the amount the marker lacks.
  `bn-pages` lays out a page with no panel around it and leaves such an item's lines where the book puts them, so a page that holds such an item may end at a different place in `bn-pages`.
  A marker that is a number, letters, or a shape the face has a character for is drawn as glyphs.
  A circle or a square that the face has no character for is drawn as a picture, in the same bytes as the capitals' pictures; a marker that does not fit in the remaining space there is not drawn, and the drawer counts it.
- **A rule that the book shows as a line** has its line drawn in the rule's empty line, as the face setting lays it out ([A book's blocks in an image's faces](face-setting.md#a-rules-line)).
  The line is a strip of solid ink (below); a rule that has no room left for one is not drawn, and the drawer counts it.
  A rule that the book shows as space is only its empty line.
  So is every rule in a bundle made by an importer older than the fifth version (`kImportVersion`), because those importers did not read whether a rule is a line.
- **Text that the book underlines or strikes through** has its line drawn under or through it, where the face setting places that line for the text's face ([A book's blocks in an image's faces](face-setting.md#lines-under-and-through-text)).
  The position is the face's font's own line, as the fonts image gives it, or a line computed from the face where the image does not give one.
  The line placer reports where the text goes ([Where a line's glyphs go](line-placer.md)).
  Each stretch of a line of text that is underlined, or struck through, gets one line of that kind.
  It runs from the stretch's first glyph to the end of its last glyph, and covers the stretch's kerning, its spaces and the justification spread among them.
  It does not cover the space after the last glyph, so a line under or through text ends at the stretch's last word.
  Text in two faces within one stretch gets one line, at the height and thickness that the face of the stretch's first text gives, and raised or lowered as that text is.
  The drawer follows what the book's style sheets ask for: Project Gutenberg's newer books underline every link, including their tables of contents and their web addresses, as a browser shows them.
- **The lines of rules and of text are strips of solid ink**, made in the same bytes as the capitals' and the markers' pictures.
  The drawer makes one picture of the page's thickest line, 255 pixels wide, and rebuilds it only for a thicker line.
  Every line it draws is a part of that picture, placed along the line as many times as it takes.
  A line that has no room left for it is not drawn, and the drawer counts it.
- **A picture that stands alone in its block is drawn in its line.**
  The pager made that line as high as the picture, or as high as the page's width or height allows.
  The drawer draws the picture as wide as that height makes it, within the line's width, and aligns it horizontally as the block's lines are aligned; in a justified block, the drawer places it where the block's lines start.
  It adds the picture to the page's pictures ([The pictures of a book's pages](page-pictures.md)) and places it in the list as a box whose rows those pictures supply, once the viewer has had them made.
  A page has at most eight pictures.
  A picture whose size the chapter does not know, or one past the page's eighth, is not drawn, and the drawer counts it as not placed.

What it does not draw yet:

- a picture among the words of a line, whose place is left empty except for the mark a face has for a character it lacks;
- a drawing (SVG), whose place is left empty;
- a line under or through a dropped capital, which is drawn as its picture alone.

The drawer draws small capitals where the fonts image has them, as the face setting specifies ([A book's blocks in an image's faces](face-setting.md)); in a face that has none, it draws the text as it is written.

## A step at a time

Nothing in the drawer waits.
`Begin()` clears the area where the page will be drawn.
Each `Step()` does one piece of the drawing:

- goes to a block by the chapter's index, or reads a piece of the chapter (a step of [its reader](segment.md));
- gives the line placer at most 512 bytes of a block's text (`kFeedBytes`);
- or fills 16 rows of a capital's picture.

The viewer steps the drawer for a turn's worth of time, about 20 ms, or in turns of 5 ms while it draws the next page ahead ([How it works a turn at a time](book-viewer.md#how-it-works-a-turn-at-a-time)).
If the chapter cannot be read again, the drawing ends: the page is shown as far as it was drawn, and the drawer logs a line that says so.
While it draws the page, the drawer finds where the page's first block began in the chapter's source document, and the viewer saves the page's place with it ([Where a book was left](book-viewer.md#where-a-book-was-left)).

The viewer gives the drawer what to draw into with each page (`PageDrawer::Target`): the list of the page's glyphs, the bytes the page's own pictures are made in, and the page's pictures.
Each of them must stay unchanged until the panel has shown the page or released it.

## Its limits

- **Memory**: the drawer occupies about 0.9 KB on the device, as part of the viewer.
  It allocates about 12 KB from the heap at `Start()` for the painter that fills a capital's picture.
  The list of a page's glyphs, the 16 KB its own pictures are made in, and its pictures belong to the viewer, which provides them with each page.
- **Flash**: about 8 KB, as compiled for the device, plus the code that fills a dropped capital: the painter, the outline reader, and the flattener and the filler that drawings are made with ([Fonts](fonts.md), "Outlines, for letters larger than text").
- **What a book can do to it**: cause a page to be drawn wrong, and nothing worse.
  A chapter that cannot be read again is drawn as far as possible.
  A capital, a marker or a line with no room left for it is not drawn, and a picture whose size is not known, or one past the page's eighth, is not placed; the drawer counts each of these for the viewer's log line.

## Checked

Its unit tests write bundles, have the pager lay out pages from them, and draw those pages into a glyph panel over a simulated panel.
They check that every letter of a page's lines is placed and nothing else is, that the drawer gives the line placer no more than 512 bytes of a block's text in a step, and that it reports where the page's first block began in the source.
The book viewer's tests, which draw through the drawer, check every kind of page it draws, with capitals, markers, rules, lines under text, pictures and tables ([A book on the panel](book-viewer.md#checked)).
