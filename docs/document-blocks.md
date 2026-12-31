# A document's blocks

A bundle stores a chapter as blocks of text, each with a record of how it is laid out ([The bundle](bundle.md)).
A document has no blocks: it has elements, with text anywhere among them.
`epub/document_blocks.h` finds the blocks.
A `DocumentBlocks` walks through a document together with a `StyleStack` ([Computed element styles](element-styles.md)).
Its caller calls it when each element opens and closes, and where text or a picture occurs.
It reports where each block begins and ends, the block's kind and its record, and how the text at any point is styled.
It stores none of the text and writes nothing: the code that passes a chapter's blocks to the writer of its segment does that ([Importing a chapter](chapter-import.md)).

**The rules it follows.**

- **The content makes a block, not an element.**
  When no block is open, a block begins at the first text that is more than white space, or at a picture or a `br`.
  The block ends where a block element opens or closes.
  So an element that contains only blocks does not make a block itself.
  Text directly inside a `div`, an `li`, or a `td` is a block.
  Text beside blocks in one element makes one block before them and another after them.
  A line of verse written as a `span` that the book makes a block element is a block.
  An empty element makes no block, except an item of a list (below).
- **Its kind** comes from the nearest enclosing element that names one.
  A block inside `h1` to `h6` is a heading, with its level.
  The first block that begins inside an item of a list, however deeply nested, is a list item.
  The first block that begins inside a `td` or a `th` is a table cell.
  Any other block is a paragraph, including the later blocks of a list item or a cell.
  An `hr` is a block by itself, a rule.
  The rule's record holds whether the book shows it as a line, which is whether the `StyleStack` reports a line along the top or the bottom of its `hr` ([Computed element styles](element-styles.md)).
  A book that removes the border shows the rule as a space.
- **An item's marker and number** belong to the first block that begins inside the item, whatever its kind: a heading in an item has them.
  An item's number is its own `value`, if it has one.
  Otherwise it is one more than the number of the item before it in its list, and the first item's number is the list's `start`, or 1.
  A rule has no marker.
- **The markers of outer items.**
  Where an item's first block is also the first block of the items around it, as in a list nested directly in an item (`<li><ul><li>`), the block's record also holds their markers and numbers, from the nearest outward.
  For each, the record holds how far the block's start side is in from that item's start side: the margins and paddings of the block elements between them, on the right in a block read from right to left.
  A browser draws all of those markers beside the block's first line, each outside its own item, and so does the book viewer ([The face setting](face-setting.md#a-lists-marker)).
  The record leaves out each outer marker that is none, and holds at most three (`kMostOuterMarkers`), the nearest.
  `MarkersLeftOut()` counts each marker that it leaves out beyond those three.
- **An empty item** of a list, one in which no block began by the time it closes, is a block of one empty line, so that its marker shows, as it does in a browser.
  An item whose marker is none makes no block, and neither does an item inside a drawing (below), whose line ends are not shown.
  A rule in an item is not something in it, but an `hr` that a book makes a list item is a rule, and no empty line follows it.
- **A reversed list** (`<ol reversed>`) counts down: each item's number is one less than the number of the item before it, or its own `value`.
  Its first item's number is its `start`, or else the number of items in the list, as HTML specifies.
  `DocumentBlocks` reads a document once, so it learns that number only at the list's end.
  For a reversed list with no `start`, the caller therefore walks through the document a second time: `NeedsAgain()` returns true after the first walk, and the second walk begins with `BeginAgain()`, which keeps the counts.
  In the first walk, `DocumentBlocks` numbers such a list's items up from 1, as it numbers any other list's.
  The second walk numbers them down from the count, and reports the document's blocks.
  A document with no such list needs one walk, and no book in `corpus/` has one.
  `DocumentBlocks` counts the items of the first 16 such lists in a document (`kMostCountedLists`).
  It numbers the items of any list after those up from 1, and `ListsLeftOut()` counts each such list.
  `reversed` on a `ul` does nothing, as in HTML.
- **`br`** ends a line of the open block.
  When no block is open, a `br` begins one, which produces the empty line that books mean by it.
  A `br` does this whatever display the book sets for it, unless the book hides it (`display: none`).
- **`wbr`** is a place where a line of the open block may end (`BlockChange::mayEnd`), whatever display the book sets for it.
  It begins no block, and in a drawing it is nothing.
