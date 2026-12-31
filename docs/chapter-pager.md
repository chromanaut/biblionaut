# The chapter pager

`layout/chapter_pager.h` is where three pieces meet: the segment reader, which reads a chapter's segment ([Segments](segment.md)), the paragraph setter ([The paragraph setter](paragraph-setter.md)) and the page chooser ([The page chooser](page-chooser.md)).
`ChapterPager` reads a block, has the setter lay it out in lines, and passes the lines to a chooser, one block after another, until it has found the page.
`bn-pages` ([A chapter in pages](pages.md)) is a tool built on it, the pages check ([Timing pages on a device](pages-check.md)) times it on a device, and the book viewer ([The book viewer](book-viewer.md)) shows a book's pages with it.
Nothing else in the firmware uses it.

Three headers hold what code can use without the pager, and `layout/chapter_pager.h` includes all three.
`layout/chapter_lines.h` holds the records in which the pager returns its work (`ChapterPlace`, `ChapterLine`, and `ChapterPage`), and includes nothing of the project.
Code that needs only those records includes it instead of the pager's header.
`layout/block_setting.h` holds the interface through which the pager queries a setting (`BlockSetting`), the measures in which a setting answers, and the rules that every setting shares.
A setting includes it instead of the pager's header.
`layout/capital_gatherer.h` holds `CapitalGatherer`, the class with which the pager gathers the characters of a block's drop cap.
Code that reads a block again to draw it includes that header to find the same capital, as the page drawer does ([The page drawer](page-drawer.md)).

The pager identifies a line by its block and by the character of the block that the line begins with, and a page by its first line.
A place in a chapter is a block and a count of characters into it, counted as the segment counts them: a byte of text counts as one, and so does an inline picture.
An inline picture is a picture in a block's text, such as an `<img>` inside a `<p>`.

## What it does

- **Three pages, and a block's lines.**
  The pager offers four pieces of work:
  - `BeginDown()` finds the page that begins with the line holding a place.
  - `BeginUp()` finds the page that ends with the last line that begins before a place; for the place where a line begins, that is the line above it.
  - `BeginAbout()` finds the page shown when a chapter is opened at a place: it begins with the line holding the place, or a little above that line where the line is kept with the lines before it.
  - `BeginLines()` passes each line of one block to a sink.

  The caller then calls `Step()` until it reports that there is no more to do.
  If the caller begins another piece of work while one is under way, the pager rejects it (`misused`), and the piece under way continues unchanged.
  `GiveUp()` abandons the piece under way, as if it had failed between two steps (`given up`), and the caller may then begin another.
  It also has the segment reader abandon a block that it is looking up, since the reader would reject the next piece's lookup until then.
- **The pager returns a page as its lines**, in records that the caller provides, 32 bytes each.
  Each record holds:
  - the block;
  - the characters of the block that are on the line, and how wide they are;
  - the line's indentation, if the block keeps its white space as written (`ChapterLine::indent`, [The paragraph setter](paragraph-setter.md));
  - where the line stands on the page, and its height;
  - the space that belongs above it;
  - how many spaces between words it has;
  - its flags: kept with the line before, starts a page, shows a hyphen, ends its paragraph, too wide, its block's first line, and in the same row of a table as the line before;
  - how many lines beside a drop cap there are from this line down;
  - and, in a row of a table laid out side by side, where its cell is.

  The pager does not return the page as text: the code that draws the page, such as the book viewer's page drawer, reads the text again.
- **The pager does not know what a block's record means on the page.**
  The caller that creates a pager passes it a `BlockSetting`, which the pager queries.
  The `BlockSetting` reports:
  - how wide a block's lines may be, how high they are, the space above the block and after it, what a hyphen costs, and where its lines begin;
  - for a row of a table, the gap between columns, the narrowest a column may be, and how wide a character of the reader's text is;
  - for each run of text, the measure's number for its style and the hyphenator that breaks its words;
  - how high the lines of a block that is a picture are;
  - and how large the block's drop cap is, whether it is letters or a picture.

  The pager knows the marks that a block's record carries for pages (a page ends before the block, the block is kept with the next or with the one before, the block's lines are kept together), and nothing about lengths or faces.
  It queries the setting about a block's record before any of the block's runs, and about no other block's record until it has laid out the block.
  There are two exceptions: it may first query the previous block's record, for the space after that block, and about the record of a row's first block, for the row's width.
  `layout::FaceSetting` provides the answers for a page laid out in a fonts image's faces ([The face setting](face-setting.md)).
  The limits that hold a book's spacing on a small page, `SpacingLimits`, are declared in `layout/spacing_limits.h`, and the arithmetic that applies them (`HeldSides()`, `HeldSpace()`, `HeldLineHeight()`) beside `BlockSetting` in `layout/block_setting.h`, so that every setting applies them the same way ([The face setting](face-setting.md), "A book's spacing on a small page").
