# A chapter in pages, on a device

`layout/chapter_pager.h` is where the reader of a chapter's segment ([A chapter's bytes](segment.md)), the paragraph setter ([Setting a paragraph's text in lines](paragraph-setter.md)) and the page chooser ([Choosing the lines of a page](page-chooser.md)) meet.
`ChapterPager` reads a block, has it set in lines, and gives the lines to a chooser, a block after another, until a page is known.
`bn-pages` ([A chapter in pages](pages.md)) is a tool over it, the pages check ([Timing pages on a device](pages-check.md)) times it on a device, and the book viewer ([A book on the panel](book-viewer.md)) shows a book's pages with it; nothing else in the firmware uses it yet.

A line is known by its block and the character of the block it begins with, and a page by its first line.
A place in a chapter is a block and so many characters into it, counted as the segment counts them: a byte of text is one, and so is a picture among the words.

## What it does

- **Three pages, and a block's lines.**
  `BeginDown()` is the page that begins with the line holding a place; `BeginUp()` the page that ends with the last line that begins before a place, which for the place a line begins at is the line above it; `BeginAbout()` the page a chapter entered at a place is shown, which begins with the line holding the place or a little above it where that line is kept with those before; and `BeginLines()` tells a sink each line of one block.
  Then `Step()` until it says there is no more.
  Another piece of work asked for while one is under way is refused (`misused`), and the one under way goes on as it was; `GiveUp()` gives it up, as if it had failed between two steps (`given up`), and another may then be begun.
- **A page is given as its lines**, in records the caller provides, 32 bytes each: the block, the characters of it that are on the line, how wide they are, where the line stands on the page, its height, the space that belongs above it, how many places between words it has, what is true of it (kept with the line before, starts a page, shows a hyphen, ends its paragraph, too wide, its block's first, in the same row of a table as the line before), how many lines beside a dropped capital there are from it down, and, in a row of a table set side by side, where its cell is.
  It is not given as text: whoever draws the page reads the text again.
- **What a block's record comes to is not its business.**
  Whoever makes one gives it a `BlockSetting` to ask: how wide a block's lines may be, how high they are, the space above the block and after it, what a hyphen costs, where its lines begin, and, for a row of a table, the gap between columns, the narrowest a column may be and how wide a character of its text is; for each run of text, the measure's number for its style and what breaks its words; how high the lines of a block that is a picture are; and what a capital the block drops comes to.
  The pager knows the marks a block's record carries for pages (a page ends before it, it is kept with the next, its lines are kept together) and nothing of lengths or faces.
  It asks of a block's record before any of the block's runs, and of no other block's until the block has been set, but that the record of the block before may be asked of first for the space after it, and the record of a row's first block for the row's width.
  `layout::FaceSetting` has the answers for a page set in a fonts image's faces ([A book's blocks in an image's faces](face-setting.md)).
  The limits a book's spacing is held to on a small page, `SpacingLimits`, are declared beside `BlockSetting` with the arithmetic that holds it (`HeldSides()`, `HeldSpace()`, `HeldLineHeight()`), so that every setting holds it the same way ([A book's blocks in an image's faces](face-setting.md), "A book's spacing on a small page").
- **What it makes of them**: above a block's first line is the block's space before and the space after of the block before it.
  That line starts a page if the block asks for a page to end before it, and so does the chapter's first; it is kept with the line before if the block before asks to be kept with the next.
  Every other line of a block that asks to be kept together is kept with the line before it.
  A block that comes to no line (a rule, a block of nothing but spaces) is one line with nothing on it.
  A line is a pixel high at the least.
- **No paragraph is left with one line at the foot of a page, nor one at the top of the next.**
  Whatever a block asks, its second line is kept with its first and its last with the one before it: two lines at each end, as CSS has `orphans` and `widows` unless a book says otherwise.
  A block of three lines or fewer is on one page, if the page has room for it.
  A page then sometimes ends a line or two short of full: over the books of `corpus/`, set in the `noto` image at 30 pixels on an X4's page, they come to 0.7% more pages.
  The setter marks the last line of a block, as it marks a line the text asked to end, so a line so marked is kept back until the line after it comes or the block ends, and only then is it known whether it is the last.
- **A paragraph carried on in blocks after it is set as one paragraph**, as far as that can be done a block at a time.
  A paragraph longer than a block may be is in blocks that each carry on the one before ([Importing a chapter](chapter-import.md)), so that a page deep in it has a block's start not far above it.
  - A block whose end says the next carries it on ends no paragraph: the setter is told the paragraph goes on (`ParagraphSetter::Finish()`), so its last line is chosen and charged as any other line is, and not left short, as a paragraph's last line may be; it is not marked last, so it is spread as the others are where lines are spread; and it is not kept with the line before.
  - The first line of a block that carries on another has no space above it, whatever either block says, and is kept with the line before only where the block keeps its lines together, whatever the block before asks of what follows it; its second line is not kept with its first.
  - The paragraph's last line is kept with the one before it even where that is in the block before, so no paragraph ends with one line at the top of a page.
  - What a reader can still see where a paragraph was cut: the lines on either side were chosen apart, so the cheapest breaking of the whole paragraph might have ended a line or two about it at another word, as it might where a long paragraph outgrows the breaker's nodes ([Breaking paragraphs into lines](line-breaker.md)); a word is never cut there in text with spaces, and the line ends where it would anyway.
- **A picture among the words is one byte to the setter**, in the style of the text about it: the setter puts nothing but text in a line, and this stands for the picture until it does.
  In a block that is a picture, where the picture comes before any text, the lines are as high as the setting says the picture is.
- **A capital that is dropped stands beside the block's first lines.**
  Where a block's record says how many of its first characters are one (`kBreakDropped`), the pager takes those characters from the start of the block's text and asks the setting what they come to (`MeasureDropped()`): how many of the block's lines stand beside the capital, and how much narrower they are for it.
  - The capital is then not the setter's.
    The rest of the block's text is set with its first lines that much narrower than the block's lines after them: the first line has no indent, since the capital stands where it would begin.
    The block's first line is said to begin with the capital's characters, so that every character of the block is still on a line and a place among the capital's is in the first.
    That line's width is of the rest.
  - Each line beside the capital says how many such lines there are from it down (`ChapterLine::beside`), and each but the first is kept with the line above it: a page takes all of them or none, going down and going up, and a chapter entered at one is shown from the first.
  - A block with fewer lines than its capital stands beside has its last line made higher by a line for each it lacks, its text at the top, so that the block after begins below the capital.
    Nothing of a capital reaches into another block, and a block's lines are the same wherever pages fall.
  - The capital is the block's first characters, as many as the record says, three at the most: a character is a byte and the bytes after it that go on with it, as many as it says it has.
    A style item before the first of them is the style the setting is told they stand under.
    A style item after the first, a picture, or the block's end, ends the capital early.
  - It is not dropped where the setting says it stands beside no line, or that it is as wide as the block's lines after its first: then it is set in the line with the rest, as the block's text has it.
    No more than eight lines stand beside one, which is as many first lines as the breaker takes widths for.
- **A row of a table is set side by side.**
  A block in a cell says which table, row and column it is in, how many columns it spans, how deep in tables it is, how many blocks back its row of the outermost table begins, and that table, and, after the table's first row, how many columns that row reaches ([A document's blocks](document-blocks.md), [A chapter's bytes](segment.md)).
  - A row is the blocks one after another that say their row begins at the same block, those in tables inside its cells among them.
    The pager goes to a row's first block by the index from any block of it, sets the row from there, and knows it has ended when a block's head says it is in no cell or in another row: nothing is read twice to find a row.
  - A table has as many columns as the furthest any cell of its first row reaches, spans counted.
    A block after the first row says how many, and so a page entered anywhere in a table needs nothing of the table's start; the first row's own heads are read for it before that row is set, its blocks being the row's, and what they come to is remembered for four tables.
    The columns share the page's text (`BlockMeasures::pageWidth`), less the setting's gap between each two, by what their cells come to, whatever cell a row begins with, and a cell further over than the last column is in the last.
  - **What the cells come to** is what the table's columns page says ([A chapter's bytes](segment.md)): each column's longest word and longest block, in characters, which the setting makes widths of (`BlockMeasures::characterWidth`).
    A column is at least its longest word and the narrowest the setting allows, and at most its longest block; a column the page says nothing of has nothing, and what it says of columns past the row's last is the last's.
    A word is taken as half as wide again as so many average characters, for the capitals and wide letters it may have, so that a name set in its column is not broken; a block's letters even out, and are taken as they are.
    Where every column fits at its most, what is over goes to each in proportion to its most; otherwise each has its least, and what is over goes in proportion to how much more its most is.
    Where the least do not fit, the chapter has no page for the table, the table has more columns than a page has room for (16), or the setting gives a character no width, the columns are even.
    The page is read when a row of the table is first set, in one step, the reader having kept the tables' entries when it opened the chapter, and nothing is read for a table that has none; what it says is remembered for four tables, as is that a table has none.
    Each block is set in its cell's columns, its own margins taken inside them (a cell's padding is among a block's margins, as a book's sheets give it) unless they leave no room, and its first line narrower by its indent as before.
    A margin outside the table, as of a quotation around it, is taken inside each cell too.
    The blocks of a cell stand one below another in it, with the space between two of them above the second and none above the cell's first.
    A capital is not dropped in such a row.
  - To a page, the row is one line, as high as its highest cell, with the space above the row's first block and what is kept of its first line.
    A page breaks between rows, never inside one.
    A page's records hold every line of every cell of its rows, in the blocks' order: each says where its block's lines begin in its cell and how wide they may be (`ChapterLine::left`, `room`, in the measure's unit), its `top` is where it stands on the page, and each but the row's first is marked `kLineSameRow`.
  - A row is set in order, a block below another as any blocks are, where its columns would be narrower than the setting allows, where a table is inside one of its cells, where it is higher than the page, or where it has more lines than a page has records.
    Which way is decided by the row alone, with what its blocks say of the table's first row, so every way to a page agrees, and a row in order is remembered as one; the pager remembers four rows.
    A row found to be set in order once it has been set side by side is begun again from the block that came to it, gone to as it was the first time, though setting the row may have put it out of what the pager keeps.
    A block in a cell that does not say where its row begins, as in a bundle made before cells said so, is set as any block is.
  - A page going down from a place in a row begins with the row; one going up to a place part of the way through a row ends with the row, and says it ends after it; and a chapter entered in a row is shown from the row.

