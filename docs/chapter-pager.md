# The chapter pager

The chapter pager (`layout/chapter_pager.h`) lays out the pages of a chapter.
An imported chapter is a sequence of blocks, such as paragraphs, headings, and table cells, which the bundle stores as a [segment](segment.md).
The pager reads the blocks, lays out each one in lines with the [paragraph setter](paragraph-setter.md), and passes the lines to the [page chooser](page-chooser.md) until the page is complete.
The [book viewer](book-viewer.md) gets every page that it shows from the pager.
[`bn-pages`](pages.md) prints and draws its pages on the desktop, and the [pages check](pages-check.md) times them on a device.

Three smaller headers serve code that does not need the pager itself:

- `layout/chapter_lines.h` holds the records in which the pager returns a page (`ChapterPlace`, `ChapterLine`, and `ChapterPage`).
- `layout/block_setting.h` holds the interface through which the pager requests the measures of a block (`BlockSetting`), and the rules that all of its implementations share.
- `layout/capital_gatherer.h` holds `CapitalGatherer`, which finds the characters of a drop cap, a large initial beside the first lines of a paragraph.
  The pager and the [page drawer](page-drawer.md) both use it, so they find the same drop cap.

## Requesting a page

A place in a chapter is a block and a number of characters into the block.
Each byte of text counts as one character.
An inline picture, which is a picture within a block's text, such as an `<img>` in a `<p>`, also counts as one.
The pager identifies a line by the place of its first character, and a page by its first line.

The pager does four kinds of work:

- `BeginDown()` finds the page that begins with the line that holds a place.
  The pager fills this page *down* from its first line.
- `BeginUp()` finds the page that ends just above a line.
  The pager fills this page *up* from its last line.
  The book viewer uses `BeginUp()` when the reader turns back.
- `BeginAbout()` finds the page to show when the reader enters a chapter at a place.
  The page begins with the line that holds the place, or slightly above that line if it is kept with the lines above it.
- `BeginLines()` passes the lines of one block to a sink, without choosing a page.

The caller then calls `Step()` until it returns false.
Each step does a small, bounded amount of work, so the application's loop keeps running.

The pager returns a page as line records, in an array that the caller provides, and not as text.
The code that draws the page reads the text again.

The pager does not know what a block's style means in pixels.
It requests widths, heights, spaces, and fonts from a `BlockSetting`, called the *setting* below.
In the book viewer, this is the [face setting](face-setting.md).

## The space and the page breaks around a block

The space above a block's first line is the space after the previous block plus the space before this one.
A page always begins with the first line of a chapter, and with the first line of a block whose style requests a page break before it.
A block that produces no line, such as a rule or a block of only spaces, becomes one empty line.
Every line is at least one pixel high, whatever the setting returns.

## Lines kept together

The pager fills each page, even if that leaves one line of a paragraph alone at the bottom of a page or at the top of the next.
On a small screen, a page that ends a line or two short looks worse than such a line.
So the pager ignores the `orphans` and `widows` properties of CSS, whose default is two lines.

A page does not break in these places, unless the lines kept together need more than a page:

- between two blocks, if the book keeps the first with the next block or the second with the previous block;
- inside a block whose style keeps its lines together;
- between the first two lines of a heading, and between its last two lines;
- between the first two lines of a block that is kept with the previous block, so a heading has at least two lines under it;
- between the lines beside a drop cap;
- between a large picture in a paragraph and a line of text directly below it;
- between such a picture and the previous line, if the picture is the paragraph's second line;
- between the last two lines of a paragraph that has such a picture.

A picture therefore stays with a caption of one or two lines that ends its paragraph, and with a caption of one line that begins it.

For these rules, a heading is also any block that the book keeps with the next block, because many books mark their titles only in that way.

The pager can apply the rules about a last line only once it knows which line is last.
The setter marks each line that ends a paragraph or ends at a forced break.
The pager holds back such a line until the next line arrives or the block ends.

## Paragraphs that continue in another block