- **What the pager makes of the answers.**
  The space above a block's first line is the block's space before, plus the space after of the block before it.
  That line starts a page if the block requests a page break before it, and so does the chapter's first line.
  That line is kept with the line before if the block before requests to be kept with the next, or if this block requests to be kept with the one before.
  Every other line of a block that requests its lines be kept together is kept with the line before it.
  A block that produces no line (a rule, or a block of nothing but spaces) becomes one empty line.
  A line is at least one pixel high.
- **Pages fill, even where that leaves one line of a paragraph at the foot of a page or at the top of the next.**
  A page with as many lines as the pages beside it reads better on a small screen than one that ends a line or two short.
  CSS's default for `orphans` and `widows` is two lines at each end; the pager keeps one, whatever a book sets.
  It keeps more together in three places:
  - In a heading, it keeps the second line with the first, and the last line with the one before it.
    A block that the book keeps with the next is a heading here too, since many books mark their titles only that way.
  - In a block that is kept with the one before it, it keeps the second line with the first.
    So a heading has at least two lines under it, if the block there has them.
  - In a block with a large picture on a line of its own (below), it keeps the last line with the one before it, and a picture that is the second line with the first.
- **The pager holds back a line that may be the block's last.**
  The setter marks the last line of a block, as it marks a line that a line end in the text ends.
  So the pager holds back a line with that mark until the next line arrives or the block ends, and only then does it know whether the line is the block's last.
- **The pager lays out a paragraph that continues in later blocks as one paragraph**, as far as it can while working one block at a time.
  The importer stores a paragraph longer than a block may be in blocks that each continue the one before ([Importing a chapter](chapter-import.md)), so that a page deep in the paragraph has the start of a block not far above it.
  - A block whose end records that the next block continues it ends no paragraph.
    The pager reports to the setter that the paragraph continues (`ParagraphSetter::Finish()`), so the setter chooses and charges the block's last line as it would any other line, and does not leave it short, as a paragraph's last line may be.
    The setter does not mark the line as last, so where lines are spread, it is spread like the others.
    Even in a heading, the pager does not keep it with the line before.
  - The first line of a block that continues another has no space above it, whatever either block's record specifies.
    It is kept with the line before only where its own block keeps its lines together, whatever either block requests about being kept with the other.
    The block's second line is not kept with its first.
  - Where the last line of a heading, or of a block with a large picture, is kept with the one before it, that holds even where the line before is in the block before.
  - A cut can still show in the lines near it.
    The setter chooses the lines on either side of the cut separately, so a line or two near the cut may end at a different word from where the cheapest breaking of the whole paragraph would end it, as can also happen where a long paragraph outgrows the breaker's nodes ([The line breaker](line-breaker.md)).
    In text with spaces, the importer never cuts a word there, and the line ends where it would anyway.
- **An inline picture is one byte to the setter.**
  The setter puts nothing but text in a line, and this byte stands in for the picture there.
  The pager looks up the size that the chapter records for each inline picture, in a step of its own.
  A picture that does not stand on a line of its own (below) is in a style that stands for it, which the setting returns (`MeasureInline()`) and the measure counts as the picture's width (`PictureStyle()`, [The paragraph setter](paragraph-setter.md)).
  So the line the setter lays out has room for the picture, and the page drawer draws the picture there ([The page drawer](page-drawer.md)).
  The setting returns the same style to the page drawer, which asks for it with the same request.
  A picture whose size the chapter does not record is in the style of the text around it, and the page drawer draws it as the mark a face has for a character it lacks.
  In a block that is a picture, where the picture comes before any text, the lines are as high as the setting returns for the picture, unless the picture is the block's drop cap (below).
- **A large inline picture stands on a line of its own.**
  Where the book shows the picture as high as a drop cap of two lines, or wider than a drop cap may be (`PictureStandsAlone()`, below), the pager gives it a line that holds nothing else and is as high as the setting returns for the picture (`MeasurePicture()`), as in a block that is a picture.
  It has the setter end the line before the picture where anything is on that line (`ParagraphSetter::EndLine()`, `AtLineStart()`), and end the picture's line before the next byte that is neither a space nor a line feed, so the text after it begins a line, and no empty line comes before or after it.
  Neither line end adds a byte, so every place in the chapter is where it would be without them.
  The line before the picture and the picture's line both end at a forced line end, so neither is justified, and the picture's line is marked as one (`kLinePicture`), so that code that draws the page draws the picture there.
  The pager keeps the first line of text after a picture with the picture, even when the paragraph begins with several lines of text.
  It also keeps the paragraph's last line with the one before it, so a caption of one or two lines at the end of the paragraph stays with the picture when they fit on a page.
  A small picture stays in its line of text, and so does a picture whose size the chapter does not record.
  - At most eight pictures of a block stand on lines of their own (`kMostLonePictures`), because the pager remembers where each one is and how high its line is until the setter returns that line.
    The pictures after the eighth stay in their lines of text, where the setting holds them to the line's height.
  - No picture stands on a line of its own in a block whose drop cap is dropped, since the lines beside a capital are as high as the block's other lines.
    Such a picture stays in its line of text too.