## How a chapter is read

- A block is found by the chapter's index and read from its head, and the block after it is read on from there.
  A block past the last the index has is come to by reading on from that one.
- **Where a block is, is kept for 64 blocks**, so that a block is gone to again without the index: for each block whose head is read, and, at each look in the index, for the block after the one looked for and the sixty-two before it that the same page of the index has.
  A page filled up goes to a block and then to the one before it, over and over, and would look in the index for each, the index's page and the block's taking turns in the file's one buffer: with the places kept it looks once for sixty blocks, which is more than a page of a play set side by side has.
  A page going down that begins part of the way down the block the last page ended in goes back to that block's start by its place.
- To set a block, two things are wanted of the block before it: whether that one is kept with the next, and the space after it.
  They are remembered for the last four blocks whose heads were read; otherwise the head of the block before is read for them.
- **Nothing else is kept of a block that has been set.**
  A page that begins part of the way down a block has the block set from its start, and the lines above the page's first passed over; and no more of a block is set than a page needs.
  A block being 8,192 characters at the most, that bounds what a page sets, however long a paragraph is (below).
  A page filled up is set twice: up from its end, to find where it begins, and then down from there for its lines.
  Where filling it up comes to a line that starts a page, it is that line's page filled down, as a reader going back to a chapter's start is shown the chapter's first page.
