# A chapter's bytes

A chapter of a book, once imported, is a run of bytes in the book's bundle ([The file a book is imported into](bundle.md)): a *segment*.
`epub/segment.h` says what those bytes are, and has what writes a segment (`SegmentWriter`) and what reads one (`SegmentReader`).
A document's blocks are found by `DocumentBlocks` ([A document's blocks](document-blocks.md)), and given to the writer, with their text, by what imports a chapter ([Importing a chapter](chapter-import.md)).

## What a chapter is

A chapter is **blocks**, one after another in the document's order: a paragraph, a heading, an item of a list, a picture standing by itself, a rule, a cell of a table.
No block is inside another, and each says of itself all that setting it needs, so reading can begin at any block with nothing before it read.

A block is its kind, a heading's level, a **style record**, and then **items**:

| Item | What it is |
|---|---|
| Text | UTF-8, never ending part way through a character |
| Style | How the text after it is set, until the next style or the block's end (below) |
| Link start, link end | The text between them is a link: inside the book, a note's reference, or out of the book; with the chapter it leads to and the name of the place there. Nothing is kept of where a link out of the book leads |
| Picture | Its number among the book's pictures, whether it stands in a line of text, its width and height as the document declares them, and the text that stands for it |
| End | How many characters the block is, whether the block after it carries it on, and the checksum of the block |

A style item has bits for bold, italic, underline, line-through, small capitals, raised, lowered and old-style figures; the same bits for which the book's own style sheets asked for; the class of the font family, and whether the book named it; which of the chapter's languages; and the size, of the block's.

A style record has only the fields a block was given, and two masks: which fields are there, and which of them came from the book's own style sheets and not from what the element is, so that the book's styles can be set aside without importing again.
The fields are the alignment, the direction, the size, the height of a line, the indent of the first line, the margins to left and right, the space before and after, bits for breaking (a page break before, keep with the next, keep together, white space as written, floated, a note's text, centred, that it carries on the block before, in two bits how many of the block's first characters are a capital that is dropped, and, of a rule, that the book shows it as a line rather than a space), how deep in quotations and in lists, what stands before an item of a list, where a cell is in its table, a declared width and height, and, of a block in a cell, how many blocks back its row and its table begin and, after its table's first row, how many columns that row reaches.
A **length** is three amounts that are added together: so much of the reader's text size, so many CSS pixels, and so much of the page's width.
It is the length a document's styles come to ([What each element comes to](element-styles.md)), and the bits of how text is set are the same ones too (`epub/style_values.h` has both), so what imports a chapter hands them over as they are.
A record with every field is 82 bytes, and one with none is not written.

**Characters** are what a place in a chapter is counted in: the bytes of its text, one for each picture, and one for a block that has neither.
A style or a link counts nothing.

**A block has 8,192 characters at the most** (`kSegmentMostBlockCharacters`).
A page that begins part of the way down a block has the block set from its start, since a paragraph's lines are chosen together, so this is what bounds the work of a page however long a paragraph is ([A chapter in pages, on a device](chapter-pager.md)).
A longer paragraph is in blocks that carry it on (`kBreakCarriesOn`), each after the first with the paragraph's record but for what only its first block has, as importing cuts one ([Importing a chapter](chapter-import.md)); the end of each but the last says that the next carries it on (`kEndCarriedOn`, `SegmentItem::carriedOn`).
8,192 leaves whole the paragraphs of ordinary prose, the longest of which are about half that.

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

Everything before the directory is records, each begun by four bytes: a kind, a byte the kind may use, and a length.
A block's head, an item and a page all begin so.
A page lies between two blocks or between two items of one and is no part of the block or of its checksum, so whoever goes from block to block passes over it by its length, and needs no index to do it.

- **An index page** has 16 bytes for each of up to 256 blocks: where the block begins, how many characters the chapter has before it, where in the source document whatever began it began, its kind, and the low byte of its bits for breaking, which is enough to choose a page by without reading the block.
  The first 65,536 blocks are indexed, in 256 pages.
  Blocks after that are still written, and are read by going on from the last that is indexed.
- **An anchor page** has the document's ids in the order they were met: each one's name, the block it is in, and how many characters into the block.
  An id on something that makes no block is at the start of the block that follows, and one after the last block is at the chapter's end.
  There are 128 pages at the most, of 4,096 bytes each.