- **A drop cap stands beside the block's first lines.**
  Where a block's record states that a number of its first characters form one (`kBreakDropped`), the pager sets aside those characters at the start of the block's text and has the setting measure them (`MeasureDropped()`): how many of the block's lines stand beside the capital, and how much narrower the capital makes them.
  - The pager then does not pass the capital to the setter.
    The pager has the setter lay out the rest of the block's text with its first lines narrower, by that much, than the block's later lines.
    The first line has no indent, since the capital stands where the line would begin.
    The pager records the block's first line as beginning with the capital's characters, so that every character of the block is still on a line, and a place among the capital's characters is on the first line.
    That line's width covers only the rest of its text.
    The setter leaves out any spaces between the capital and the next word, as it does at the start of every paragraph, so code that draws the line skips them too.
    In a block that keeps its white space as written, these spaces indent the first line from the capital (`ChapterLine::indent`).
  - Each line beside the capital records how many such lines there are from it down (`ChapterLine::beside`).
    Each of them except the first is kept with the line above it, so a page holds all of them or none, going down and going up, and a chapter opened at one of them is shown from the first.
  - If a block has fewer lines than its capital stands beside, the pager makes the block's last line higher by one line for each line it lacks, with its text at the top, so that the next block begins below the capital.
    No part of a capital reaches into another block, and a block's lines are the same wherever the pages break.
  - The capital is the block's first characters, as many as the record states, and three at the most.
    A character is a byte and the bytes after it that continue it, as many as the first byte specifies.
    If a style item comes before the first of them, the pager reports to the setting that the capital stands under that style.
    A style item after the first character, a picture after it, or the block's end ends the capital early.
  - A picture that comes before any character of such a block is the capital: a decorated initial.
    The pager looks up the size that the chapter records for the picture, in a step of its own, and has the setting measure it, as it does letters, from that size and the size that the document declares.
    The picture is one character of the block, which the pager does not pass to the setter, and the lines beside it are narrower, are kept together, and are counted as they are beside letters.
    A style item before the picture changes nothing.
    Where the setting does not drop the picture, the pager lays it out as any other picture: on a line of its own or in a line of text, by its size, or, in a block that is a picture, in lines as high as the picture.
  - The settings share one rule for how many lines a picture stands beside (`BookPictureSize()`, `DroppedPictureLines()`).
    They also share the arithmetic that scales a picture and keeps its shape, with the page drawer (`layout/picture_shape.h`, `PictureShape`): the width for a height, the height for a width, each rounded to the nearest pixel and at least 1, and the height that a declared width and height give.
    It goes by the size at which the book shows the picture, in CSS pixels: the size that the document declares, with an em counted as a book's usual 16 pixels and a percentage as nothing, or else the picture's own pixels.
    A picture stands beside as many lines as a letter as large as the picture is high: two from 1.8 times those 16 pixels (29 pixels), three above four times (64 pixels), and none below 1.8 times, which is a small picture in its line.
    A picture wider than ten times those 16 pixels is an illustration that the book sets text beside, and is not dropped, and neither is a picture whose size the chapter does not record.
    The same size decides whether an inline picture stands on a line of its own (`PictureStandsAlone()`): where it is at least 1.8 times those 16 pixels high, as a drop cap of two lines is, or wider than ten times them.
  - The pager does not drop the capital where the setting returns no lines beside it, or where the capital is as wide as the block's lines after the first.
    The setter then lays it out in the line with the rest, as the block's text has it.
    No more than eight lines stand beside a capital, which is as many first lines as the breaker accepts widths for.
