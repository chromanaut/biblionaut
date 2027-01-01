# The page drawer

`reader::PageDrawer` (`reader/page_drawer.h`) draws a page of a chapter for the [book viewer](book-viewer.md).
Its input is the list of lines that the [pager](chapter-pager.md) has chosen for the page.
Its output is a list of glyphs, bitmaps, pictures, and rectangles in the [glyph panel](glyph-panel.md), which the viewer then shows.

## Reading the text again

The pager records which lines are on a page, but not their text.
So the drawer reads the blocks (paragraphs, headings, and so on) that contain these lines from the chapter again.
It finds the first block with the chapter's index, and reads the other blocks in order.
It uses the same `BlockCursor` class as the pager ([How a chapter is read](chapter-pager.md#how-a-chapter-is-read)), but without the locations that the pager keeps, because only the index records the block's place in the source document (`Source()`).

Each line must look as the pager measured it.
So the drawer makes the same requests to the [face setting](face-setting.md) as the pager, in the same order.
It makes them first for the block, and then for each run, which is a stretch of text in one style.
Each run then gets the typeface in which the pager measured it.
If the setting chooses a typeface for a whole paragraph, the drawer gathers the paragraph's text before it places the first glyph.
It does this even if the page begins in the middle of the paragraph, because a character that the typeface lacks can change the choice from anywhere in the paragraph.

The drawer passes the text of each line to the [line placer](line-placer.md), which reports the position of each glyph.

## Lines

- **Alignment.**
  The drawer aligns each line as its block specifies.
  In a justified line, the placer spreads the remaining width over the spaces.
- **Leading spaces.**
  If a block preserves white space, a line can begin with spaces.
  The pager reports their width (`ChapterLine::indent`), and the drawer adds it on the side where lines start.
  As in a browser, these spaces are part of the line, so the drawer includes them when it centers a line.
  The drawer also indents a picture on its own line, as far as the picture's width allows.
- **Tables.**
  In a table row with cells side by side, the drawer places each line within the columns of its cell.
  A picture in such a row fits its cell, because the pager lays out the cells of a row one below another if a picture is too wide.
  If a picture is still too wide, the drawer makes it smaller.
  The drawer draws no list markers in such a row.

## Drop caps

A drop cap is a large initial beside the first lines of a paragraph.
The face setting decides its [size and position](face-setting.md#drop-caps).
The drawer gathers its characters as the pager does (`layout::CapitalGatherer`), and draws each glyph as a [bitmap](page-pictures.md#boxes-and-bitmaps).
On a device, the font worker, a separate task, draws all the glyphs in one step from the [font file](fonts.md#built-in-font-partition).
If the fonts image has [outlines](fonts.md#outlines-for-letters-larger-than-text) instead, the drawer fills one strip of a glyph in each step.

The lines beside a drop cap begin after it, or, in a right-to-left block, end before it.
A drop cap can be a whole word, such as "I" or "A", with a space after it.
The pager leaves this space out of the first line, so the drawer skips it (`ParagraphSetter::IsSpace()`).

The bitmap goes in the page's memory for bitmaps.
On a device without PSRAM, the glyphs of ordinary text use most of this memory.
If a drop cap from a font file does not fit there, the drawer puts it in the unused end of the glyph panel's list.

A picture can also be a drop cap, if it comes before the first character of a block whose record states a drop cap.
The drawer places it beside the lines, as one of the page's boxes.

The drawer does not underline or strike through a drop cap.

## List markers

The drawer places the [marker of a list item](face-setting.md#a-lists-marker) with the item's first line.
If that line is also the first line of the items around it, the drawer places their markers too.
A marker can extend into the margin, but not past the edge of the panel: the face setting moves the item's lines inward if the marker needs more room.
`bn-pages` has no panel, and does not move such lines, so its pages can end at different places from the viewer's pages.

Most markers are text.
If the typeface has no character for a circle or a square, the drawer paints it as a bitmap.

## Rules and lines under text

The drawer draws the [line of a rule](face-setting.md#a-rules-line), and the [lines under and through text](face-setting.md#lines-under-and-through-text), as [rectangles](glyph-panel.md#rectangles), which use no memory for bitmaps.

The drawer draws one rectangle for each stretch of underlined or struck text in a line.
The rectangle includes the spaces between the words, but not the space after the last word.
The typeface of the first text in the stretch sets the height and the thickness.
The drawer underlines all the text that the book's style sheets underline, and in many books that includes every link.

## Pictures

The drawer adds each picture to the page's pictures ([Page pictures](page-pictures.md)), and the viewer makes them before it shows the page.

- **A picture on its own line.**
  The pager has made the line as high as the picture.
  The drawer calculates the width from this height, aligns the picture as the block's lines are aligned, and adds it as a box.
  In a justified block, the picture is where the lines start.
- **An inline picture in a line of text.**
  The drawer requests its size from the face setting, as the pager did (`MeasureInline()`).
  It adds the picture as a bitmap, so a symbol that occurs several times on a page needs memory only once.
  If `PagePictures` rejects the bitmap, for example because it is too large, the drawer adds the picture as a box.
  If the chapter does not record the size of the picture, the drawer draws the glyph that the typeface has for a missing character.

An SVG file that an `img` element names is a picture like any other.
The importer leaves out an SVG drawing that is part of the document itself ([A document's blocks](document-blocks.md)).

## Footnotes and progress

While the drawer places the text, it collects the links to notes on the page ([Footnotes](footnotes.md)).
It skips links that probably lead back from a note to the text.
The viewer uses these links only for the page shown, not for a page that it prepares.

The drawer also reports these values:

- `Through()`: the last character that the page reaches, for the [book's percentage](book-progress.md).
- `PageCharacters()`: the number of characters on the page, for the [reading statistics](reading-stats.md).
- `Source()`: the place of the page's first block in the source document, which the viewer saves with the [reading position](book-viewer.md#where-a-book-was-left).

## Steps

`Begin()` clears the page, and each `Step()` does one piece of work:

- It reads a piece of the chapter.
- It passes at most `kFeedBytes` of text to the line placer.
- It fills a strip of a drop cap, or the font worker draws the whole drop cap.

The viewer calls `Step()` until its [turn](book-viewer.md#how-it-works-a-turn-at-a-time) is over.
The drawer waits only for the font worker, and such a step can take longer than the turn.

## Failures and limits

If the card fails, or the chapter is damaged, the drawer stops, logs a line, and reports the reason (`ReadStatus()`).
The page is then incomplete.
The viewer does not show it, but finds the page and draws it once more.
If that fails too, the page shown stays on the panel, or the viewer shows a note if the panel shows no page of the book.

If there is no room for a part of the page, the drawer leaves it out, and draws the rest.
This applies to drop caps and painted markers that do not fit in the memory for bitmaps, and to pictures when all the boxes of a page are in use.
The drawer also leaves out a picture on its own line if the chapter does not record the picture's size.
`Left()` counts these parts, for the viewer's log line.

The viewer provides the memory for each page (`PageDrawer::Target`).
If the fonts image has outlines, `Start()` also allocates about 12 KB for `draw::LetterPainter`, which fills drop caps.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='PageDrawer.*'
```

These tests lay out pages with the pager, draw them, and check the glyphs and their positions.
They also make each read of the card fail, one at a time, and check that the drawer reports the failure.
The [book viewer's tests](book-viewer.md#tests) draw pages with drop caps, markers, rules, pictures, and tables.