The importer splits a very long paragraph into several blocks, each of which continues the previous block ([Paragraphs longer than a block](chapter-import.md#paragraphs-longer-than-a-block)).
The pager lays out one block at a time, but hides the split as far as it can:

- If the next block continues the current block, the pager lays out the current block's last line like a line in the middle of a paragraph.
- The first line of the next block has no space above it, and a page may break above it unless its block keeps its lines together.
- The rules for the first two and the last two lines of a paragraph apply only at the paragraph's real start and end, and not at a split.

One effect remains visible.
The setter chooses the lines on the two sides of a split separately.
A line or two near the split may therefore end at a different word than in an unsplit paragraph.

## Inline pictures

The setter lays out only text, so the pager passes an inline picture to it as one byte, `kPictureByte`.
Unless the picture is large (below), the byte has a style that carries the picture's width (`PictureStyle()`), so the line has room for the picture, and the page drawer draws the picture there.
If the chapter does not record the picture's size, the byte stays in the style of the text around it.

A large inline picture, such as an illustration inside a paragraph, would be unreadable at the height of a line of text.
The pager therefore gives it a line that holds nothing else and is as high as the picture, and marks that line with `kLinePicture`.
A picture is large if the book shows it at least as high as a drop cap of two lines, or wider than a drop cap may be (`PictureStandsAlone()`).
The line above the picture ends as if the text had a line end there, so it is not justified.

Two kinds of large picture stay in their lines of text, scaled down to the line's height:

- any large picture after the first `kMostLonePictures` of a block, because the pager stores the position and height of each until the setter returns its line;
- any large picture in a block that has a drop cap beside its first lines, because those lines must all have the same height.

In a block that is itself a picture, the lines are as high as the picture if the picture comes before any text and is not a drop cap.

## Drop caps

A block's record states how many of its first characters form a drop cap ([Drop caps](chapter-import.md#drop-caps)).
The setting decides how large the drop cap is, how many lines are beside it, and how much narrower it makes those lines ([Drop caps](face-setting.md#drop-caps)).
The pager then lays out the rest of the block without those characters.

- The record of the block's first line includes the drop cap's characters, so every place in the block is on a line.
  The line's width excludes them.
- Each line beside the drop cap records how many such lines remain (`ChapterLine::beside`).
  A page shows all of them or none.
- If the block has too few lines, the pager makes its last line higher, so the next block begins below the drop cap.

A picture that comes before the block's text can also be a drop cap: a decorated initial.
The number of lines beside it depends on the size at which the book shows it, compared with ordinary text of a book (`BookPictureSize()`, `DroppedPictureLines()`).
A wide picture is an illustration, and is never a drop cap.

The pager makes no drop cap if the setting returns no lines beside it, or if it would be as wide as the block's lines.
The pager then lays out the characters as ordinary text, or the picture like any other picture.

## Tables

The pager lays out a table row side by side: each cell's blocks are one below another in the cell's own columns.
To the page chooser, such a row is one line, as high as its highest cell.
So a page never breaks inside the row, and the page's records hold every line of every cell in it.
The records after the row's first have the flag `kLineSameRow`.

A screen of this size is often too narrow for a book's table.
The pager lays out a row **in order**, with its blocks one below another across the full width of the page, if any of these is true:

- columns of equal width would be narrower than the setting allows;
- a cell contains another table;
- the row is higher than a page;
- the row has more lines than the caller provided records;
- a cell contains a picture that is wider than the cell, and that is large or is itself the block;
- a cell is so narrow that the setter must cut a word, and the page is wider than the cell.
  The pager therefore never cuts a number in a cell if the number fits on the page.

The decision depends only on the row, the columns of its table, and the size of the page, so the row looks the same however the reader reaches it.
The pager often finds the reason only partway through a row.
It then stops, and starts the row again in order.
It remembers the decision for the last few rows.

In a row laid out in order, the pager keeps a picture that begins a later block with the previous line, if the picture is large or is itself the block.
If the row begins with a picture that is wider than its cell, the pager keeps the next block with that picture.
A picture and its caption in two cells therefore stay on one page.

### Finding a row

Each block in a cell records how many blocks back its row and its table begin ([Importing a chapter](chapter-import.md)).
From any block of a row, the pager goes to the row's first block through the chapter's index, and lays out the row from there.
The row ends at the first block that belongs to another row or to no cell.
The pager treats a block that does not record where its row begins as a block outside a table.

A table has as many columns as the cells of its first row span.
The blocks after the first row record that number, but the blocks of the first row do not, because the importer writes them before the row is complete.
So the pager reads the heads of the first row's blocks to count the columns, before it lays out the row.

Some books put a whole chapter into one cell, and counting would then read the whole chapter before its first page.
To avoid this, the pager assumes one column if the chapter's directory shows that the table may have only one (`SegmentReader::MayHaveColumns()`).
It counts the columns only if it meets a cell that spans several, or if the row begins with a picture.
It also stops counting when the row has more blocks than the caller provided line records, because the pager lays out such a row in order in any case.

### The widths of the columns

The chapter's [columns page](segment.md) for a table holds the longest word and the longest block of each column, in characters.
`ShareColumns()` (`layout/table_columns.h`) multiplies these lengths by the width of an average character, and uses the first of these methods that fits the page:

1. Every column is as wide as its longest block.
2. Every column is at least as wide as its longest word, with half of the word's width to spare for capitals and wide letters.
   Columns with long blocks get more of the remaining width.
3. Every column is as wide as its longest word, with little to spare.
   At most `kMostWordCharacters` characters of a word count, because a longer word can usually be hyphenated, and a number rarely has more.
   If necessary, the gaps between the columns are half as wide, and the widest columns become narrower.

In the first two methods, no column is narrower than the setting's narrowest column.
In the third, a column of short numbers can be half as wide as the narrowest column, and leaves its space to the other columns.
If the table has no columns page, or more columns than a columns page can hold, all columns have the same width.

The widths do not depend on the content of any single row, so the columns line up through the whole table.

`PlaceCell()` places a block's lines in its cell.
The margins of a block in a cell are the sum of the cell's padding and the margins around the table, and the record does not separate the two.
On a side that faces another column, `PlaceCell()` therefore limits the margin to `kMostMarginBetweenColumns` gaps, so the margins around the table count only at the two ends of the row.
The margins never use the width that the column's longest word needs.

## How a chapter is read

The pager reads a block from its head to its end, and can continue from there with the next block.
To reach any other block, it uses the chapter's index.
`BlockCursor` (`layout/block_cursor.h`) moves the segment reader between blocks, also for the [page drawer](page-drawer.md).

- **A page that begins where the previous page ended.**
  The pager continues from the previous page.
  The line records after that page's own hold the lines that did not fit, and the pager offers those to the page chooser first.
  Then it passes the rest of the block to the setter.
  So when the viewer counts a chapter's pages from the first to the last, the pager lays out each block once.
- **Any other page that begins partway down a block.**
  The pager lays out the block from its start, and skips the lines above the page.
  The maximum length of a block therefore limits this work.
- **A page filled up.**
  The pager lays out the page twice: first from its end upward, to find where it begins, and then from there down, for its lines.
  If the pager reaches a line that must begin a page, it returns the full page that begins with that line.
  A reader who turns back to the start of a chapter therefore sees the chapter's first page.
- **The previous block.**
  To lay out a block, the pager needs the space after the previous block, and whether the book keeps that block with the next.
  It remembers both for the last `kBlocksRemembered` blocks, and otherwise reads the head of the previous block.
- **The locations of blocks.**
  To fill a page up, the pager goes from each block to the previous block.
  The index page and the blocks share one file buffer, so an index lookup for every block would read both again each time.
  The pager therefore keeps `kPlacesKept` locations (`layout/known_blocks.h`).
  At each lookup, the cursor copies the locations of the previous blocks from the index page, so one lookup is usually enough for a whole page.
- **The sizes of pictures.**
  Reading a size from the chapter's directory displaces the text in the segment reader's buffer.
  The pager remembers the last few sizes, because a book often repeats a small icon.

The caller must call `Forget()` when the segment reader opens another chapter, or when the setting's measures or hyphenators change.
Otherwise, the pager would use what it remembers of the old chapter or the old measures.

### Continuing from the previous page

Between two pages, other code can use the segment reader, the setter, and the setting.
For example, the page drawer reads the page's text.
Each of the three counts its uses (`Uses()`), and the pager stores the counts at the end of each page.
If a count has changed since then, or if the caller requests another page height, the pager lays out the block again from its start.
The caller gets the same page either way.

The pager also lays out the block again in two cases in which it cannot keep the lines below the page:

- The records have no room for all the lines.
- A table row laid out side by side did not fit.
  The chooser takes the row as one line, but the records hold the lines of its cells.

### A font for a whole paragraph

A font may lack some characters, so a caller may want to use it only for paragraphs in which it has every character.
That choice needs the paragraph's whole text.
The pager supports two ways to choose the font: the setting's `MeasureParagraph()`, and a `ParagraphSource` that the caller provides.

Before the setter receives any text, the pager gathers the paragraph in the segment reader's buffer.
It offers the text only if the paragraph is in one style, has no link and no picture, and fits in `epub::kSegmentMostItem` bytes.
It does not offer a paragraph that has a drop cap, that is split into several blocks, or that is in a row laid out side by side.
A paragraph that the pager does not offer keeps the setting's usual font.

## Limits

- **Memory.**
  The caller provides all of it: the setter with its memory, the entries for `PageFromBottom`, and the line records.
- **Lines that the page does not show.**
  The pager may lay out text above the page's first line and below its last line.
  For a page filled down, this is at most `kMostUnshownDown` characters, and less if the page continues from the previous one.
  For any other page, it is at most `kMostUnshown` characters, and the pager also lays out the page's own lines twice.
  Lines that move to the next page together, and rows that the pager lays out again in order, add to this.
  Laying out text takes about 15 µs per character on an X4, so a full block takes about an eighth of a second.
- **Line records.**
  A page has no more lines than the caller provided records.
  If they run out, the page is shorter than it could be and `ChapterPage::cutShort` is true, but no line is lost: the lines that did not fit are on the next or the previous page.
- **A step** makes at most one call to the segment reader that reads, or one call to the setter that lays out text.
  `LastStep()` reports what it did.
  A page that continues from the previous one may need no step, if the lines kept for it fill the page.
- **Damaged chapters.**
  Every failure is a status, and no bytes can make a page of several lines higher than the page height that the caller requested.
  If a damaged index makes the two passes of a page filled up read different lines, the pager drops lines from the top until the rest fit, and sets `cutShort`.
  The segment reader can check a block's checksum only at the block's end.
  A sink may therefore receive lines of a block that later turns out to be damaged, and the pager does not detect damage in the unread part of a block.
- **Tables.**
  The pager lays out a cell that spans several rows only in its first row, and leaves the cell's column empty in the others.
  It does not keep a row of header cells with the next row.
  In a row laid out side by side, it lays out a drop cap as ordinary text.
- **Drop caps.**
  The pager places a picture that is too wide for a drop cap above the paragraph's text, although the book may place the text beside it.
  The hyphenator receives the first word without its drop cap, so it may hyphenate the word in a different place.

## Tests

```
./build/host/tests/layout_tests --gtest_filter='*ChapterPager*:BlockCursor.*:KnownBlocks.*:TableColumns.*:CapitalGatherer.*:Dropped*:BookPictureSize.*:PictureStandsAlone.*'
```

The tests in `tests/unit/layout/chapter_pager_test.cpp` compare the pager with a second implementation (`tests/support/pager_reference.h`), which lays out each block's whole text and adds up the heights of all the lines.
When you add a rule to the pager, add it there too.
For rows laid out side by side, the tests contain their own computation.

The fuzz target `fuzz_chapter_pager` makes the same comparison for generated chapters, and also gives the pager damaged segments ([Fuzzing](fuzzing.md)).