- **The pager lays out a row of a table side by side.**
  A block in a cell records which table, row, and column it is in, how many columns it spans, how deeply it is nested in tables, how many blocks back its row of the outermost table begins, and where that table begins, and, after the table's first row, how many columns that row reaches ([A document's blocks](document-blocks.md), [Segments](segment.md)).
  - A row is the consecutive blocks that record that their row begins at the same block, including the blocks of tables inside its cells.
    From any block of a row, the pager goes to the row's first block by the index and lays out the row from there.
    It knows the row has ended when a block's head records that the block is in no cell or in another row, so it reads nothing twice to find a row.
  - A table has as many columns as the furthest that any cell of its first row reaches, counting spans.
    A block after the first row records that number, so a page opened anywhere in a table needs nothing from the table's start.
    The first row's own blocks do not record it.
    For the first row, the pager therefore reads the heads of the row's own blocks before laying it out, and it remembers the result for four tables.
    It stops reading once the row has more blocks than there are records for lines, because it lays out such a row in order however many columns the row has.
    It reads no heads first if the chapter has no columns page for the table ([Segments](segment.md)), because then no cell that spans one column is past the first column.
    It lays out such a first row as one column.
    If it then comes to a cell that spans several columns, it reads the heads after all and lays out the row again.
    It does the same if the row begins with a picture, because the next block stays with a picture that is wider than its cell.
    So a page of a chapter that stands inside one cell costs about as many reads as the same page outside a table.
    The columns share the page's text width (`BlockMeasures::pageWidth`), less the setting's gap between each two columns, according to what their cells need.
    Nothing that a row's own cells say changes the widths, whichever cell the row begins with and whatever its text's size, so the columns stand in the same places in every row of the table that reads in the same direction.
    The pager places a cell further over than the last column in the last column.
  - **What the cells need** comes from the table's columns page ([Segments](segment.md)): each column's longest word and longest block, in characters, which the pager converts to widths by the setting's width of a character (`BlockMeasures::characterWidth`).
    That width is the same for every block, so a table whose text is smaller than the reader's receives more width for its words than they need, and one whose text is larger receives less.
    A column is at least as wide as its longest word and as the narrowest width the setting allows, and at most as wide as its longest block.
    A column for which the columns page holds nothing needs nothing, and what the page holds for columns past the row's last column counts for the last column.
    The pager counts a word as one and a half times as wide as the same number of average characters, to allow for the capitals and wide letters it may have, so that the setter does not break a name in its column.
    A block's letters even out, so the pager uses the block's width as it is.
    If every column fits at its widest, the pager divides the width left over among the columns in proportion to their widest.
    If the narrowest widths fit, the pager sets each column to its narrowest, and divides the width left over in proportion to how much wider each column's widest is.
    The pager makes the columns even if the chapter has no columns page for the table, if the table has more columns than the columns page has room for (16), or if the setting returns no width for a character.
  - **Where the narrowest widths do not fit**, the pager gives each column what its longest word needs with little to spare.
    So a column of long numbers has more of the page than a column of short ones.
    - At most nine characters of a word count (`kMostWordCharacters`).
      A number up to 9,999,999 has no more with its separators, and a longer word is nearly always one of letters, which can be broken with a hyphen.
    - Each of them counts as nine eighths of the setting's width of a character (`kTightCharacterEighths`), because a figure is a little wider than the average letter.
    - A column may be half as wide as the narrowest width that the setting allows, so a column of one or two figures leaves its room to the others.
    - If these widths do not fit either, the gap between columns is half as wide.
    - If they then fit, the pager divides the width left over in proportion to how much wider each column's narrowest width is.
      Otherwise it makes the widest columns narrower, all of them equally wide, until the columns fit, and the others keep the width that their words need.
      A short word or number has no place to be broken, and a long word usually has.

    The setting's narrowest width still decides how many columns fit: the pager lays out the row in order if even columns would be narrower than that.
  - **How the pager reads the columns page.**
    The pager reads the columns page in one step when it first lays out a row of the table, using the table's entry that the segment reader kept when it opened the chapter, and reads nothing for a table that has no entry.
    It remembers what the columns page holds for four tables, and also remembers that a table has none.
  - **A block's own margins are inside its cell.**
    They are the sum of the cell's padding and of every margin around the table, such as that of a quotation, and the block's record does not show how much each contributes.
    - On a side of the cell where the row has another column, the pager counts at most two of the setting's gaps of the margin (`kMostMarginBetweenColumns`), which in both settings is the reader's text size.
      So the row has a margin around the table once, at each of its two ends, and not once for each of its cells.
    - The margins never make the text narrower than the least width of the cell's columns, so they do not cause the setter to break a column's longest word.
      Where the margins need more than the columns have beyond that, they share what there is, in proportion.
      Where the columns' narrowest widths do not fit, a column that is narrower than its own leaves no room for margins, and its text has the whole cell.
      The least width of a column for which the pager has no needs is the narrowest the setting allows.
    - The block's first line is narrower than the rest by its indent, as before.
  - Two functions of `layout/table_columns.h` do this arithmetic: `ShareColumns()` shares the width among a row's columns, and `PlaceCell()` places a block's lines in its cell.
    The blocks of a cell stand one below another in it, with the space between two of them above the second, and no space above the cell's first block.
    The pager drops no capital in such a row.
  - To the page chooser, the row is one line, as high as its highest cell, with the space above the row's first block and the keep and page-start flags of the row's first line.
    A page breaks between rows, never inside one.
    A page's records hold every line of every cell of its rows, in the blocks' order.
    Each record states where its block's lines begin in its cell and how wide they may be (`ChapterLine::left`, `room`, in the measure's unit), its `top` is where it stands on the page, and the pager marks each record except the row's first `kLineSameRow`.
  - The pager lays out a row in order, one block below another as with any other blocks, in six cases: where its columns would be narrower than the setting allows, where a table is inside one of its cells, where the row is higher than the page, where it has more lines than a page has records, where one of its cells holds a picture wider than the cell, or where one of its cells is too narrow for a word.
    Only the row itself, together with what its blocks record about the table's first row, decides which way it is laid out, so every way of reaching a page agrees.
    The pager remembers a row laid out in order as such, and it remembers four rows.
    A row's highest cell and its count of lines only grow as the pager lays out more of the row.
    So the pager finds that a row is higher than the page, or has more lines than a page has records for, at the line that makes it so, and stops laying the row out side by side there, however much of the row is left.
    It finds a cell too narrow for a word at the first line that cuts a word (`TextLine::cut`, [The paragraph setter](paragraph-setter.md)), if the block's lines are wider on the page than in the cell, and stops there too.
    So the reader never sees a number in two pieces in a table's cell when the page is wide enough for it, and the rows around that one stay side by side.
    It finds a picture wider than its cell when it sizes the picture, both in a block that is a picture and where an inline picture stands on a line of its own.
    The setting measures the picture once at page width and compares its width at the final line height, rounded to whole pixels, with the room in its cell (`DeclaredPicture::cellRoom`).
    The pager stops laying out the row side by side if the picture would be wider.
  - In a row laid out in order, a picture that begins a block after the row's first, as a block that is a picture or on a line of its own, is kept with the line before it.
    If a wide picture at the start of the row causes the pager to lay it out in order, the pager also keeps the following block with the picture.
    It remembers this with the row, so opening at the caption gives the same result as turning the page.
    In a row laid out side by side, only the row's first line keeps its flags, so the rule changes nothing there.
    If the pager finds that a row must be laid out in order after it has started laying it out side by side, it starts again from the block that led it to the row, and goes to that block the same way as the first time, even though laying out the row may have pushed that block out of what the pager keeps.
    The pager lays out a block in a cell that does not record where its row begins, such as one whose row or table begins 65,535 or more blocks back, as it lays out any other block.
  - A page going down from a place in a row begins with the row.
    A page going up to a place partway through a row ends with the row, and reports that it ends after the row.
    A chapter opened at a place in a row is shown from the row.

