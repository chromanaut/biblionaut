# A document's blocks

A [bundle](bundle.md) stores a chapter as blocks of text, each with a record of its kind and its layout.
An EPUB document has no such blocks: it has elements, with text anywhere among them.
`DocumentBlocks` (`epub/document_blocks.h`) finds the blocks.

The [chapter importer](chapter-import.md) reports each opening and closing element, each text, and each picture of a document to `DocumentBlocks`.
`DocumentBlocks` passes the elements to a `StyleStack`, which [computes their styles](element-styles.md).
`DocumentBlocks` returns where each block begins and ends, the block's record (`BlockRecord`), and the style of the text at any point.
It does not store the text.
The importer reads the text, the links, and the pictures itself, and writes the blocks into the chapter's [segment](segment.md).

## The start and the end of a block

Content begins a block, and an element alone does not:

- If no block is open, a block begins at the first text other than white space, at a picture, or at a `br`.
- The block ends when a block element opens or closes.

So text directly inside a `div`, an `li`, or a `td` is a block, and an element that contains only blocks makes no additional block.
If an element contains text before and after a paragraph, the text before is one block and the text after is another.
An empty element makes no block, except an [empty list item](#list-items).

Three elements have special rules, which apply for every value of `display` except `none`:

- **`br`** ends a line of the open block.
  If no block is open, a `br` begins a block, because books use a `br` there to add an empty line.
- **`wbr`** marks a place where a line of the open block may end (`BlockChange::mayEnd`).
  A `wbr` does not begin a block, and has no effect in a drawing or if it is hidden.
- **`hr`** is a block by itself, a rule.
  Its record states whether the rule shows a line.
  The rule shows a line if the `StyleStack` reports a border along the top or the bottom of the `hr`.
  If a book removes the border, the rule is only space.

### Hidden text

`DocumentBlocks` ignores an element of `display: none` and everything inside it.

A book can also hide text and pictures in [other ways](element-styles.md), such as `visibility: hidden`.
No block contains hidden text, hidden white space, or a hidden picture.
Otherwise, `DocumentBlocks` treats the hidden element as an empty element.
The element ends blocks, and keeps its margins, padding, height, and page breaks.
It also keeps its number in a list and its place in a table, but a hidden list item has no marker.
A visible element inside a hidden element makes blocks as usual.
A hidden `br` ends a line of an open block, as in a browser, but begins no block.
An `hr` of `visibility: hidden` or `opacity: 0` is a rule without a line.

### Drawings

An `svg` element in the document is a drawing.
The firmware does not draw the `svg`, and shows only the pictures inside it.
A book usually puts an `svg` around a single `image` to make a cover fill the screen.

`DocumentBlocks` leaves out a drawing's text, line ends, and rules, so a `<text>` label or a `<desc>` never becomes part of a paragraph.
It also leaves out the HTML in a `foreignObject`, except pictures.
Block elements inside a drawing still end the open block.

`DrawingsLeftOut()` counts each drawing that contains a `br`, an `hr`, or text other than white space, and each drawing that shows no picture.
It ignores hidden content, and counts a hidden drawing only if something visible in it is left out.
The importer adds this count to what it left out of the chapter.

## The kind of a block

A rule has its own kind, whatever elements contain it.
The elements in this table set the kind of the other blocks inside them.
If more than one applies to a block, the nearest enclosing one decides:

| Element | Kind |
|---|---|
| `h1` to `h6` | heading, with its level, for every block inside |
| a list item | list item, for the first block inside |
| `td`, `th` | table cell, for the first block inside |

Any other block is a paragraph, including the later blocks of an item or a cell.

## List items

The first block that begins inside a list item has the item's marker and number, even if the block is, for example, a heading.
A rule never has a marker, so the next block in the item has it.

An item's number is its own `value`, or else one more than the number of the previous item in its list.
The first item's number is the list's `start`, or else 1.

**An empty item**, in which no block began, becomes a block of one empty line, so that its marker shows as in a browser.
An item makes no such block if its marker is none, if its text is hidden, or if it is inside a drawing.
An item that contains only a rule is also empty.
An `hr` with `display: list-item` is a rule, not an empty item.

**Outer items.**
In `<li><ul><li>text`, the block is the first block of both items.
The book viewer draws both markers beside the block's first line, each outside its own item, as a browser does ([The face setting](face-setting.md#a-lists-marker)).
The record therefore also holds the markers and numbers of the outer items, beginning with the nearest.
For each outer item, the record holds the distance between the start sides of the item and the block: the sum of the margins and paddings between them.
The start side is the left side, or the right side in right-to-left text.
The record leaves out markers that are none.
It holds at most `kMostOuterMarkers`, and `MarkersLeftOut()` counts those beyond that limit.

**Reversed lists.**
The items of an `<ol reversed>` count down from the list's `start`, or else from the number of its items, as HTML specifies.
`DocumentBlocks` knows that number only at the end of the list.
If a document has a reversed list without a `start`, `NeedsAgain()` therefore returns true after the first walk through the document.
The caller then calls `BeginAgain()` and reports the whole document again.
In this second walk, the numbers are correct.

`DocumentBlocks` counts the items of the first `kMostCountedLists` such lists in a document.
It numbers the items of the others up from 1, and `ListsLeftOut()` counts those lists.

## Lines and sides

A block's alignment, text size, line spacing, first-line indent, direction, and white-space handling come from the nearest enclosing block element.
An inline element does not change them.
If the block element's text size is zero, which hides its own text, the block has the size of the text or the picture that begins it.
The reason is that the segment stores the size of text relative to its block's size.

The margin on each side of a block is the sum of the margins and paddings of all the block elements that contain the block.
The sum has separate amounts for ems, pixels, and percentages.
`auto` counts as zero.

**Centered blocks.**
A book centers a block element with a width and `auto` for both side margins.
If a block is directly inside such an element, its record states that the block is centered, and holds the element's width.

Blocks inside further block elements, as in `<div class="letter"><p>`, must stay in the centered column.
If the width is a percentage, `DocumentBlocks` adds half of the free width to each of their sides.
The free width is the page's width minus the element's width and the margins and paddings at its sides.
For example, it adds 20% for a width of 60% without other margins or padding.
It adds nothing in two cases:

- The width has another unit.
  The free width then depends on the page.
- The block is in a table.
  In a table, the [pager](chapter-pager.md) applies a block's margins inside its cell.

**Floated blocks.**
A block's record states whether the block is inside a floated block element.

## The space above a block

A block's record holds the space above the block, and never the space below it.

If margins meet, CSS uses the largest margin, not their sum.
Above a block, the bottom margins of the elements that closed since the previous block meet the top margins of the elements that opened.
If some of them are negative, the space is the largest positive margin, or zero, plus the most negative one.
To compare margins in different units, `DocumentBlocks` assumes 16 pixels to the em and a page 30 em wide.
The record keeps the largest margin in its own unit.

Padding separates the margins on its two sides, and `DocumentBlocks` adds it to the space.
`DocumentBlocks` treats the height that a book sets for an empty element in the same way.
It ignores a height in percent, as CSS does if the book sets no height for the container.

## Page breaks

A page break after a block becomes a page break before the next block.

A record has three flags that keep text on one page:

- **Kept together**: the block is inside an element with `break-inside: avoid`.
- **Kept with the next block**: the block is directly inside an element with `break-after: avoid`, which is the default of a heading.
- **Kept with the previous block**: CSS allows no page break between the two blocks, and the previous block's record does not already state that it is kept with the next block.

CSS allows no page break between two blocks in three cases:

- An element with `break-after: avoid` contains the first block, and closes before the second block.
  For example, `<h2><span>Chapter I</span><span>Loomings</span></h2>` with `span { display: block }` has two blocks.
  They are not directly inside the `h2`, so the block after the heading has the flag instead.
- The second block is the first block inside an element with `break-before: avoid`.
- One element with `break-inside: avoid` contains both.

An empty element between the two blocks does not change this.
In the `h2` above, neither block is kept with the other, so a page may end between them.
The pager always begins a page at a page break, even if these flags are set.

## Table cells

Every block that begins inside a `td` or a `th` records the position of the cell:

- the table's number in the document, from 0, in the order in which the tables open;
- the row, from 0, in the order in which the table's `tr` elements open, across all row groups;
- the column, from 0: the first free column in the row, because a `rowspan` in an earlier row can occupy columns;
- the `rowspan` and the `colspan`, each at most 255 (a value that is not a whole number, is less than 1, or has more than nine digits counts as 1);
- a flag that is set for a `th`;
- the nesting depth of its table, 1 for a table that is in no other.

The record also names the outermost table that has an open cell, and that cell's row, so that the importer can find where the row begins.

Row groups and misplaced elements have these effects:

- When a row group (`thead`, `tbody`, or `tfoot`) opens, it ends the rowspans of earlier rows.
  When it closes, it ends the rowspans of its own rows.
- A cell before the first `tr` begins the first row, and a later cell outside a `tr` belongs to the last row that began.
- A cell inside a cell of the same table is part of the outer cell.
- A block that is in an inner table but in none of its cells, such as a caption, records the cell that contains the inner table.

`DocumentBlocks` recognizes tables by the names of their elements.
It does not recognize an element that a style sheet makes `display: table`, and does not treat an inline `td` as a cell.

It tracks `kMostOpenTables` nested tables, and rowspans in the first `kMostTableColumns` columns of each.
It ignores a table that is nested deeper, and the blocks in that table record the cell that contains the table.
It also ignores a rowspan in a later column.
`TablesLeftOut()` counts these tables and rowspans, but not a table inside an ignored table.

## Drop caps

A drop cap is a large first letter that extends down beside several lines of its paragraph.
A book writes a drop cap inside its paragraph in one of two ways, and the record covers both:

- **A first-letter style** (`p::first-letter`).
  The record holds the style, and whether it floats the letter.
  The style comes from the nearest enclosing element that has one, if the block is the first in that element.
  `DocumentBlocks` stores the style of only the innermost such element, so an empty element with a first-letter style discards the style of the element around it.
- **A floated inline element**, such as `<span class="dropcap">`.
  The record states that the block begins inside one, and the call that closes the element reports where the floated text ends (`BlockChange::floatEnds`).

The importer decides whether the text is a drop cap and not, for example, a bullet.
It also finds a third form, a picture in a floated block before the paragraph ([Importing a chapter](chapter-import.md)).

## Notes

A block that begins inside a note records that it is a note's text.
It stays where the book puts it, like any other block.

An element is a note in two cases, which follow the EPUB and DPUB-ARIA vocabularies:

- Its `type` with a prefix (`epub:type`) contains the word `footnote`, `endnote`, or `rearnote`.
  A `type` without a prefix has another meaning, such as the numbering style of an `ol`.
- Its `role` contains the word `doc-footnote` or `doc-endnote`.

The comparison is case-sensitive.
These words do not make a note:

- `note`, because books use it for callout boxes, for sections about their sources, and for whole chapters of notes;
- `footnotes`, `endnotes`, and `doc-endnotes`, which name a list of notes, so the heading of the list is not a note's text.

If an inline note opens after its paragraph has begun, the paragraph is not a note's text.

## Values that the book set

Most values in a record have a flag that states whether the book set them, so that the reader's own settings can override the book's.
For a value that `DocumentBlocks` combines from several, it sets the flag by these rules:

- The space above is the book's if a margin, padding, or height that is part of it is the book's.
  If only zero margins met, it is the book's if any of them is.
- A side is the book's if any part of the sum is.
- "Kept with the previous block" is the book's, unless only a heading's default causes it.

## Memory and limits

The caller provides the memory for the language tags and the open elements, about 3 KB for 32 elements.
The object itself has about 1 KB on the device, more than half of it for tables.

`DocumentBlocks` keeps as many open elements as fit in the memory, and at most `kMaxLevels`.
An element that is nested deeper inherits the values of the deepest element kept, and has only part of its usual effect:

- If it is a block element, it ends the open block when it opens.
  It also does so when it closes, if it is at most 64 levels deeper than the deepest element kept.
- `DocumentBlocks` applies its top margin, its top padding, its page break before, its `break-before: avoid`, and its first-letter style.
- It ignores the element's side margins and paddings, and the kind, marker, or note that the element would give a block.
  It also ignores the element's bottom margin, bottom padding, height, page break after, and `break-after: avoid`.

The work of a call depends on the element's attributes or the length of the text, and, if a block begins, on the number of open elements and tables.
`MostWorkFor()` returns the limit.

## Printing a document's blocks

`bn-css cascade --blocks` prints the blocks of an XHTML file with a style sheet, and `bn-css document --blocks` those of a document in an EPUB:

```
./build/host/tools/css/bn-css cascade --blocks chapter.xhtml book.css
```

This is the output for the style sheet in [Style sheets](css.md) and the document in [The rules table and the cascade](css-cascade.md):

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

| Line | Meaning |
|---|---|
| `B` | A block begins, with its kind. |
| `R` | A value of the block's record that differs from the default. `book` marks a value that the book set. |
| `S` | The style of the text from here on. |
| `L` | A line ends. |
| `P` | A picture. |
| `F` | The floated text that began the block ends. |
| `E` | The block ends. |

The heading has 3 em of space above it: its `margin-top: 2em` at one and a half times the reader's text size.
The next paragraph has 1.5 em, the heading's bottom margin, because its own top margin is zero.

These lines do not appear in the example:

- `R keep-with-previous`, and `R note` for a note's text;
- `R marker: circle 1`, followed by `R outer-marker: decimal 4 2em+8px` for each outer item, with the distance between its start side and the block's;
- `R cell: table 0 row 1 column 2 spans 1x2 header depth 1`, with the `rowspan` before the `colspan`, and `header` only for a `th`;
- an `S` line with `transform uppercase`, `lowercase`, or `capitalize`, for text whose [case](text-caser.md) the importer changes;
- an `S` line with `letter-spacing 120`, in thousandths of the reader's text size.

With `--sum`, the tool prints one line with a checksum of those lines and the counts:

```
blocks 347e3303 elements=8 lines=35 ... blocks=4 paragraphs=3 headings=1 list_items=0 ... blocks_most_work=5 work_over=0 ...
```

`tools/check-books.py --css-report` totals the blocks of the first documents of each book in a folder.
This is part of its output for `corpus/`:

```
The blocks of the 141 documents that the script compared: 6895 blocks:
  5368 paragraphs, 243 headings, 332 list items, 905 table cells, 47 rules
       332  in   12 books  a list item's marker, on the item's first block
       ...
  the most work for one call: 18 at the median, 64 for nine in ten, 64 at the most
```

## Tests

- `tests/unit/epub/document_blocks_test.cpp` has a test for each rule above.
- `tests/e2e/blocks_tool.py` compares the blocks that `bn-css` prints with those of a second implementation in Python (`tests/e2e/reference/blocks.py`), for a document that exercises every rule and for random documents.
  The second implementation uses a different method: it flattens the document into one list of positions.
- `tools/check-books.py` makes the same comparison for the first documents of real books.
- The fuzz target `css_rules` also finds a document's blocks ([Fuzzing](fuzzing.md)).