- **A table's columns page** says what each column of a table comes to, for the pager to share a page's width among them ([A chapter in pages, on a device](chapter-pager.md)): its longest word and its longest block, in characters, two bytes each, 16 columns at the most.
  The writer measures them as the table's blocks go by (below), and writes the page once the table is over: before the block after its last, or before the chapter's last index page.
  The byte its head has for the kind says how many columns it has.
- **The page of characters** says which characters the chapter's text uses, so that whoever has a book's bundle can say which of them a fonts image lacks without reading the text (`epub/character_set.h`).
  The characters are kept by rows of 256, a row being a character's number shifted right eight places, from 0 to 0x10FF, so that every character there is has one: for each row its number in two bytes and a bit for each of its characters, the rows in the order of their numbers.
  The byte its head has for the kind says how many rows it has, 120 at the most: as many as fit in a page after its head, more than any chapter of the books in `corpus/` uses (89, a chapter of its Chinese novel, which uses 91 between all its chapters).
  A character of a row past the 120th met is not kept, and that is one thing left out.
  A picture's text is no part of it, nor is a byte that is no character.
  A chapter with no text has none.
  Nor has a chapter whose writer was given no memory to keep them in (below), and its directory says they were not kept, which is no thing left out of the chapter.
- **The directory**, at the end, says how many of each there are and where each page is, with the page's checksum, and for a table's columns page the table's first block; the chapter's blocks and characters and the length of its source document; the size of each picture the chapter shows, 512 at the most; the tables, 64 at the most; how many rows the page of characters has, with a bit set if some had no room in it (and set with no rows if they were not kept); and the tags of the languages its text names, 15 at the most, of 23 bytes at the most.
  It is 56 bytes for a chapter of one index page, one anchor page and a page of characters, and about 10 KB at every limit at once.

**Everything read is checked by something checked before it**, with no pass over the segment: the chapter's record in the bundle has the directory's checksum, the directory has each page's, and a block ends with its own.
The four bytes before a page are of no checksum: a change to them sends the reading of the blocks astray, where a block's checksum or a record that is none stops it.

What is left out for a limit is counted, and the count goes into the chapter's record: a block past the 65,536th (out of the index only), an id with a name of more than 255 bytes, one for which no anchor page is left, one in a block that is not indexed, a picture past the 512th the chapter shows (its size only), a language past the fifteenth, a table past the 64th with a columns page (its page only).

## Writing one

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

- **It writes whole pages, in order.**
  A call writes two pages at the most, and a `Step()` one.
  Nothing written is part of the bundle until it is committed: a segment that is given up, or cut off by the power going, lies past where the segments end and is written over by the next.
- **None of its memory grows with the chapter or with a paragraph.**
  It is 20,072 bytes the caller gives: the page being filled, the index page and the anchor page being filled, a kilobyte for the text item being put together, the directory's entries for every page there may be, the numbers of the pictures met and the languages' tags; and 4,336 more for the characters the text uses, a page of characters at its fullest and where each row of the Basic Multilingual Plane is among its rows, which are given apart and may not be.
  The object is 600 bytes besides in a desktop build, and 424 on the device.
- **Text given piece after piece is put together** into items of a kilobyte at the most, each ending where a character does: a document gives its text in small pieces, and an item for each would be four bytes of head for every few words.
- **A block of more characters than a block may have is not written**: text or a picture that would take a block past the most is refused (`kMisused`), and whoever writes one carries the block on in another first.
- **The pictures' sizes are given at the end**, when the document has been read through and whatever reads a picture's file is free.
  The memory the index page had holds them, so they are given only once the blocks are ended.
- **It counts what the chapter's record wants** as the text goes by: the characters, the text by class of font family (headings left out), and which rows of 256 characters the text uses.
  Where it was given the memory for them, it keeps the characters themselves too, for the page of characters, which it writes once the blocks are ended, after the last index page and the last anchor page.
  A character in the row of the one before it, which is most of a European text's, is the row's number compared and a bit set, with no call: on the device 17 instructions more than not keeping the characters, for a character of one byte.
  One in another row of the Basic Multilingual Plane met before, which is most of a Chinese text's, is found with no search and no call too, by where the writer keeps each of those rows among the rows: 27 more than not keeping them.
  A row above U+FFFF, and one not met before, is searched for among the rows kept.
  Without that memory it looks up no character, and the directory says the chapter's characters were not kept.