## How a chapter is read

- The pager finds a block through the chapter's index and reads it from its head, and reads on from there to the next block.
  It reaches a block past the last one that the index lists by reading on from that last one.
  A `BlockCursor` (`layout/block_cursor.h`) does this for the pager and for [the page drawer](page-drawer.md), one call of the segment reader at a time.
- A caller can supply a `ParagraphSource` to choose a measure for a whole paragraph before the setter receives any text.
  For a paragraph that begins with text and has no preceding continuation, the pager [gathers adjacent text items](segment.md) in the reader's existing buffer, one item per step.
  It offers the text and style only if the paragraph fits in 4,088 bytes and ends without a continuation.
  A change of style after the text begins, a picture, a link between items, or too much text leaves the whole paragraph with the usual measure.
  The setter receives the gathered bytes first and then the remaining items in order.
  Rows laid out side by side and drop caps also keep the usual measure.
  The source can decline by returning null or lend a measure until the next request or the end of the job.
  A [face setting](face-setting.md) with an extra paragraph face uses the same check and requires the first item to be text.
  If it accepts the paragraph, the pager uses the new style, line height, and hyphen costs from the first line onward and skips the separate measure source.
  Without either source the pager reads items as usual and skips the check.
- **The pager remembers four entries from the chapter's picture directory**, replacing the oldest entry first.
  Reading the directory displaces the text in the reader's buffer, so remembering the entries saves both reads when an icon appears again.
  Each occurrence still takes its own declared size and fits its own line.
  `Forget()` clears the entries when the chapter changes.