- **Its lines** (their alignment, their size, the spacing between them, the first line's indent, their direction, and their white-space handling) follow the nearest enclosing block element.
  What an inline element sets for them does not apply to the block.
- **Each side** of a block has the sum of the margins and the paddings of every block element that contains it, kept in their three units.
  `auto` counts as zero there.
- **The space above** a block is the largest of the margins that meet there, which is CSS's own rule, not their sum.
  The margins that meet are the bottom margins of the elements that closed since the previous block and the top margins of the elements that opened.
  When some of them are negative, the space is the largest positive margin (or zero, if none is positive) plus the most negative one.
  When their units differ, `DocumentBlocks` compares them at 16 pixels to the em and a page 30 em wide, and the winning margin keeps the unit it was written in.
  `DocumentBlocks` adds padding to the space, and the padding keeps the margins on either side of it apart.
  It adds the height that the book sets for an empty element the same way.
  It ignores a height in percent, as CSS does where the element's container has no height of its own.
  The record of the block below the space carries all of it, and no record carries a space below a block.
- **Where a page may break.**
  `DocumentBlocks` records a page break after a block as a page break before the block that follows.
- **What is kept on one page.**
  A block is kept together if any block element around it is (`break-inside: avoid`).
  A block directly inside an element that is kept with what follows it, such as a heading, records that it is kept with the next block.
  Any block may also record that it is kept with the block before it, and does where CSS allows no page to end between the two:
  - An element that is kept with what follows it closed between them.
    So the text after a heading is kept with the heading's last line where the heading is written as blocks of its own, as in `<h2><span>Chapter I</span><span>Loomings</span></h2>` with `span { display: block }`.
    A `div` or an `hgroup` that is kept with what follows it works the same way.
  - An element that is kept with what precedes it (`break-before: avoid`) opened between them, and the block is its first.
  - One element that is kept together is around both of them.

  A block does not record that it is kept with the block before where that block already records that it is kept with the next.
  An empty element between the two blocks changes nothing, and an element in which no block begins keeps nothing.
  A page break between two blocks takes precedence: the pager begins a page there whatever is kept.
  Of the blocks inside one heading, only the last is kept with what follows, so a page may still end between two of them.
- **Floated and centered blocks.**
  A block inside a floated block element records that it is floated.
  A block whose element has a width and `auto` for both side margins, which is how a book centers a block, records that it is centered, and records the width.
  The blocks inside a centered element (`<div class="letter"><p>`) stand in the element's column.
  Where the width is a percentage, `DocumentBlocks` adds to each side of those blocks half of the page's width that the element's width, margins, and padding leave free: 20% for a width of 60%.
  A width in any other unit adds nothing to them, because whether anything is left beside it depends on the page.
  Nor does a centered table, or a centered element around a table, add anything to the table's blocks: the pager takes a block's sides from the width of its cell, not of the page.
- **A note's text.**
  A block that begins inside a note records that it is a note's text.
  A note is an element that the book marks as one, as the EPUB and DPUB-ARIA vocabularies name a note: its prefixed `type` (`epub:type`) has the word `footnote`, `endnote`, or `rearnote`, or its `role` has the word `doc-footnote` or `doc-endnote`.
  The bare word `note` does not make a note: books mark callout boxes, sections about their sources, and whole chapters of notes with it, and none of those is a note that a reference leads to.
  `DocumentBlocks` compares the words as written, in the case the vocabularies give them, as the importer does for a note's reference ([Importing a chapter](chapter-import.md)).
  A `type` with no prefix is no note: an `ol`'s `type` numbers its items.
  The words that name a whole list of notes (`footnotes`, `endnotes`, `doc-endnotes`) do not make a note, so the heading of such a list is not a note's text, and each note inside it is.
  A block that began before a note opened, such as a paragraph with an inline note inside it, is not a note's text.
  The record only says what the block is: `DocumentBlocks` reports a note's text where the book puts it, like any other block.
- **Where its cell is.**
  A block that begins inside a table cell (a `td` or a `th` that is a block element), whether it is the cell's first block or a later one, records:
  - which table of the document the cell is in, counted from 0 in the order the tables open;
  - its row, counted from 0 in the order the table's `tr` elements open, whatever row group each is in;
  - its column, which is the first column of its row that no cell of a row above holds by its `rowspan`, as HTML lays out a table;
  - its `rowspan` and `colspan`, each 1 for any value that is not a whole number of at least 1 written in at most nine digits, and capped at 255;
  - whether it is a `th`;
  - how deeply its table is nested in tables, 1 for a table that is in no other.

  A row group (`thead`, `tbody`, `tfoot`) ends the rowspans of the rows before it, both when it opens and when it closes.
  A cell before the table's first `tr` begins the first row, a cell outside any row after that is part of the last row that began, and a cell inside a cell of the same table is part of that cell.
  A block in a table nested inside a cell has the inner table's cell.
  A block in the inner table but outside its cells, or after the inner table, has the outer table's cell.
  The record also names the outermost table that has a cell open, and that cell's row, so that the importer can find where its row begins ([Importing a chapter](chapter-import.md)).
  `DocumentBlocks` recognizes tables by their elements' names: it does not track an element that a style sheet makes `display: table`, and does not treat a `td` that a style sheet makes inline as a cell.
  `DocumentBlocks` tracks tables nested up to four deep, and the rowspans of 64 columns of each.
  It treats a table nested deeper than that as no table, so that table's blocks have the cell around it.
  A rowspan beyond those columns holds nothing in the rows below.
  `TablesLeftOut()` counts each such table and rowspan.
  The code that lays out the table decides the widths of the columns.
- **Drop caps**, in the two ways a book writes one inside its paragraph.
  The importer finds a third itself: a picture in a floated block before the paragraph ([Importing a chapter](chapter-import.md)).
  A block's record carries the first-letter style (`p::first-letter`) of the nearest enclosing element that has such a style and whose first block it is, and whether that rule floats the letter.
  A block also records that it begins floated if its first text is inside a floated inline element (`<span class="dropcap">`), and the call that closes that element reports where the floated text ends (`BlockChange::floatEnds`).
  The code that reads the text decides which of these are capitals rather than a bullet or a number.
- **Which values the book set.**
  Most values in a record come with whether the book set them, as most values of an element's style do.
  The space above is the book's if the winning margin was the book's, or if a padding or a height that was the book's was added.
  If only zero margins met there, the space is the book's if the book set any of them.
  A side is the book's if any part of its sum is.
  That a block is kept with the one before is the book's unless only a heading's default keeps them.
- **Drawings.**
  An `svg` written in the document is a drawing, and nothing draws one, so of everything inside it only its pictures are shown.
  Its text, its line ends, and its rules are part of the drawing, and are not shown: a `<text>` label or a `<desc>` never becomes part of a paragraph.
  Neither are the quotation marks that a `q` inside a drawing generates, which are text.
  A book usually writes a drawing to make a cover fill the screen, as an `svg` around a single `image`, and that picture is shown as any other.
  A drawing that is hidden is not shown at all, as any hidden element is.
  The elements inside a drawing still end and begin blocks as their display says, which matters only where a book makes one a block element around a picture.
  HTML that an SVG `foreignObject` holds is part of the drawing too, so of it only its pictures are shown.
  `DrawingsLeftOut()` counts each drawing that has text that is more than white space, a line end, or a rule in it, or no picture, and the importer adds that count to what it left out of the chapter ([Importing a chapter](chapter-import.md)).

**It does not report** anything about the text itself, links, which of the book's pictures a picture is and its size, the widths of a table's columns, or what a drawing draws.
The code that writes a chapter handles all but the last.
The caller recognizes which elements are pictures, and calls `Picture()` for each one.
`IsPicture()` returns the same answer for every caller: an `img`, or an SVG `image` with or without a prefix, in letters of either case.
`IsDrawing()` does the same for an `svg`.

**How much memory.**
In memory that the caller provides, `DocumentBlocks` uses 360 bytes for the language tags and then 82 bytes for each open element, 34 of them for the `StyleStack`: 2,984 bytes for 32 open elements.
Tracking tables and where each cell is uses 672 bytes in the object itself, whatever memory the caller provides.
Counting the items of reversed lists uses 80 more, following drawings 8 more, the markers of outer items that a block's record holds 64 more, and what is kept with the block before 16 more, which makes a `DocumentBlocks` 1,088 bytes on the device.
`DocumentBlocks` keeps as many open elements as its memory has room for, and never more than 255 (`kMaxLevels`).
The `StyleStack` counts an element nested deeper than that, and the element inherits the values of the deepest kept element.
Such an element, if it is a block element, still ends the open block when it opens.
It also ends the open block when it closes, if it is no more than 64 levels deeper than the deepest kept element.
What it sets when it opens still counts: its top margin and padding, a page break before it, that it is kept with what precedes it, and its first-letter style.
What would have waited until it closed does not count, and neither do its sides or the kind it would assign to a block.
One call does the work of the `StyleStack`'s call, reads an element's attributes at most twice more (for whether it is a note, and for a list's or an item's number), reads each byte of a text at most once, and, where a block begins, looks once at each kept open element and each open table, and once more at the innermost element that the block before is inside too.
An element of a table looks at each of the 64 columns at most twice.
`MostWorkFor()` returns the most work a call can do.

`bn-css cascade --blocks` and `bn-css document --blocks` print a document's blocks:

```
./build/host/tools/css/bn-css cascade --blocks chapter.xhtml book.css
```

The tool walks through every document twice, so that it numbers a reversed list's items as a second walk does: it prints nothing in the first walk, and begins the second with `BeginAgain()` where the first walk needs it.

For the style sheet in [Style sheets](css.md) and the document in [The rules table and the cascade](css-cascade.md):

```
B paragraph
R align: center book
R indent: 0 book
R margin-left: 0 book
R margin-right: 0 book
R space-before: 0 book
S text italic; text-book italic; family serif book
E
B heading 2
R align: center book
R size: 1500
R margin-left: 0 book
R margin-right: 0 book
R space-before: 3em book
R break-before
R keep-with-next
S size 1500; text bold; family serif book
E
B paragraph
R indent: 0 book
R margin-left: 0 book
R margin-right: 0 book
R space-before: 1.5em book
S family serif book
E
B paragraph
R indent: 0 book
R margin-left: 0 book
R margin-right: 0 book
R space-before: 1em book
R first-letter floated: size 3000 book; family serif book
S family serif book
S text italic; family serif book
S family serif book
E
```

`B` begins a block and names its kind.
`R` is one value of the block's record: there is a line for each value that differs from the record of a block for which the book sets nothing, with `book` after a value that the book set.
`S` is the style of the text from that point on, and `E` ends the block.
An `S` line includes `transform uppercase`, `lowercase`, or `capitalize` for text whose letters the book's `text-transform` puts in another case, which the importer applies ([Casing text](text-caser.md)).
It includes `letter-spacing 120` for text whose letters the book spaces by 120 thousandths of the reader's text size.
`L` ends a line, `P` is a picture, and `F` marks where the floated text that began the block ends.
A block that is kept with the one before it has a line `R keep-with-previous`.
A block in a cell has a line `R cell: table 0 row 1 column 2 spans 1x2 header depth 1`, with `header` only for a `th`, and a note's text has a line `R note`.
The first block of an item has a line `R marker: circle 1`, and then a line `R outer-marker: decimal 4 2em+8px` for each outer item, with how far the block's start side is in from that item's.
An empty item's block is `B`, its record, `L`, and `E`.
The heading has 3 em of space above it, which is its own `margin-top: 2em` at one and a half times the reader's text size.
The paragraph after it has 1.5 em, which is the heading's bottom margin, because the paragraph's own top margin is zero.
The last paragraph's first letter is three times the text's size, and floated.
With `--sum` it prints one line, with the checksum of those lines and the counts:

```
blocks 347e3303 elements=8 lines=35 table_bytes=334 nodes=2 level_bytes=2 left_out=0 too_deep=0 too_many_classes=0 too_many_tests=0 most_work=73 blocks=4 paragraphs=3 headings=1 list_items=0 rules=0 cells=0 line_ends=0 pictures=0 markers=0 first_letters=1 floated_letters=1 begin_floated=0 floated=0 notes=0 centered=0 in_cells=0 tables_left_out=0 lists_left_out=0 drawings_left_out=0 markers_left_out=0 blocks_most_work=5 work_over=0 languages=0 styles_too_deep=0 page_margins=2 inherits_of_own=0 languages_left_out=0 not_shown=0 nowraps_wrapped=0
```

`tools/check-books.py --css-report` totals the blocks over the first documents of each book in a folder.
Over `corpus/`:

```
The blocks of the 141 documents that the script compared: 6895 blocks:
  5368 paragraphs, 243 headings, 332 list items, 905 table cells, 47 rules
       332  in   12 books  a list item's marker, on the item's first block
      2876  in   17 books  a line ended by br, or an empty item's line
        40  in   15 books  a picture
         1  in    1 books  a first letter with its own style
         1  in    1 books  of those, floated: a drop cap
         0  in    0 books  a block that begins in floated text
        12  in    1 books  a block inside a floated element
         8  in    2 books  a block of a note's text
        53  in    4 books  a block centered by its margins
       930  in   11 books  a block in a table cell, which records where the cell is
         0  in    0 books  a table nested deeper than the tracked depth, or a rowspan beyond the tracked columns
         0  in    0 books  a reversed list past those whose items are counted
         0  in    0 books  an outer item's marker past those a block keeps
         0  in    0 books  a drawing (svg) with text, a line end or a rule in it, or no picture
  the most work for one call: 18 at the median, 64 for nine in ten, 64 at the most
```

**How it is tested.**
The unit tests have a test for each rule above.
An end-to-end test (`tests/e2e/blocks_tool.py`) compares them with a second computation of the blocks in Python, by a different method (`tests/e2e/reference/blocks.py`).
The firmware's code walks through a document once, or twice for a reversed list, and reports what it knows about each block when the block begins.
The second computation instead keeps the whole document, flattens it into one list of positions, and answers every question from that list.
The two must agree line for line on a document written to exercise every rule, and on 200 randomly generated documents with their style sheets.
`tools/check-books.py` compares them on the first documents of real books.
The fuzz target for the table and the cascade also finds a document's blocks, with text and pictures in the documents that it reads.
It walks through a document a second time where a reversed list needs that, and works out for itself which drawings are left out ([Fuzzing](fuzzing.md)).