- **It measures each table's columns** from the blocks' style records, with nothing asked of the caller.
  A table is the blocks from one that says it is in a cell and begins its table (`kBlockTableStart`, a table start of 0) to the next that is in no cell or begins another.
  A column is measured over the blocks of the table that are one table deep and span one column, a column past the sixteenth counted as the last: its longest word, a run of characters with no space, tab or line end in it, and its longest block, a character being a byte that does not go on with the one before and a picture being one.
  They are counted in characters, not measured in a face, so that they are the same whatever face the book is set in.
  Its page has as many columns as those measured reach, those with no block measured having nothing; a table whose measured columns reach no further than the first has no page.

## Reading one

```
BeginOpen(file, record), then Step() until it says there is no more
to find a place: BeginFindBlock(), BeginFindCharacters(),
  BeginFindSource() or BeginFindAnchor(), then Step(); then Place()
for a table's columns: BeginReadColumns(), then Step(); then Columns()
for the characters: BeginReadCharacters(), then Step(); then CharacterRowAt()
to read: Seek(place) or SeekStart(); then, for each block,
  ReadBlock() until it is not kMore, and NextItem() until the item
  is the block's end, asking again whenever it says kMore
```

- **Whatever the bytes are, everything asked ends in a status.**
  A segment that fails a checksum, or says of itself what cannot be, is damaged; a checksum says when a chapter is to be imported again, and is not what makes reading one safe.
  A block is damaged as soon as its items come to more characters than a block may have, so that whoever reads one is held to what a block may cost, whatever the bytes.
- **Its memory is one page** the caller gives, and 1,640 bytes of its own in a desktop build (1,528 on the device): 768 of them the directory's entries for the tables, 360 the languages' tags and 8 the entry of the page of characters, all kept as the directory is read when the segment is opened, and 64 the columns of the last table read.
  A `Step()`, a `ReadBlock()` and a `NextItem()` each ask the file for a page's worth of bytes at the most, which is two reads of storage where they lie across two of the file's blocks.
- **A block's items are given as they are read**, before its checksum can be known: the item that is the block's end is given only if the block is what was written, and otherwise the reading ends there as damaged.
  Text is given as the bytes the segment has, which the reader has not looked at: whoever sets it has to take any bytes.
- **Finding a place** is a few steps, each of one page:

  | Looked for | Steps |
  |---|---|
  | A block by its number | 2: the page's entry in the directory, and the index page |
  | The block a count of characters falls in | 2: the directory's entries, and the index page |
  | The last block that began at or before a place in the source | 2 for each index page looked at, which is 9 pages at the most of 256 |
  | An id | 2 for each anchor page as far as the one that has it, and 2 for its block |
  | A table's columns, by its first block | 1: the table's page, its entry having been kept at opening; none for a table that has none |
  | The characters the chapter's text uses | 1: the page of characters, whose place the directory gave as it was opened; none for a chapter with no text |

  A place past the chapter's last character, and an id after its last block, are the chapter's end.
  Where a document has an id twice, the first is found.
- **The index page a block was found in gives its other blocks for nothing.**
  From a looking that found a block until the next thing asked that reads, `PlaceInHand()` gives the place of any block that page of the index has, as looking for it would, and reads nothing: for whoever will want the blocks about the one it looked for.
- **A kind of item the reader does not know** is passed over by its length and counted, and a kind of block it does not know is given with the number it has.
- **A page of characters is held to what one may be**: its rows in the order of their numbers, each a row there is and none with no characters, as many as the directory says; and one that is not is damaged.

## The tool

`bn-bundle` prints a chapter as text, writes one from the same text, and looks for a place in one:

```
./build/host/tools/bundle/bn-bundle write-chapter book.bundle 0 chapter.txt
./build/host/tools/bundle/bn-bundle chapter book.bundle 0
./build/host/tools/bundle/bn-bundle find book.bundle 0 characters 12
```