- **The pager keeps the location of 64 blocks** (`layout/known_blocks.h`), so that its cursor can return to a block without the index.
  It keeps the location of each block whose head it reads, and, at each lookup in the index, of the block after the one it looks up and of the sixty-two blocks before that one that the same index page lists.
  To fill a page up, the pager goes to a block and then to the one before it, over and over.
  Without the kept locations, it would look in the index for each block, and the index page and the block's page would take turns in the file's one buffer.
  With the locations kept, it looks in the index once for every sixty blocks, which is more than a page of a play laid out side by side has.
  For a page filled down that begins partway down the block that the previous page ended in, the pager goes back to that block's start by its kept location.
- To lay out a block, the pager needs two things from the block before it: whether that block is kept with the next, and the space after it.
  The pager remembers them for the last four blocks whose heads it read; otherwise it reads the head of the block before.
- **The pager keeps nothing else of a block it has laid out.**
  For a page that begins partway down a block, the pager lays out the block from its start and skips the lines above the page's first line.
  It lays out no more of a block than a page needs.
  Since a block has 8,192 characters at the most, that bounds how much text the pager lays out for a page, however long a paragraph is (below).
  The pager lays out a page filled up twice: up from its end, to find where it begins, and then down from there for its lines.
  If filling it up reaches a line that starts a page, the result is the page filled down from that line, just as a reader who goes back to a chapter's start sees the chapter's first page.
- The pager counts what it does (`BlocksSet()`, `CharactersSet()`, `HeadsRead()`, `BlocksFound()`, `BlocksKnown()`, `BlocksPassed()`, `CapitalsDropped()`, `RowsFound()`, `RowsSideBySide()`, `RowsInOrder()`), so that the pages check and `bn-pages` can measure what keeping more would save.
  The characters that the pager passes to the setter, compared with those the pages hold, measure the cost of laying out blocks from their start.
- The caller may use the segment reader for anything else between one piece of work and the next.
  If the segment reader opens another chapter, or the setting starts returning different answers, the caller calls `Forget()`, which makes the pager forget what it remembered.

## Its limits

- **Memory**: the caller provides all of it.
  It provides three things: the setter with its nodes and records, the entries for the chooser that fills a page up (at least `PageFromBottom::kMinEntries`), and the records for a page's lines (at least eight).
  The pager itself is about 2.3 KB on the device, including four tables' columns.
  With the setter and its usual memory (256 nodes and 768 records, about 12 KB), 128 entries (about 1.5 KB), and records for 64 lines (about 2 KB), the total is about 18 KB, not counting the segment reader and its page.
- **Flash**: about 18 KB, as compiled for the device.
- **What a page lays out but does not show** is bounded, however long a paragraph is.
  The pager lays out a block from its start and only as far as a page needs, and a block has 8,192 characters at the most (`epub::kSegmentMostBlockCharacters`), a limit that the segment reader enforces on every segment.
  When filling a page down, what it lays out and does not show is the text above the page's first line in that line's block, and the text laid out below its last line, in that line's block or, where the last line ends its block, in the next block.
  That is two blocks' worth, 16,384 characters at the most (`ChapterPager::kMostUnshownDown`).
  When filling a page up, or about a place, the pager finds the page first and then fills it down, which lays out the page's own lines twice and twice that amount besides (`kMostUnshown`).
  The pager also lays out lines kept together that move to the next page together, and a row of a table that it lays out in order after it has laid the row out side by side.
  Of a row that is higher than the page, it lays out side by side only as much as makes the row higher than the page, or gives it more lines than a page has records for, together with the rest of what the setter takes in the same call.
  For a table's first row that may have several columns, it first reads the row's blocks to count the columns, which lays none of them out.
  It reads at most one block more than there are records for lines.
  Laying out text on an X4 takes about 15 microseconds a character, as measured on the device, so a block's worth takes about an eighth of a second.
- **A page has no more lines than there are records.**
  A page filled down ends where the records run out, as it would where the page was full, and the pager leaves lines that are kept together for the next page together.
  A page filled up begins with the first line that there is a record for.
  In both cases the pager sets `ChapterPage::cutShort`, as it also does when the chooser that fills a page up runs out of entries.
  Every line is still on some page.
- **A page of more than one line never exceeds the page's height**, even in a damaged chapter.
  The pager lays out a page filled up in two passes.
  The first pass seeks each block through the index, and the second reads the blocks in sequence.
  Where a damaged chapter's index holds a wrong offset for a block, the two passes read different bytes, and the second pass can produce more lines than the first pass counted.
  The pager then drops lines from the top of the page until the remaining lines fit, or one line remains, and sets `ChapterPage::cutShort`.
  In a chapter that the segment writer wrote, both passes read the same lines, and the pager drops none.
