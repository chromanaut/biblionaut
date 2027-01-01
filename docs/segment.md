# Segments

A *segment* is the part of a book's [bundle](bundle.md) that holds one imported chapter.
`epub/segment.h` defines its contents, the class that writes a segment (`SegmentWriter`), and the class that reads it (`SegmentReader`).

The [chapter importer](chapter-import.md) passes the writer the blocks that [`DocumentBlocks`](document-blocks.md) finds in a document, with their text.
Later, the [pager](chapter-pager.md) and the [page drawer](page-drawer.md) read the blocks with the segment reader.

The format meets three requirements:

- **The pager can begin at any block**, so that the viewer can show any place in a chapter without reading the chapter from its start.
- **Neither class needs memory that grows with the chapter.**
- **The segment reader detects damage in each part that it reads**, without reading the whole segment first.

## The structure of a chapter

A chapter is a sequence of **blocks** in the document's order: paragraphs, headings, list items, pictures outside a line of text, rules, and table cells.
No block contains another.
Each block holds everything that the pager needs to lay it out, including the margins of the elements around it.

A block has a kind, a level if it is a heading, a **style record**, and then a sequence of **items**:

| Item | Contents |
|---|---|
| Text | UTF-8 text in whole characters |
| Style | The style of the text that follows, until the next style item or the end of the block |
| Link start, link end | The text between them is a link. The link start holds the kind of link (`LinkKind`), and the chapter and the id to which the link leads. The segment does not record the address of a link out of the book |
| Picture | The picture's number in the book, a flag for an inline picture, the width and height that the document declares, and its alternative text |
| End | The block's length in characters, a flag that is set if the next block continues it, and the block's checksum |

- **The style record** (`BlockStyle`) holds only the fields that the block has, such as its alignment, margins, list marker, and position in a table.
  One mask records which fields are present, and a second mask records which of them the book's style sheets set.
  The writer writes no record for a block without fields.
- **A style item** (`RunStyle`) holds the bits for bold, italic, and the like, the class of the font family, the language, the size, and the letter spacing.
  It also records whether the book declared the family, and can hold a key for the first font that the book names ([Font family classes](css-families.md)).
- **A length** (`StyleLength`) is the sum of an amount of the reader's text size, an amount of CSS pixels, and an amount of the page's width.
  A segment therefore does not depend on the reader's settings or on the device's screen.

### Characters

A place in a chapter is a number of **characters** from its start.
Each byte of text counts as one character, and each picture as one.
A block that has neither text nor pictures also counts as one.

A block has at most 8,192 characters (`kSegmentMostBlockCharacters`).
If a page begins partway down a block, the pager still lays out the block from its start, because it chooses the lines of a paragraph together.
The limit therefore bounds the work for a page: an X4 takes about an eighth of a second to lay out a block of that length.
It is high enough that nearly every paragraph of ordinary prose stays whole.

The importer divides a longer paragraph into several blocks.
The end item of each block except the last records that the next block continues it (`kEndCarriedOn`), and each block except the first has the bit `kBreakCarriesOn`.

## The layout of a segment

```
blocks ...
   an index page after every 256 blocks
   an anchor page whenever one is full
   a table's columns page after the table's last block
... more blocks ...
the last index page and the last anchor page
the page of characters
the directory
```

Everything before the directory is a sequence of records.
Each record begins with a head of four bytes: a kind, a byte whose meaning depends on the kind, and the length of the rest in two bytes.
Numbers are little-endian, and checksums are CRC-32.
`epub/src/segment_format.h` has the offset of each field.

| Record | Kind | The second byte | The rest |
|---|---|---|---|
| The head of a block | `SegmentBlockKind` | The level of a heading | The style record. The block's items follow as separate records |
| An item | `ItemKind` | In a link start, the `LinkKind`. In an end, `kEndCarriedOn` or 0 | The item, of at most `kSegmentMostItem` bytes |
| An index page | `kSegmentIndexPage` | 0 | One record of 16 bytes for each of up to 256 blocks |
| An anchor page | `kSegmentAnchorPage` | 0 | The ids, in at most 4,096 bytes |
| A columns page | `kSegmentColumnsPage` | The number of columns | Four bytes for each column |
| The page of characters | `kSegmentCharactersPage` | The number of rows | 34 bytes for each row |

A page is between two blocks, except that an anchor page can also be between two items of a block.
It is not part of the block, and the block's checksum does not cover it.

- **An index page** records where each block is in the segment, in the chapter's characters, and in the source document, with the block's kind and its breaking bits (`BlockStyle::breaking`).
  The pager can therefore choose pages without reading every block.