- It counts what it does (`BlocksSet()`, `CharactersSet()`, `HeadsRead()`, `BlocksFound()`, `BlocksKnown()`, `BlocksPassed()`, `CapitalsDropped()`, `RowsFound()`, `RowsSideBySide()`, `RowsInOrder()`), so that what keeping more would save can be measured: the characters the setter was given, beside those the pages hold, are what setting blocks from their start costs.
- The reader may be used for anything else between one piece of work and the next.
  If the reader is given another chapter, or the setting comes to say other things, `Forget()` has it forget what it remembered.

## Its limits

- **Memory**: all of it the caller's.
  The setter with its nodes and records; entries for the chooser that fills a page up (`PageFromBottom::kMinEntries` at the least); and the records for a page's lines, eight at the least.
  The pager itself is about 2.1 KB on the device, four tables' columns among it.
  With the setter and what it usually has (256 nodes and 768 records, about 12 KB), 128 entries (about 1.5 KB) and records for 64 lines (about 2 KB), that is about 18 KB, besides the reader and its page.
- **Flash**: about 17 KB, as compiled for the device.
- **What a page sets that it does not show** is bounded, however long a paragraph is.
  A block is set from its start and only as far as a page needs, and has 8,192 characters at the most (`epub::kSegmentMostBlockCharacters`), which the reader holds any segment to.
  Filling a page down, what it sets and does not show is what is above its first line in that line's block, and what is set below its last, in that line's block or, where the last line ends its own, in the block after: two blocks' worth, 16,384 characters at the most (`ChapterPager::kMostUnshownDown`).
  Filling one up, or about a place, the page is found first and then filled down, which sets its own lines twice and twice that besides (`kMostUnshown`).
  Lines kept together that go over to the next page together are set besides, as is a row of a table that is set in order once it has been set side by side.
  On an X4, which was measured to set text at about 15 microseconds a character, a block's worth is about an eighth of a second.
- **A page has no more lines than there are records.**
  One filled down ends where they run out, as it would where the page was full, lines that are kept together left for the next page together; one filled up begins with the first line there is a record for; and both say so (`ChapterPage::cutShort`), as a page filled up says when the chooser ran out of entries.
  Every line is still on a page.