- **One step's work**: a step makes one call of the segment reader, which reads, or one call of the setter, which lays out, and accepts the lines that call returns, which are no more than the breaker has nodes.
  For each of those lines, and for a line held back from the step before, the step makes one call of a chooser.
  Those calls bound their own work.
  Where a row of a table ends, the step goes over the row's records once to place them on the page, and makes one call of a chooser for the row.
  Going up, where the pager passes the chooser blocks of a row with no line, it passes one block a step.
  The step that ends a page filled down goes over its records once.
  A page filled up counts a row as one line, but a row has a record for each line of each cell.
  Where the records run out, the pager drops lines from the top of the page, one line (as pages are chosen) at a time, in a step that goes over the records once, and lays out again a row that had no room.
  A step that drops lines because they exceed the page's height also goes over the records once.
  `LastStep()` reports what a step did.
- **What a row of a table lacks.**
  Its columns are as wide as a number of average characters of the face, not as wide as their words are laid out, and there are as many columns as the table's first row has.
  A cell that spans rows is in its first row only, and the cells below it leave its column empty.
  The pager keeps no row with the rows after it, and does not keep a row of header cells with the first row below it.
- **What a drop cap lacks.**
  A picture that is not dropped at the start of a paragraph is laid out as any other inline picture: a large one on a line of its own above the paragraph's text, and a small one in its line of text.
  This includes a floated picture that the importer made a paragraph's first character ([Importing a chapter](chapter-import.md#drop-caps)), because the importer does so before it reads the picture's size.
  Where the setting does not drop such a picture because it is too small, the page drawer draws it in its line ([The page drawer](page-drawer.md)).
  The pager does not set the paragraph's text beside a picture that is too wide to be dropped, as a book that floats it beside the text asks: the picture stands above the text.
  The hyphenator receives the word that a capital is cut from without the capital, so if a line ends inside such a word, the word breaks where the rest of it would break on its own.
  The pager reports which lines stand beside a capital and nothing more.
  The code that draws the page, such as the book viewer's page drawer, decides with the setting how large to draw the capital and where.
  Code that reads a block again to draw it finds the same capital as the pager by using `CapitalGatherer` (`layout/capital_gatherer.h`), the class that the pager itself uses to gather a capital.
- **Every failure is a status.**
  The pager does not trust the chapter's bytes: a block that cannot be read ends the work with `kReadFailed`, and `ReaderStatus()` reports how the segment reader failed.
  A block's checksum is at its end, so the segment reader checks it only for a block that it reads to the end.
  No checksum confirms the head that the pager reads of the block before, or what it reads of a block that a page ends partway down.
  Lines that the pager passed to a sink before the work failed come from a block whose checksum was never confirmed.

## Tests

`tests/unit/layout/block_cursor_test.cpp` tests the cursor by itself, also in a chapter with more blocks than its index lists.