- **An anchor page** lists the document's ids in order.
  For each id, it holds the length of the name (1 byte), the name, the number of the block (2), and the number of characters into the block (4).
  An id on an element that makes no block belongs to the start of the next block.
  The block number of an id after the last block is the chapter's number of blocks.
- **A columns page** records the lengths of the longest word and the longest block in each column of a table.
  Each length is a number of characters, in two bytes.
  The pager divides the width of a page among the columns with these measurements.
- **The page of characters** records which characters the chapter's text uses, as a [character set](../epub/include/epub/character_set.h): rows of 256 characters, with a bit for each character.
  Code can therefore find the characters that a [fonts image](fonts.md) lacks without reading the text.
  The page does not include the alternative text of pictures.
  A chapter without text has no such page.

### The directory

The directory is the last part of the segment:

| Bytes | Contents |
|---|---|
| 2, 2, 2, 2 | The numbers of index pages, anchor pages, pictures, and languages |
| 4, 4 | The numbers of blocks and characters |
| 4 | The number of bytes that the importer read of the source document, as [the parser repaired it](xml.md#repairs) |
| 2 | The number of columns pages |
| 2 | The number of rows in the page of characters. The writer sets the bit `kSegmentCharactersLeftOut` if the page lacks some characters. If the chapter has text but the writer did not keep its characters, the number of rows is 0 and the bit is set |
| 12 for each index page | The page's offset, the number of characters before its first block, and its checksum |
| 12 for each anchor page | The page's offset (4), its length (2), its number of ids (2), and its checksum (4) |
| 8 for each picture, in the order of their numbers | The picture's number (2), its width and height in pixels (2, 2), a flag that is set if the importer could read them (1), and an unused byte |
| 12 for each columns page | The table's first block, the page's offset, and its checksum |
| 8 if there is a page of characters | The page's offset and its checksum |
| The rest | The tags of the languages that the text uses, each with its length in a byte before it |

The offset of a page is the offset of the first byte after the page's head.

### Checksums

The chapter's record in the bundle holds the directory's checksum.
The directory holds the checksum of each page, and each block ends with its own checksum.
The segment reader can therefore check each part that it reads against a part that it has already checked.

No checksum covers the head of a page, which holds the page's length.
A damaged length could lead the segment reader to the start of a later block.
That block would pass its own checksum, and the segment reader would not notice the blocks that it skipped.
The segment reader therefore checks the length of each page that it skips:

- An index page before another block must be full.
- The directory records the offset and the length of each anchor page.
  The segment reader loads these entries in a separate call, so that no call reads more than a page of data.
- The head of a columns page holds both the number of columns and the length, and damage could change both so that they still agree.
  The segment reader therefore reads the columns, and checks them and their offset against the directory.

## Limits

The format has room for a limited number of some things.
The writer leaves out what is over a limit, and counts it in the chapter's record (`BundleChapter::leftOut`):

| Limit | Constant | Over the limit, the chapter lacks |
|---|---|---|
| 65,536 blocks | `kSegmentIndexedBlocks` | The block's entry in the index, and the ids in the block. The segment reader can reach the block only by reading forward from the last block in the index |
| 128 anchor pages | `kSegmentAnchorPages` | The id |
| 255 bytes in the name of an id | `kSegmentMostName` | The id |
| 512 different pictures | `kSegmentPictures` | The picture's size |
| 64 columns pages | `kSegmentTables` | The table's columns page |
| 15 languages, with tags of 23 bytes | `kSegmentLanguages`, `kSegmentMostLanguage` | The language. The writer records the book's language for the text instead |
| 120 rows of characters | `kCharacterSetRows` | The characters of any other row in the page of characters. The writer counts this once for the chapter |

A columns page also has at most 16 columns (`kSegmentTableColumns`), and the last one includes the measurements of every column after it.

## Writing a segment

The comment on `SegmentWriter` gives the order of the calls.

- **Nothing that the writer writes is part of the bundle until the caller commits it.**
  If the importer abandons a segment, or a power loss interrupts it, the next segment overwrites it.
- **The writer writes whole pages in order.**
  A call writes at most two pages, and a `Step()` at most one.
- **The writer's memory has a fixed size.**
  The caller provides about 20 KB (`kSegmentWriterBytes`), and about 4 KB more in which the writer collects the chapter's characters (`kCharacterSetBytes`).
  The second part is optional.
  Without it, the directory records that the writer did not keep the characters.
- **The writer combines pieces of text** into items of at most a kilobyte, because the parser passes text in small pieces and each item costs a head of four bytes.
- **The caller passes the sizes of the pictures at the end.**
  The writer stores the sizes in the memory of the index page, which is free only after the writer has written the last index page.
- **The writer measures each table's columns** from the blocks that it receives.
  A table extends from a block that begins it (`BlockStyle::tableStart` is 0) to the next block that is in no cell, or that begins another table.
  The writer measures only cells that span one column, and ignores the tables inside cells.
  It counts characters, not widths in a font, so the measurements apply to any font that the reader chooses.
  A table whose measured cells are all in the first column gets no page.

The [shelf importer](shelf-importer.md) uses `HasAnchors()` to skip the search for [contents locations](contents-places.md) in a chapter without ids.

## Reading a segment

The comment on `SegmentReader` gives the order of the calls.

- **Any bytes lead to a status.**
  The segment reader reports damage if a part fails its checksum or holds an impossible value.
  The caller can then import the chapter again.
  Memory safety does not depend on the checksums, because the segment reader also checks every offset and length before it uses them.
- **The segment reader's memory is one page**, which the caller provides, and about 1.5 KB in the object, which holds the entries for the columns pages and the language tags.
- **Each call requests at most a page of data from the file.**
  The call can take two reads of the card, if the data crosses a multiple of the buffer size of `core::BlockFile`.
- **The segment reader returns the items of a block before it can check the block's checksum.**
  If the checksum or the number of characters is wrong, it returns `kDamaged` instead of the end item.
  It does not check that text is valid UTF-8, so code that lays out text must accept any bytes.
- **The segment reader skips an item of an unknown kind**, and counts it (`UnknownItems()`).
  It returns a block of an unknown kind with the number of that kind.

### Finding a place

A search takes a few steps, and each step reads at most one page:

| Search | Steps |
|---|---|
| A block by its number | 2: the directory's entry for the index page, and the index page |
| The block that contains a character | 2: the directory's entries for all index pages, and the index page |
| The last block that begins at or before an offset in the source document | 2 for each index page that the binary search examines, at most 9 |
| An id | 2 for each anchor page up to the page with the id, and 2 for the id's block |
| The ids in one anchor page | 2: the directory's entry, and the anchor page |
| A table's columns | 1, or none if the table has no page |
| The page of characters | 1, or none if the chapter has no such page |

- If the document has the same id twice, the search finds the first.
- Code that looks for many ids, such as [`ChapterTitles`](../books/include/books/chapter_titles.h), should read each anchor page once and compare the names itself.
  A separate search for each id starts again at the first anchor page.
- After a search, `PlaceInHand()` returns the places of the other blocks on the same index page without another read.
- `MayHaveColumns()` returns whether a table may have a cell that spans one column and is outside the first column.
  It also reads nothing.

### Gathering a paragraph

To choose a face for a whole paragraph, the pager and the page drawer need the paragraph's text in one piece ([The face setting](face-setting.md)).
`GatherText()` appends the next text item to the text that `NextItem()` returned, and returns `kMore`.
It returns `kOk` if the next record is not text, or if the combined text would be longer than `kSegmentMostText`.
`ends` is then true only if the next record is the end of a block that no other block continues.
The caller must still read the end item with `NextItem()`, which checks the block.

## The tool

`bn-bundle` prints a chapter as text, writes a chapter from such text, and finds a place in a chapter:

```
./build/host/tools/bundle/bn-bundle write-chapter book.bundle 0 chapter.txt
./build/host/tools/bundle/bn-bundle chapter book.bundle 0
./build/host/tools/bundle/bn-bundle find book.bundle 0 characters 12
```

`tools/bundle/chapter.h` describes each kind of line.
This is a chapter of three blocks:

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

The first line has the chapter's state, the reason in its record, and the length of its source document.
A `block` line has the block's kind, its level, its offset in the source document, and its style fields.
A star follows each field that the book's style sheets set.
`text` joins consecutive text items.
The lines that begin with `#` come from the chapter's record and its directory, and `write-chapter` ignores them.
A chapter with tables also has a `#` line for each columns page, with the table's first block and each column's longest word and longest block.

`find` accepts `block`, `characters`, `source`, or `id`, and then a number or a name.
It prints the place that it finds (`SegmentPlace`), here for the thirteenth character, for the id `after`, and for an id that the chapter does not have:

```
block=1 offset=30 before=3 source=180 kind=1 breaking=0 into=9
end block=3 before=37
none
```

## Tests

```
./build/host/tests/epub_tests --gtest_filter='Segment*'
ctest --preset host -R e2e.SegmentTool
```

- `tests/unit/epub/segment_test.cpp` reads the writer's segments in two ways: with the segment reader, and with a second reader in the test that uses none of the code under test.
  It also reaches every limit, makes each write and several kinds of read fail, and damages segments.
- `e2e.SegmentTool` compares `bn-bundle` with a second writer and a second reader in Python (`tests/e2e/reference/segment.py`).
- The fuzz target `segment` writes the chapter that the input describes and reads it back, and also reads the input itself as a segment ([Fuzzing](fuzzing.md)).