- **One step's work**: a step makes one call of the reader that reads, or one call of the setter that sets, and takes in the lines that call gives out, which are no more than the breaker has nodes; for each of them, and for a line kept back from the step before, it makes one call of a chooser.
  What those calls do is theirs to bound.
  Where a row of a table ends, the step goes over the row's records once, to place them on the page, and makes one call of a chooser for the row; going up, the blocks of a row given to a chooser with no line are given one a step; and the step that ends a page filled down goes over its records once.
  A page filled up counts a row as one line, and a row has a record for each line of each cell: where the records run out, the lines at the top of the page give way, a line as pages are chosen at a time, in a step that goes over the records once for each, and a row that had no room is set again.
  `LastStep()` says what a step did.
- **What a row of a table lacks.**
  Its columns are as wide as so many of an average character of the face, not as their words are set, and are as many as the table's first row has.
  A cell that spans rows is in its first row only, and the cells below it leave its column empty.
  Rows are not kept with the rows after them, nor a row of header cells with the first row below it.
- **What a dropped capital lacks.**
  A picture that a book drops (a decorated initial) is in its line, as any picture among the words is: the setter puts nothing but text in a line.
  The word a capital is cut from goes to the hyphenator without it, so such a word, if a line ends inside it, is broken as the rest of it would be alone.
  The pager says which lines stand beside a capital and no more: how large the capital is drawn and where is for whoever draws the page, and the setting.
  Whoever reads a block again to draw it finds the capital the pager found with `CapitalGatherer`, which the pager gathers a capital with.
- **Every failure is a status.**
  The chapter's bytes are not trusted: a block that cannot be read ends the work with `kReadFailed`, and `ReaderStatus()` says how the reader failed.
  A block's checksum is at its end, so it is only looked at for a block that is read to its end: what is read of the block before for its head alone, and of a block a page ends part of the way down, is taken as it is found.
  Lines told to a sink before the work failed are of a block that did not check.

## Checked

Its tests write chapters into a bundle with the segment's writer and set what the pager gives beside a second working-out that has none of it: the lines of each block from the setter given the block's text whole, and told where the paragraph goes on in the next, and pages chosen by adding the lines' heights up over the whole chapter.
Four made-up chapters, on pages from 33 pixels high to 760, and two more with some of their paragraphs cut into blocks that carry them on, have every page down from the first line, the page above every one of those and above sixty other places (where a line begins, inside one, past its block's end), and the page about 120 places compared so.
Others hold it to what is said above: a paragraph's first two lines and its last two kept on one page, going down, going up and entered at either; a paragraph carried on in three blocks, the seam between each two set and kept as inside a paragraph, and one of 120,000 characters entered at every fifth line, down, up and about, each page held to what it may set that it does not show; a page of more lines than there are records, going down and going up; a capital dropped beside three lines, beside more than its block has, and beside more than there may be, one left in its line, which characters are taken for one whatever items they come in, and a block with one that cannot be read to its end or that the setter will not set; a chapter of 65,576 blocks, past the index; storage that fails at each read a piece of work makes; a bit changed anywhere in a chapter's blocks; and every step, in all of them, to one call of the reader or the setter and to two reads of storage.

For rows of tables, the tests mark each block in a cell with where its row and its table begin, as the importer does, and the second working-out finds the rows by those marks over the whole chapter and each table's columns by its first row, sets each block of a row side by side as wide as its cell, makes each such row one line as high as its highest cell, and sets a row in order where the rule says.
Three made-up chapters with tables in them (rows of up to four columns, cells spanning two, cells of two blocks, blocks in a table inside a cell, and rows higher than the page) have every block's lines, every page down, the page above each and above eighty places in rows and out of them, and the page about 120 places and the page down from each compared so.
Others hold it to a row's cells placed side by side, from the right in a row that reads from the right, a cell further over than the first row's columns, a page that breaks only between rows, a row set in order for each of the four reasons, a cell that does not say where its row begins, twenty rows walked down and up with only the table's first row read through, a page entered in each of them with nothing read through, and a row of sixty blocks begun again in order with no look in the index.
Three tables have their columns shared as worked out by hand: one column at its least and the other taking what is over, both fitting at their most, and a word wider than the page, which leaves them even; and a setting that gives a character no width shares them evenly.

Its fuzz target (`fuzz_chapter_pager`, [Fuzzing](fuzzing.md)) writes a chapter from the input and makes the same comparison, with the pager given as little memory as the input says; or takes the input's bytes as a segment, where every piece of work has to end in a status and every page given has to be lines that follow one another down it, the lines of a row set side by side being one.