The tests write chapters into a bundle with `SegmentWriter`, and compare what the pager returns with a second implementation that shares none of its code (`tests/support/pager_reference.h`).
That implementation passes the setter each block's whole text, with the line ends around each picture that stands on a line of its own, reports to it where the paragraph continues in the next block, and reads the block's lines from it.
It chooses pages by adding up the lines' heights over the whole chapter.
The pager's fuzz target compares the pager with the same implementation ([Fuzzing](fuzzing.md)), so a rule that the pager gains is written a second time in one place.
The implementation leaves a table's rows laid out side by side to the unit tests, which work them out from the lines that it returns for each cell.
The tests compare the two in this way on four made-up chapters, with pages from 33 to 760 pixels high, and on two more that have some of their paragraphs cut into blocks that continue them.
For each, they compare every page going down from the first line, the page above each of those pages and above sixty other places (where a line begins, inside a line, past its block's end), and the page about 120 places.
Other tests check the pager against the behavior described above:
- a page filled where that leaves a paragraph's first line at its foot or its last line at its top, going down, going up, and opened at either;
- a heading's lines kept together, and the first two lines under it, for a heading by its kind and for a title marked only by being kept with the next block;
- a large picture kept with the line above it, and with both lines of its caption;
- a paragraph continued across three blocks, with the seam between each two laid out and kept as inside a paragraph;
- a paragraph of 120,000 characters opened at every fifth line, going down, going up, and about, with each page checked against the bound on what it may lay out and not show;
- a page with more lines than there are records, going down and going up;
- a capital dropped beside three lines, beside more lines than its block has, and beside more lines than the limit allows;
- a capital left in its line;
- a picture dropped beside its block's first lines, under a style item and in a block that is a picture, and a picture that the setting does not drop, laid out as any other picture;
- a large inline picture on a line of its own, as high as the picture: between words, at a paragraph's start and at its end, before a line feed, straight after another such picture, and inside a word, each with the lines that the second implementation works out; a small inline picture, also straight after a large one; no more than eight in a block; and none in a block whose capital is dropped;
- a small inline picture as wide as the setting returns for it, in the style of the text around it, two side by side inside a word, a picture whose size the chapter does not record, one in a cell measured against the cell's room, and a large picture after the eighth and one beside a drop cap, each measured in its line;
- the size at which a book shows a picture, and the lines that size calls for;
- which of a block's first characters the pager treats as its capital, in whatever items they arrive;
- a block that has a capital and cannot be read to its end, or that the setter rejects;
- a chapter of 65,576 blocks, past the end of the index;
- storage that fails at each read that a piece of work makes;
- a bit changed anywhere in a chapter's blocks;
- a chapter whose index assigns a long block the offset of a short block, and the page that ends above the block after the long one;
- and, in all of these, every step limited to one call of the segment reader or the setter and to two reads of storage.

The tests of `layout/capital_gatherer.h` check the gatherer without a pager: a block whose record declares no capital, characters of several bytes that arrive in separate items, a character with fewer bytes than its first byte declares, the style that the capital stands under, a capital ended early, and which pictures are the capital.

For rows of tables, the tests mark each block in a cell with where its row and its table begin, as the importer does.
The unit tests find the rows by those marks over the whole chapter, and each table's columns by its first row.
They work out where each cell of a row laid out side by side goes, and take the lines of the cell's blocks, as wide as the cell, from the second implementation.
They make each such row one line as high as its highest cell, and lay out a row in order in the six cases listed above.
The tests compare three made-up chapters with tables in them (rows of up to four columns, cells spanning two columns, cells of two blocks, blocks in a table inside a cell, rows higher than the page, and pictures and words wider than their cells) in this way.
The tests compare every block's lines, every page going down, the page above each of those and above eighty places inside and outside rows, and the page about 120 places together with the page going down from each.
Other tests check the pager on:
- a row's cells placed side by side, and from the right in a row that reads from the right;
- a cell further over than the first row's columns;
- a page that breaks only between rows;
- a row laid out in order for each of the six reasons;
- a word one letter too wide for its cell, whose row the pager lays out in order from whichever block it reaches the row, and three that leave their rows side by side: a word that just fits, Chinese text, and a word too wide for the page in a cell as wide as the page;
- a picture that fits its cell, which stays side by side and as high as on the page, and one wider than its cell, inline or as a block that is a picture, whose row the pager lays out in order;
- such a picture that goes to the next page together with its caption in either order;
- a cell that does not record where its row begins;
- twenty rows walked down and up, with only the table's first row read through;
- a page opened in each of those rows with nothing read through;
- three hundred paragraphs in the one cell of a table, whose pages are those of the same paragraphs in no table, with nothing read through and hardly more reads;
- a first row of more blocks than there are records for lines, read through no further than that and laid out in order from every direction;
- the columns of tables whose cells past the first column all span several, reached from each cell of the first row;
- a caption that stays with a plate where only such a cell, further on in the row, shows that the plate is wider than its own cell;
- a row of sixty blocks started again in order with no lookup in the index;
- and a row of two hundred blocks, reached going down, going up, and at a place inside it, laid out side by side only until it is higher than the page.

The tests check how the pager shares out the columns of three tables against shares worked out by hand: one with a column at its narrowest and the other column taking what is left over, one with both columns fitting at their widest, and one with a word whose narrowest width is more than the page has.
With a setting that returns no width for a character, the pager shares the columns evenly.
The tests of `layout/table_columns.h` check the same shares directly, and also what the columns page holds past the row's last column, a column it holds nothing for, more columns than it has room for, and columns that are too narrow.
Where the narrowest widths do not fit, they check columns whose words fit, columns whose words fit only with half the gap, and columns whose words do not fit even then.
They check where a cell goes in a row that reads from the right, and where a cell further over than the last column or with a span past the row's end goes.
For a block's margins and indent, they check:
- margins that fit in the cell beside the longest word;
- margins that need part of the word's width, all of it, or more than the cell, in a column that has its narrowest width and in columns that are narrower than their words;
- a margin around the table, counted at the row's two ends, in a row that reads from the left and in one that reads from the right;
- and a cell that spans columns.

A test of the pager lays out a table in a quotation, and checks that a number that its column has room for stays on one line.

The fuzz target (`fuzz_chapter_pager`, [Fuzzing](fuzzing.md)) either writes a chapter from the input and makes the same comparison, with as little memory for the pager as the input specifies, or reads the input's bytes as a segment.
In the second case every piece of work has to end in a status, and every page returned has to be lines that follow one another down the page, where the lines of a row laid out side by side count as one.
In the part of such a chapter whose blocks agree with the index and with one another about their table rows, the target also checks that a page's lines are in the chapter's order, that the page holds the place requested or ends above it, and that the page's `next` is where the page after it begins.
