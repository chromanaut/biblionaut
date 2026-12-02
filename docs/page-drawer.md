# Drawing a book's page

`reader::PageDrawer` (`reader/page_drawer.h`) draws a page of a book's chapter for the [book viewer](book-viewer.md): the lines the [pager](chapter-pager.md) chose for the page in, and their glyphs, dropped capitals, markers, rules, lines under and through text and pictures placed in the page's list of glyphs out, which the viewer then shows on the panel ([Trying faces on the panel](text-viewer.md) says how a page is kept as that list).
For each page it is given the chapter's reader with the chapter open, the page's lines, where the page is to be drawn, the margin and the page's height; and it draws the page a step at a time.

## What it does

- **A page is drawn from the chapter again.**
  The pager says which lines are on a page and not their text.
  So the blocks the lines are of are read again, the first by the chapter's index and the rest on from it, each asked of the setting in the order the pager asked; and each line's text is given to the placer ([Where a line's glyphs go](line-placer.md)) with the pen at the block's margin, its baseline where the line's top and the block's line height put it, and what a line set to both sides has over to spread.
  A line stands to the left, to the right or in the middle as its block says.
- **A row of a table set side by side** is drawn as the pager placed it: each line in its cell, the pen where its block's lines begin there (and as much further as its block's first line is indented), with as much room as they are wide, at its own top.
  A picture in such a row is drawn in its cell's columns, and one wider than they are is made as wide as they are and as much less high, at the top of its line, whose height is still the picture's across the page.
  A rule's line in such a row is drawn in its cell's columns.
  A marker is not drawn before an item of a list in such a row.
- **A capital that is dropped is drawn beside its lines**, as the setting says it comes to ([A book's blocks in an image's faces](face-setting.md#a-capital-that-is-dropped)): its characters are found in the block's text as the pager found them, its picture filled from its outline a strip of 16 rows a step ([Fonts](fonts.md), "Outlines, for letters larger than text"), and placed with the page's glyphs, its top level with the first line's capitals and standing on the last line beside it.
  The lines beside it begin as far on as it is wide, or, in a block read from right to left, end that far short of the right.
  A line of log text says what each came to and how long it took to fill.
  The pictures of a page's capitals are made in the bytes the page has for its own pictures, which the viewer gives 16 KB of: one as large as a capital may be, or several smaller; one there is no room left for is not drawn, and is counted (`Left()`), which the viewer's line for the page says.
- **The marker before an item of a list** is placed with the item's first line, where that is on the page, as the setting says it comes to and where it stands ([A book's blocks in an image's faces](face-setting.md#a-lists-marker)): a space before where the line begins, on its baseline.
  It may reach into the margin as far as the panel's edge, and no further: the setting is told the margin, and the lines of an item whose marker would reach further are moved in by what it lacks.
  `bn-pages`, which sets a page with no panel round it, leaves such an item's lines where the book has them, so a page with one may end elsewhere there.
  A number, letters, or a shape the face has a character for are its glyphs; a circle or a square it has none for is drawn as a picture in the same bytes as the capitals' pictures, which a marker with no room left there is not drawn for, and is counted.
- **A rule the book shows as a line** has its line drawn in the rule's empty line, as the setting says it comes to ([A book's blocks in an image's faces](face-setting.md#a-rules-line)).
  The line is a strip all ink (below); a rule with no room left for that is not drawn, and is counted.
  A rule the book shows as space is its empty line, and so is every rule of a bundle made by an importer older than the fifth (`kImportVersion`), which did not read whether a rule is a line.
- **Text the book underlines or strikes through** has its line drawn under or through it, where the setting says the face of the text puts it ([A book's blocks in an image's faces](face-setting.md#lines-under-and-through-text)): the face's font's own line, as the fonts image says it, or one worked out from the face where the image says nothing of it.
  The placer tells where the text goes ([Where a line's glyphs go](line-placer.md)), and each stretch of a line that is underlined, or struck through, has one line of that kind: from its first glyph to the end of its last, its kerning, its spaces and what they are spread by among it, and no space after its last glyph, so a line of text ends at its last word.
  Text of two faces in one stretch has one line, as high and as thick as the face of the stretch's first text gives it, raised or lowered as that text is.
  As a book's sheets ask: Project Gutenberg's newer books underline every link, their tables of contents and their web addresses among them, as a browser shows them.
- **The lines of rules and of text are a strip all ink**, made in the same bytes as the capitals' pictures and the markers': one picture of the page's thickest line, 255 pixels wide, made again only for a thicker one, of which every line drawn is a part, placed along it as many times as it takes.
  A line with no room left for it is not drawn, and is counted.
- **A picture standing by itself is drawn in its line**, which the pager made as high as the picture, or as the page's width or height makes it: as wide as that makes it, kept within the line's width, and across as the block's lines stand, spread to both sides being where they start from.
  It is added to the page's pictures ([The pictures of a book's pages](page-pictures.md)) and placed in the list as a box whose rows they give, once the viewer has had them made.
  A page has eight pictures at the most; one whose size the chapter does not know is not drawn, and is counted as not placed.

What it does not draw yet: a picture among the words of a line, whose place is left empty but for the mark a face has for a character it lacks; a drawing (SVG) or a GIF, whose place is left empty; and a line under or through a dropped capital, which is drawn as its picture alone.
Small capitals are drawn where the fonts image has them, as the setting says ([A book's blocks in an image's faces](face-setting.md)), and as the text is written in a face that has none.

## A step at a time

Nothing in it waits.
`Begin()` clears where the page is to be drawn, and each `Step()` does one piece of the drawing: going to a block by the chapter's index, or a piece of reading the chapter (a step of [its reader](segment.md)); giving the placer 512 bytes of a block's text at the most (`kFeedBytes`); or filling 16 rows of a capital's picture.
The viewer steps it for its turn's worth, about 20 ms ([How it works a turn at a time](book-viewer.md#how-it-works-a-turn-at-a-time)).
A chapter that cannot be read again ends the drawing: the page is shown as far as it was drawn, and a line says so.
Where the page's first block began in the chapter's source document is found as the page is drawn, and the viewer saves the page's place with it ([Where a book was left](book-viewer.md#where-a-book-was-left)).

What it draws into is given with each page (`PageDrawer::Target`): the list of the page's glyphs, the bytes its own pictures are made in, and the page's pictures; each has to stay as it is until the panel has shown the page or let it go.

## Its limits

- **Memory**: the drawer is about 0.9 KB on the device, a part of the viewer, and it takes about 12 KB from the heap at `Start()` for the painter that fills a capital's picture; the list of a page's glyphs, the 16 KB its own pictures are made in, and its pictures are the viewer's, given with each page.
- **Flash**: about 8 KB, as compiled for the device; and what fills a dropped capital: the painter, the reader of an outline, and the flattener and the filler the drawings are made with ([Fonts](fonts.md), "Outlines, for letters larger than text").
- **What a book can do to it**: have a page drawn wrong, and nothing worse.
  A chapter that cannot be read again is drawn as far as it could be; a capital, a marker or a line with no room left for it is not drawn, and a picture whose size is not known is not placed, each counted for the viewer's line.

## Checked

Its unit tests draw pages the pager set from bundles they write, into a glyph panel over a simulated panel: every letter of a page's lines placed and nothing else, a block's text given to the placer no more than 512 bytes at a step; and where the page's first block began in the source said.
Every kind of page it draws, with capitals, markers, rules, lines under text, pictures and tables, is checked through the book viewer's tests, which draw through it ([A book on the panel](book-viewer.md#checked)).
