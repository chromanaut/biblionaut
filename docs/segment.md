# Segments

An imported chapter of a book is a run of bytes in the book's bundle ([The bundle](bundle.md)), called a *segment*.
`epub/segment.h` defines those bytes, and holds the class that writes a segment (`SegmentWriter`) and the class that reads one (`SegmentReader`).
`DocumentBlocks` finds a document's blocks ([A document's blocks](document-blocks.md)), and the chapter importer ([Importing a chapter](chapter-import.md)) passes them, with their text, to the writer.

## What a chapter is

A chapter is a sequence of **blocks** in the document's order: a paragraph, a heading, an item of a list, a picture that stands by itself, a rule, or a cell of a table.
No block is inside another, and each block holds everything needed to lay it out, so `SegmentReader` can begin at any block without reading anything before it.

A block holds its kind, a heading's level, a **style record**, and then **items**:

| Item | What it is |
|---|---|
| Text | UTF-8 that never ends partway through a character |
| Style | How the text after it is laid out, until the next style item or the end of the block (below) |
| Link start, link end | The text between them is a link: to a place inside the book, a marked or inferred note reference, a backlink, or a place outside the book. The link holds the chapter it leads to and the name of the place there. The segment does not record where a link out of the book leads |
| Picture | Its number among the book's pictures, whether it stands in a line of text, its width and height as the document declares them, and the text that stands for it |
| End | The block's length in characters, whether the next block carries it on, and the block's checksum |

A style item holds:

- bits for bold, italic, underline, line-through, small capitals, raised, lowered, and old-style figures;
- the same bits again, recording which of them the book's own style sheets specified;
- the family class, whether the book declared it, and an optional four-byte key for the first named face ([Font family classes](css-families.md));
- which of the chapter's languages the text is in;
- the size, relative to the block's size;
- the letter spacing that the book declares, positive or negative, in thousandths of the reader's text size.

A style record holds only the fields that the block has, and two masks.
One mask records which fields are present.
The other records which of them came from the book's own style sheets rather than from what the element is.
The fields are:

- the alignment and the direction;
- the size and the height of a line;
- the indent of the first line;
- the left and right margins;
- the space before and after;
- bits for breaking: a page break before, keep with the next, keep together, white space as written, floated, a note's text, centered, carries on the block before, two bits for how many of the block's first characters are a drop cap, for a rule, whether the book shows it as a line rather than as a space, keep with the previous, and the start of a marked note;
- how deep the block is in quotations and in lists;
- the marker that stands before an item of a list, with its number, and the markers of the items around that item whose first block the block also is, each with its number and how far the block's start side is in from that item's ([A document's blocks](document-blocks.md));
- where a cell is in its table;
- a declared width and height;
- for a block in a cell, how many blocks back its row and its table begin, and, after its table's first row, how many columns that row reaches.

A **length** is the sum of three amounts: an amount of the reader's text size, an amount of CSS pixels, and an amount of the page's width.
It is the same length that a document's computed styles use ([Computed element styles](element-styles.md)), and the bits that describe how text is laid out are the same bits too (`epub/style_values.h` defines both), so the chapter importer passes them to the writer unchanged.
The marker's first byte holds the marker in its low six bits and how many outer markers follow its number in its high two, and each outer marker takes 11 bytes: its marker, its number, and its length.
A record with every field and no outer markers is 82 bytes, and one with three outer markers, the most it may hold (`kMostOuterMarkers`), is 115 bytes (`kBlockStyleMostBytes`).
The writer writes no record for a block with no fields.

**Characters** are the unit of a place in a chapter: each byte of text counts as one, each picture counts as one, and a block with neither text nor pictures counts as one.
A style item or a link counts as nothing.

**A block has at most 8,192 characters** (`kSegmentMostBlockCharacters`).
When a page begins partway down a block, the pager lays out the block from its start, because a paragraph's lines are chosen together.
So this limit bounds the work of a page, however long a paragraph is ([The chapter pager](chapter-pager.md)).
The importer cuts a longer paragraph into several blocks, and marks each block after the first as carrying on the block before (`kBreakCarriesOn`, [Importing a chapter](chapter-import.md)).
Each block after the first has the paragraph's style record, except for the fields that only the first block has.
The end item of each block but the last records that the next block carries it on (`kEndCarriedOn`, `SegmentItem::carriedOn`).
With a limit of 8,192, the paragraphs of ordinary prose stay whole: in nine in ten of the documents of `corpus/`, the largest paragraph is at most 2,939 bytes long ([Real books](real-books.md)).

## The segment

```
blocks ...
   an index page after every 256 blocks
   an anchor page whenever one is full
   a table's columns page after the table's last block
... more blocks ...
the last index page and the last anchor page, as full as they are
the page of characters the chapter's text uses
the directory
```

Everything before the directory is a sequence of records, and each record begins with four bytes: a kind, a byte that the kind may use, and a length.
A block's head, an item, and a page all begin this way.
A page lies between two blocks, or, if it is an anchor page, between two items of one block, and is not part of the block or of its checksum.
A reader that moves from block to block skips a page by its length, and needs no index to do so.

- **An index page** holds 16 bytes for each of up to 256 blocks: where the block begins, how many characters the chapter has before it, the offset in the source document of whatever began the block, its kind, and both bytes of its breaking bits.
  These fields let the pager choose a page without reading the block.
  The writer indexes the first 65,536 blocks, in 256 pages.
  The writer still writes the blocks after those, and `SegmentReader` reaches them by reading on from the last indexed block.
- **An anchor page** holds the document's ids in the order in which the writer encountered them: each id's name, the block it is in, and how many characters into the block it is.
  An id on an element that makes no block is at the start of the next block, and an id after the last block is at the chapter's end.
  The writer reports `HasAnchors()` after finishing so the reader can skip [contents location searches](contents-places.md) for a document without anchors.
  A segment has at most 128 anchor pages, of 4,096 bytes each.
- **A table's columns page** records the measurements of each column of a table, so that the pager can share a page's width among the columns ([The chapter pager](chapter-pager.md)).
  For each column it holds the longest word and the longest block, in characters, in two bytes each, for at most 16 columns.
  The writer measures them as it writes the table's blocks (below), and writes the page once the table is over: before the block that follows the table's last block, or before the chapter's last index page.
  The second byte of the page's head holds the number of columns.
- **The page of characters** records which characters the chapter's text uses, so that a program that has a book's bundle can determine which of those characters a fonts image lacks without reading the text (`epub/character_set.h`).
  It groups the characters in rows of 256.
  A character's row is its number shifted right eight places, from 0 to 0x10FF, so every character has a row.
  For each row, the page holds the row's number in two bytes and a bit for each of the row's characters, and the rows are in the order of their numbers.
  The second byte of the page's head holds the number of rows, at most 120.
  That is as many as fit in a page after its head, and more than any chapter of the books in `corpus/` uses: the most is 89, in a chapter of its Chinese novel, which uses 91 across all its chapters.
  The writer does not keep a character whose row comes after the first 120 rows it meets.
  However many characters it drops this way, it counts one thing left out for the chapter.
  The page does not include a picture's text, nor a byte that is not a character.
  A chapter with no text has no page of characters.
  Neither does a chapter whose caller provided the writer no memory to keep the characters in (below).
  Its directory records that the writer did not keep the characters, and the writer does not count this as a thing left out of the chapter.
- **The directory**, at the end, holds:
  - how many there are of each kind of page, where each page is, and each page's checksum, with the table's first block for a table's columns page;
  - the chapter's blocks and characters, and how far into its source document the importer read, in the bytes of the document as the parser repaired it ([XML](xml.md#repairs));
  - the size of each picture the chapter shows, for at most 512 pictures;
  - the tables, at most 64;
  - how many rows the page of characters has, with a bit that is set if some characters had no room in it (and set with no rows if the characters were not kept);
  - the tags of the languages that the text names, at most 15 tags of at most 23 bytes each.

  The directory is 56 bytes for a chapter with one index page, one anchor page, and a page of characters, and about 10 KB with every limit reached at once.

**`SegmentReader` checks everything it reads against something it checked before**, with no pass over the whole segment.
The chapter's record in the bundle holds the directory's checksum, the directory holds each page's checksum, and each block ends with its own checksum.
No checksum covers the four bytes before a page, which hold the page's length.
A wrong length there could lead `SegmentReader` to the start of a later block, which passes its own checksum, and the chapter would lack the blocks between.
So `SegmentReader` checks the length before it skips a page, and reports the segment as damaged if the length is not what it must be:

- an index page that a block follows is full, which is 4,096 bytes;
- a table's columns page holds four bytes per column, and its position and checksum must match the table's entry in the directory;
- the directory records how long an anchor page is, and where it begins.

The column count and the length share the same unchecked header, so damage can change them both and leave them in agreement.
The reader checks the bytes of the columns, at most 64, against the checksum it kept when it opened the segment.
To check an anchor page, `SegmentReader` reads the directory's entries for those pages again, at most 1,536 bytes.
It does so in a call of its own, so that no call requests more than a page of data.

The writer counts everything it leaves out because of a limit, and the chapter's record holds the count:

- a block past the 65,536th (left out of the index only);
- an id whose name is longer than 255 bytes;
- an id for which no anchor page is left;
- an id in a block that is not indexed;
- a picture past the 512th that the chapter shows (only its size is left out);
- a language past the fifteenth;
- a table past the 64th that has a columns page (only its page is left out).

## Writing a segment

```
Begin(file, bundle.DataEnd())
for each block:
  BeginBlock(), then Text(), Style(), LinkStart(), LinkEnd() and
  Picture() as the block has them, then EndBlock(carriedOn)
Anchor() wherever an id is met, in a block or between two
BeginEndBlocks(), then Step() until it says there is no more
SetPictureSize() for each of Pictures() whose size could be read
BeginFinish(), then Step() until it says there is no more
bundle.Commit(chapter, writer.Chapter())
```

- **The writer writes whole pages, in order.**
  A call writes at most two pages, and a `Step()` at most one.
  Nothing the writer writes is part of the bundle until the caller commits it.
  A segment that the caller abandons, or that a power loss cuts off, lies past the end of the segments, and the next segment overwrites it.
- **None of its memory grows with the chapter or with a paragraph.**
  The caller provides 20,072 bytes, which hold the page being filled, the index page and the anchor page being filled, a kilobyte for the text item being assembled, the directory's entries for every page there may be, the numbers of the pictures met, and the languages' tags.
  The caller provides 4,336 bytes more for the characters the text uses, which hold a page of characters at its fullest and where each row of the Basic Multilingual Plane is among its rows.
  The caller provides those separately, and may leave them out.
  The object itself occupies 600 bytes more in a desktop build, and 424 on the device.
- **The writer joins text that it is given piece by piece** into items of at most a kilobyte, each ending at the end of a character.
  A document's text arrives in small pieces, and an item for each piece would cost four bytes of head for every few words.
- **The writer does not write a block that has more characters than a block may have.**
  It rejects text or a picture that would take a block past the limit (`kMisused`), and a caller that has more must first start another block that carries this one on.
- **The caller passes the pictures' sizes at the end**, once it has read the document through and whatever reads a picture's file is free.
  The writer holds the sizes in the memory that the index page used, so the caller can pass them only once the blocks are ended.
- **The writer counts what the chapter's record needs** as it receives the text: the characters, the text by class of font family (headings excluded), and which rows of 256 characters the text uses.
  Where the caller provided the memory for them, the writer also keeps the characters themselves for the page of characters, which it writes once the blocks are ended, after the last index page and the last anchor page.
  Most characters of a European text are in the same row as the character before them.
  For such a character the writer compares the row's number and sets a bit, with no call: on the device, that costs 17 instructions more than not keeping the characters, for a character of one byte.
  Most characters of a Chinese text are in another row of the Basic Multilingual Plane that the writer has encountered before.
  The writer also finds such a row with no search and no call, because it records where it keeps each of those rows among its rows: that costs 27 instructions more than not keeping them.
  The writer searches the rows it keeps for a row above U+FFFF, and for a row it has not encountered before.
  Without that memory it looks up no character, and the directory records that the chapter's characters were not kept.
- **The writer measures each table's columns** from the blocks' style records, and needs nothing from the caller to do so.
  A table is the run of blocks from a block that is in a cell and begins its table (`kBlockTableStart`, a table start of 0) to the next block that is in no cell or begins another table.
  The writer measures a column over the table's blocks that are one table deep and span one column, and counts a column past the sixteenth as the last.
  It measures the column's longest word, which is a run of characters with no space, tab, or line end in it, and its longest block.
  Here a character is a byte that does not continue the one before it, and a picture counts as one character.
  These are counts of characters, not widths measured in a face, so they are the same whatever face the book is laid out in.
  The page has as many columns as the measured columns reach, and a column with no block measured holds nothing.
  A table whose measured columns reach no further than the first column has no page.
  So `SegmentReader::MayHaveColumns()` answers from the directory alone, with no read, whether a table may have a cell that spans one column and is past the first: such a table has a page, unless the directory was full.

## Reading a segment

```
BeginOpen(file, record), then Step() until it says there is no more
to find a place: BeginFindBlock(), BeginFindCharacters(),
  BeginFindSource() or BeginFindAnchor(), then Step(); then Place()
for the ids of a page: BeginReadAnchors(page), then Step(); then
  NextAnchor()
for a table's columns: BeginReadColumns(), then Step(); then Columns()
for the characters: BeginReadCharacters(), then Step(); then CharacterRowAt()
to read: Seek(place) or SeekStart(); then, for each block,
  ReadBlock() until it is not kMore, and NextItem() until the item
  is the block's end, asking again whenever it says kMore
```

`GiveUp()` abandons whatever `Step()` had still to finish, so that the caller can begin something else.

- **Whatever the bytes are, every request ends in a status.**
  A segment that fails a checksum, or that contains values that cannot be valid, is damaged.
  A checksum shows when a chapter needs to be imported again, but reading a chapter does not rely on its checksums to be safe.
  A block is damaged as soon as its items add up to more characters than a block may have, so that no bytes can make reading a block cost more than a valid block may cost.
- **`SegmentReader`'s memory is one page**, which the caller provides, and 1,640 bytes in the object itself in a desktop build (1,532 on the device).
  Of those bytes, 768 hold the directory's entries for the tables, 360 the languages' tags, and 8 the entry of the page of characters: `SegmentReader` keeps all of these as it reads the directory when it opens the segment.
  Another 64 hold the columns of the last table read.
  A `Step()`, a `ReadBlock()`, and a `NextItem()` each request at most a page's worth of bytes from the file, which is two reads of storage where those bytes lie across two of the file's blocks.
- **`SegmentReader` returns a block's items as it reads them**, before it can know the block's checksum.
  It returns the block's end only if the block passes its checksum and has the number of characters that its end records; otherwise it reports the block as damaged, and reading ends there.
  It returns text as the bytes that the segment has, without looking at them, so a caller that lays out the text must accept any bytes.
  Between items, `PeekEnd()` checks whether the next header marks an end without a continuation.
  It reads at most four bytes without advancing or overwriting the current text.
  The caller still uses `NextItem()` to read and check the end.
  After a text item, `GatherText()` can append the next text item to the same buffer without crossing a record of another kind.
  Each call reads at most one header and one text payload, checks the block limit, and includes each consumed record in the checksum.
  It returns `kMore` after each append and stops at 4,088 bytes or before a record that would exceed that limit.
  On `kOk` the caller has the gathered prefix and knows whether an end without a continuation follows it.
  The next record still belongs to `NextItem()`, even when the rest of the text did not fit.
- **Finding a place** takes a few steps, each of which reads one page:

  | Looked for | Steps |
  |---|---|
  | A block by its number | 2: the page's entry in the directory, and the index page |
  | The block that a count of characters falls in | 2: the directory's entries, and the index page |
  | The last block that began at or before a place in the source | 2 for each index page examined, which is at most 9 of the 256 pages |
  | An id | 2 for each anchor page up to the one that holds it, and 2 for its block |
  | The ids of one anchor page, with their places | 2: the page's entry in the directory, and the anchor page |
  | A table's columns, by its first block | 1: the table's page, whose entry `SegmentReader` kept when it opened the segment; none for a table that has no page |
  | The characters the chapter's text uses | 1: the page of characters, whose place the directory recorded when the segment was opened; none for a chapter with no text |

  A place past the chapter's last character, and an id after its last block, are at the chapter's end.
  Where a document has the same id twice, `SegmentReader` finds the first.
  Code that looks for many ids of a chapter reads the anchor pages in order and compares the ids itself, as `reader::ChapterTitles` does, because a search for each id reads the pages again from the first.
- **The index page in which `SegmentReader` found a block provides the places of its other blocks at no cost.**
  After a search that found a block, and until the next request that reads, `PlaceInHand()` returns the place of any block on that index page, as a search for it would, without reading anything.
  This serves a caller that will want the blocks around the one it searched for.
- **`SegmentReader` skips an item of a kind it does not know** by its length, and counts it.
  It returns a block of a kind it does not know with the number that the block has.
- **`SegmentReader` checks that a page of characters is valid.**
  Each row's number must be at most 0x10FF and greater than the number of the row before it, each row must have at least one character, and there must be as many rows as the directory records.
  A page that breaks any of these rules is damaged.

## The tool

`bn-bundle` prints a chapter as text, writes a chapter from the same text, and finds a place in a chapter:

```
./build/host/tools/bundle/bn-bundle write-chapter book.bundle 0 chapter.txt
./build/host/tools/bundle/bn-bundle chapter book.bundle 0
./build/host/tools/bundle/bn-bundle find book.bundle 0 characters 12
```

The text has a line for each part of a chapter, in the document's order (`tools/bundle/chapter.h` lists every kind of line).
Here is a chapter of three blocks, as `chapter` prints it and as `write-chapter` reads it:

```
chapter whole 0 4321
language fr
size 9 640 480
id top
block heading 2 100 align=3* breaking=258
text One
end
block paragraph 0 180
text It was a 
style 2 2 2* 1 900 0
link note 7 n1
text note
id mid
endlink
picture 9 1 64 0 0 0 80 0 a small picture
style 0 0 0 0 1000 0
text , and then no more.
end
block rule 0 260
end
id after
# 3 blocks, 37 characters, 0 left out, 1 index pages, 1 anchor pages, 3 ids, 0 items of an unknown kind
# text by class: 28 0 4 0 0 0
# rows of characters: 00
# characters: 16 in 1 row: U+0020 U+002C U+002E U+0049 U+004F U+0061 U+0064-U+0065 U+0068 U+006D-U+006F U+0072-U+0074 U+0077
```

The first line holds the chapter's state, the reason that its record stores, and the length of its source.
A block's line holds its kind, its level, where it began in the source, and the fields of its style, each with a star if the book's style sheets set it.
A block ends with `end`, or with `end carried-on` where the next block carries it on.
A run of text is one line, however many items store it, and an id appears where it is: in a block, or between two blocks.
The lines that begin with `#` show what the chapter's record and directory record about the chapter, and `write-chapter` does not read them.
The last of them lists the characters in the page of characters: how many there are, in how many rows (with `, and more with no room` where some had no room), and each as `U+` and its number.
That line shows a run of more than one character as the run's first and last.
A chapter with tables also has a `#` line for each table's columns page, after the pictures' sizes: the table's first block, and each column's longest word and longest block as `word/line`.

`write-chapter` prints what it wrote:

```
blocks=3 characters=37 bytes=321 directory=55 left_out=0 pictures=1
```

`find` accepts `block`, `characters`, `source`, or `id` and a number or a name, and prints where that place is.
It prints the block, where the block begins in the segment, the characters before it, where it began in the source, its kind and breaking bits as the index records them, and how far into the block the place is.
Here `find` looks for the thirteenth character, the id `mid`, the place 200 bytes into the source, the id after the last block, and an id that the chapter does not have:

```
block=1 offset=30 before=3 source=180 kind=1 breaking=0 into=9
block=1 offset=30 before=3 source=180 kind=1 breaking=0 into=13
block=1 offset=30 before=3 source=180 kind=1 breaking=0 into=0
end block=3 before=37
none
```

`bn-bundle info` prints a line for each chapter that was imported:

```
chapter 0: whole, 3 blocks, 37 characters, 0 left out, 321 bytes at 16384, directory of 55 at 266 c2680c0c
```

## Tests

- `tests/unit/epub/segment_test.cpp` passes the writer chapters that the test makes up, and reads the bytes back in two ways: by the offsets the format defines, with none of the code under test, and with `SegmentReader`.
  It checks a small chapter byte for byte.
  The other tests cover:
  - every limit reached, and the count of what the writer leaves out (65,836 blocks, enough ids for 128 pages, 600 pictures, 16 languages, a character in each of 121 rows);
  - text cut into items at the ends of characters;
  - the characters of text in three rows, one of them past the first 65,536 characters: the writer keeps them and `SegmentReader` reads them back, the page holds no byte that is not a character and no picture's text, and a chapter with no text keeps none;
  - every call held to the pages it may write and read;
  - a place found in each of the four ways;
  - storage failing at every write and at each kind of read;
  - every byte of a chapter's directory, and one byte in seventeen of the rest, changed in turn, after which every request ends in a status or returns what the chapter held;
  - every bit of the four bytes before a page of each kind that a block follows, changed in turn, in a chapter where a wrong length leads to the start of another block;
  - a columns page whose count and length change together to include the next block;
  - the power lost at every change to the card while a chapter is written and committed, after which the chapter is either absent or whole.

  The tests work out a table's columns both by hand and in their own code, for cells that span, blocks a table deeper, a column past the sixteenth, a word passed in two pieces, a table of one column, and a table that begins as another ends.
  A chapter of seventy tables has pages for sixty-four.
- `e2e.SegmentTool` (`tests/e2e/segment_tool.py`) uses a second writer and a second reader of a segment, in Python, built from the format (`tests/e2e/reference/segment.py`).
  The script reads what `bn-bundle` writes, and `bn-bundle` reads what the script writes.
  The test checks that each side reads back, line for line, the chapter that the other wrote, and that the chapter's tables' columns are what the script works out.
  It checks that the page of characters holds the characters that the script works out from the text, and that a chapter with a character in each of 125 rows keeps the first 120 rows' characters and no more.
  It checks that `chapter` prints those characters, and that `find` prints what the script works out.
- The fuzz target `segment` writes what the input describes and reads it back, including its page of characters and its tables' columns, and also reads the input's own bytes as a segment ([Fuzzing](fuzzing.md)).
- `tests/unit/epub/character_set_test.cpp` checks that the set in which the writer keeps the characters holds its rows in order, keeps to its limit, and adds, removes, and counts characters correctly.
