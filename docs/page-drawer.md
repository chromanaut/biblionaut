# The page drawer

`reader::PageDrawer` (`reader/page_drawer.h`) draws a page of a book's chapter for the [book viewer](book-viewer.md).
Its input is the lines that the [pager](chapter-pager.md) chose for the page.
It places their glyphs, drop caps, markers, rules, lines under and through text, and pictures in the page's list of glyphs, which the viewer then shows on the panel ([The glyph panel](glyph-panel.md)).
For each page, the viewer passes it the segment reader with the chapter open, the page's lines, where to draw the page, the margin and the page's height, and the drawer draws the page a step at a time.

For [reading statistics](reading-stats.md), `PageCharacters()` sums each completed line's length in characters, excluding lines that stand for a picture.
The drawer starts the count again with each drawing.

The drawer collects note references as it places their markers on the page.
It skips common return links, including raised links at the start of marked notes.
The viewer keeps the references for the visible page only.
When it returns from a [nested note](footnotes.md), it draws the parent page again and collects its references again.

## What it does

- **The drawer draws a page by reading the chapter again.**
  The pager records which lines are on a page, but not their text.
  So the drawer reads the blocks that the lines belong to again: the first by the chapter's index, and the rest in order after it.
  It goes to them with a cursor like the pager's ([How a chapter is read](chapter-pager.md#how-a-chapter-is-read)), but not with the block locations that the pager keeps: the viewer saves the page's place with the first block's position in the source document, which only the index records.
  It queries the face setting for each block's record and then for its runs, in the same order as the pager, so that each run receives the face the pager laid it out in.
  With an optional paragraph face the drawer [gathers adjacent text items](segment.md) one per step, using the same buffer limit and end check as the pager before placing any glyphs.
  It checks the entire paragraph even when the page starts halfway through it, so a missing character on an earlier line still determines the face.
  It passes each line's text to the line placer ([The line placer](line-placer.md)), with the pen at the block's margin, the baseline where the line's top and the block's line height put it, and, for a justified line, the extra space it has to spread.
  The drawer aligns a line left, right, or center as its block specifies.
- **The drawer indents a line that begins with spaces**, if the block preserves white space.
  The pager reports the width of the indentation (`ChapterLine::indent`), and the drawer adds it on the side where the block's lines start.
  - The indentation is part of the line, as in a browser.
    The drawer centers a centered line together with its indentation, and spreads the words of a justified line over the remaining width.
    Right-aligned text in a left-to-right block stays at the right margin.
  - The marker of a list item stays in its place.
  - The drawer also indents a picture that has its own line, but only as far as the picture's width allows.
- **The drawer draws a row of a table laid out side by side** as the pager placed it.
  It draws each line in its cell, at its own top, with the pen where its block's lines begin in that cell, and with as much room as its block's lines may be wide in the cell.
  The drawer makes the block's first line narrower by its indent and, in a left-to-right block, moves it further in by the indent.
  It draws a picture in such a row within its cell's columns.
  The pager lays out in order a row that holds a picture wider than its cell ([The chapter pager](chapter-pager.md)), so a picture in a row laid out side by side fits its columns at its line's height.
  Should one not fit, the drawer sizes it down to the columns' width, reduces its height in proportion, and draws it at the top of its line.
  It draws a rule's line in such a row within its cell's columns.
  The drawer draws no marker before a list item in such a row.