The text is a line for each thing a chapter is made of, in the order a document has them (`tools/bundle/chapter.h` has every kind of line).
This is a chapter of three blocks, as `chapter` prints it and as `write-chapter` reads it:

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
style 2 2 2* 1 900
link note 7 n1
text note
id mid
endlink
picture 9 1 64 0 0 0 80 0 a small picture
style 0 0 0 0 1000
text , and then no more.
end
block rule 0 260
end
id after
# 3 blocks, 37 characters, 0 left out, 1 index pages, 1 anchor pages, 3 ids, 0 items of no kind known
# text by class: 28 0 4 0 0 0
# rows of characters: 00
# characters: 16 in 1 row: U+0020 U+002C U+002E U+0049 U+004F U+0061 U+0064-U+0065 U+0068 U+006D-U+006F U+0072-U+0074 U+0077
```

The first line is the chapter's state, the reason its record gives, and the length of its source.
A block's line has its kind, its level, where it began in the source, and the fields of its style, each with a star if the book's style sheets gave it.
A block's end is `end`, or `end carried-on` where the block after carries it on.
A run of text is one line, whatever items it is kept in, and an id is where it is: in a block, or between two.
The lines that begin with `#` are what the chapter's record and directory say of it, and `write-chapter` does not read them; the last is the characters of its page of characters, how many, in how many rows (with `, and more with no room` where some had none), and each as `U+` and its number, a run of more than one as its first and last.
A chapter with tables has one for each table's columns page as well, after the pictures' sizes: the block the table begins with, and each column's longest word and longest block as `word/line`.

`write-chapter` prints what it wrote:

```
blocks=3 characters=37 bytes=321 directory=55 left_out=0 pictures=1
```

`find` takes `block`, `characters`, `source` or `id` and a number or a name, and prints where that is: the block, where it begins in the segment, the characters before it, where it began in the source, its kind and bits for breaking as the index has them, and how far into the block the place is.
Here: the thirteenth character, the id `mid`, the place 200 bytes into the source, the id after the last block, and an id the chapter does not have:

```
block=1 offset=30 before=3 source=180 kind=1 breaking=0 into=9
block=1 offset=30 before=3 source=180 kind=1 breaking=0 into=13
block=1 offset=30 before=3 source=180 kind=1 breaking=0 into=0
end block=3 before=37
none
```

`bn-bundle info` has a line for each chapter that was imported:

```
chapter 0: whole, 3 blocks, 37 characters, 0 left out, 321 bytes at 16384, directory of 55 at 266 c2680c0c
```

## Checked

- `tests/unit/epub/segment_test.cpp` gives the writer chapters it makes up and reads the bytes back two ways: by the places the format gives things, with none of the code under test, and with the reader.
  A small chapter is set down byte for byte.
  The rest: every limit reached and what is left out counted (65,836 blocks, ids enough for 128 pages, 600 pictures, 16 languages, a character in each of 121 rows); text cut into items at characters; the characters of text in four rows, one past the first 65,536 characters, kept and read back, and none for a chapter with no text; every call held to the pages it may write and read; a place found by each of the four ways; storage failing at every write and at each kind of read; every byte of a chapter's directory and one in seventeen of the rest changed in turn, after which whatever is asked ends in a status or gives what the chapter held; and the power going at every change of the card while a chapter is written and committed, after which the chapter is not there or is whole.
  A table's columns are worked out by hand and by the test, for cells that span, blocks a table deeper, a column past the sixteenth, a word given in two pieces, a table of one column and one that begins as another ends; and a chapter of seventy tables has pages for sixty-four.
- `e2e.SegmentTool` (`tests/e2e/segment_tool.py`) has a writer and a reader of a segment in Python, made from the format.
  What `bn-bundle` writes it reads, and what it writes `bn-bundle` reads: the chapter comes back line for line, its tables' columns are what the script works out, its page of characters has the characters the script works out from the text (and a chapter with a character in each of 125 rows the first 120 rows' and no more), `chapter` says them, and `find` says what the script works out.
- The fuzz target `segment` writes what the input describes and reads it back, its page of characters among it, and reads the input's own bytes as a segment ([Fuzzing](fuzzing.md)).
- `tests/unit/epub/character_set_test.cpp` holds the set the writer keeps the characters in to its rows' order, its limit and what it adds, takes out and counts.