- **The drawer draws a drop cap beside its lines**, as the face setting lays it out ([The face setting](face-setting.md#drop-caps)).
  The drawer finds its characters in the block's text the same way the pager found them.
  The drawer fills a [bitmap](page-pictures.md#boxes-and-bitmaps) with each of its glyphs, and places the bitmaps with the page's glyphs.
  On a device, the [font worker](fonts.md#built-in-font-partition) fills them all in one step, from the capital's font file.
  Where the fonts image has outlines instead, the drawer fills a strip in each step.
  The capital's top is level with the cap height of the first line, and it stands on the baseline of the last line that its size calls for.
  A capital with a tail, such as a Q, has one more line beside it, and the tail hangs beside that line.
  The lines beside it begin as far in as the capital is wide or, in a block read from right to left, end that far short of the right edge.
  The first line begins with the first word after the capital.
  A capital that is a whole word, such as "I" or "A", has a space after it, which the setter leaves out of the line ([The paragraph setter](paragraph-setter.md)).
  The pager records the first line as beginning with the capital's characters, not with that word, so the drawer skips the spaces itself, by the setter's own rule for what a space is (`ParagraphSetter::IsSpace()`).
  The drawer logs each capital's layout and how long its bitmap took to fill.
  The capital shares the page's memory for bitmaps with markers and small inline pictures, and, on a device without PSRAM, with the glyphs of ordinary text.
  A capital from a font file that does not fit there goes in the unused end of the panel's list of glyphs, until the panel clears the page.
  If there is no room there either, or if the font worker cannot draw the glyphs, the drawer leaves them out and counts them in `Left()`, and the viewer's log line for the page reports them.
- **The drawer draws a drop cap that is a picture beside its lines**, at the size the face setting gives it ([The face setting](face-setting.md#drop-caps)).
  It finds the picture as the pager does: a picture that comes before any character of a block whose record states a drop cap.
  It adds the picture to the page's pictures ([Page pictures](page-pictures.md)) and places it where the block's lines start, or at the right in a block read from right to left, with its top level with the tops of the first line's capitals.
  The lines beside it begin after it, as they do beside a letter.
  The drawer places the picture only where the block's first line is on the page.
  It takes one of the page's eight picture boxes, and the drawer counts it as not placed if all eight boxes are in use.
- **The drawer places the marker before a list item** with the item's first line, if that line is on the page, as the face setting lays it out and positions it ([The face setting](face-setting.md#a-lists-marker)).
  It sits one space before the start of the line, on the line's baseline, or one space before the item's drop cap if the line stands beside one.
  Where the block is also the first block of items around the item, the drawer places those items' markers on the same line, each outside its own item.
  It may reach into the margin as far as the panel's edge, and no further.
  The face setting knows the margin, and where an item's marker would reach past the panel's edge, it moves the item's lines inward by as far as the marker would reach past that edge.
  `bn-pages` lays out a page with no panel around it and leaves such an item's lines where the book puts them, so a page that holds such an item may end at a different place in `bn-pages`.
  The drawer draws a marker that is a number, letters, or a shape the face has a character for as glyphs.
  It draws a circle or a square that the face has no character for as a bitmap, in the same memory as the capitals.
  It does not draw a marker that does not fit in the remaining space there, and counts it.
- **The drawer draws the line of a rule that the book shows as a line** in the rule's empty line, as the face setting lays it out ([The face setting](face-setting.md#a-rules-line)).
  A rule that the book shows as space is only its empty line.
- **The drawer draws a line under or through text that the book underlines or strikes through**, where the face setting places that line for the text's face ([The face setting](face-setting.md#lines-under-and-through-text)).
  The position is the face's font's own line, as the fonts image records it, or a line computed from the face where the image records none.
  The line placer reports where the text goes ([The line placer](line-placer.md)).
  The drawer draws one line of that kind for each stretch of a line of text that is underlined, or struck through.
  That line runs from the stretch's first glyph to the end of its last glyph, and covers the stretch's kerning, its spaces, and the justification spread among them.
  It does not cover the space after the last glyph, so a line under or through text ends at the stretch's last word.
  For text in two faces within one stretch, the drawer draws one line, at the height and thickness that the face of the stretch's first text specifies, raised or lowered as that text is.
  The drawer follows what the book's style sheets specify: Project Gutenberg's newer books underline every link, including their tables of contents and their web addresses, as a browser shows them.
- **The lines of rules and of text are rectangles of ink** in the page's list ([The glyph panel](glyph-panel.md#rectangles)), which take none of the memory for bitmaps.
- **The drawer draws a picture that stands alone in its block in its line**, and a large inline picture in the line of its own that the pager gave it (`kLinePicture`, [The chapter pager](chapter-pager.md)).
  The pager made that line as high as the setting sizes the picture ([The face setting](face-setting.md)), within the width of that line and the page's height.
  The drawer draws the picture as wide as that height makes it, within the line's width, and aligns it horizontally as the block's lines are aligned; in a justified block, the drawer places it where the block's lines start.
  It adds the picture to the page's pictures ([Page pictures](page-pictures.md)) and places it in the list as a box whose rows those pictures supply, once the viewer has made them.
  A page has at most eight pictures placed as boxes.
  The drawer does not draw a picture whose size the chapter does not know, or one past the page's eighth box, and counts it as not placed.
- **The drawer draws a small inline picture in its line of text**, where the line placer reports it ([The line placer](line-placer.md)).
  It asks the face setting for the picture's size as the pager did (`MeasureInline()`), and passes the picture's byte to the placer in the style that the setting returns, which leaves the picture's width in the line ([The chapter pager](chapter-pager.md)).
  The drawer does not look up the size of an inline picture that comes before the page's first line.
  Where the block began on an earlier page, the drawer still measures its drop cap, because the room beside the capital limits the width of every inline picture of the block.
  The picture's foot is on the line's baseline, or lower where the setting holds it within the line ([The face setting](face-setting.md)).
  The drawer adds the picture to the page's pictures as a bitmap ([Page pictures](page-pictures.md#boxes-and-bitmaps)), and places it with the page's glyphs, as it places a capital.
  The viewer fills the bitmap before it shows the page.
  A symbol that a book draws as a picture needs one bitmap for each size, however often the page has it.
  Where the memory for bitmaps has too little room, the page already has 32 different bitmaps of pictures, or the picture is wider or higher than 255 pixels, the drawer adds the picture as one of the page's eight boxes instead.
  A picture whose size the chapter does not record stays a character of the text around it, which the drawer draws as the mark a face has for a character it lacks.

The drawer treats an SVG file that an `img` names as any other picture.
The importer leaves out a drawing written in the document itself ([A document's blocks](document-blocks.md)).

The drawer does not draw a line under or through a drop cap: it draws only the capital's bitmap.

The drawer draws small capitals where the fonts image has them, as the face setting specifies ([The face setting](face-setting.md)); in a face that has none, it draws the lowercase letters a to z as capitals.

## A step at a time

The drawer waits for nothing but the font worker, and a step that waits for it can exceed the viewer's turn budget.
`Begin()` clears the area where the page will be drawn.
Each `Step()` does one piece of the drawing:

- goes to a block by the chapter's index, or reads a piece of the chapter (a step of [the segment reader](segment.md));
- passes the line placer at most 512 bytes of a block's text (`kFeedBytes`);
- or fills a drop cap: all of it from a font file, or a strip of it from the image's outlines.

The viewer steps the drawer for a turn's worth of time, about 20 ms, or in turns of 5 ms while it draws the next page ahead ([How it works a turn at a time](book-viewer.md#how-it-works-a-turn-at-a-time)).
If the drawer cannot read the chapter again, it stops drawing, logs a line that reports this, and returns why (`ReadStatus()`).
The viewer does not show that part of a page: it searches for the page and draws it once more, and then keeps the page on the panel or shows a note ([The book viewer](book-viewer.md)).
A picture's record that storage fails to read stops the drawing too, because the pager laid out the page by that record.
While it draws the page, the drawer finds where the page's first block began in the chapter's source document, and the viewer saves the page's place with it ([Where a book was left](book-viewer.md#where-a-book-was-left)).

The viewer passes the drawer what to draw into with each page (`PageDrawer::Target`): the list of the page's glyphs, the memory for the page's bitmaps, and the page's pictures.
Each of them must stay unchanged until the panel has shown the page or released it.

The drawer also tracks the furthest character reached on the page (`Through()`) for the [book percentage](book-progress.md).
It adds the end of each line to the character count before its block and takes the maximum across the page, since table cells can end in a different order on the panel.
A read failure clears the result.

## Its limits

- **Memory**: the drawer occupies about 0.9 KB on the device, as part of the viewer.
  If the fonts image has outlines, `Start()` also allocates about 12 KB for the painter that fills a capital from them.
  The list of a page's glyphs, the 16 KB for its bitmaps, and its pictures belong to the viewer, which provides them with each page.
- **Flash**: the painter that fills a capital from [outlines](fonts.md#outlines-for-letters-larger-than-text) shares its filler with drawings.
- **What a book can do to it**: cause a page to be drawn wrong, and nothing worse.
  It does not draw a capital or a marker with no room left for it, and does not place a picture whose size the chapter does not know, or one past the page's eighth box.
  It counts each of these for the viewer's log line.

## Tests

Its unit tests write bundles, have the pager lay out pages from them, and draw those pages into a glyph panel over a simulated panel.
They check that every letter of a page's lines is placed and nothing else is, that the drawer passes the line placer no more than 512 bytes of a block's text in a step, and that it reports where the page's first block began in the source.
They fail each read that drawing a page makes in turn, that of a picture's record included, and check that the drawer reports each one and draws the page whole once the file is open again.
The book viewer's tests, which draw through the drawer, check every kind of page it draws, with capitals, markers, rules, lines under text, pictures, and tables ([The book viewer](book-viewer.md#tests)).
