# The library's index

The [library](screens.md#the-library) shows the title and the author of each book, and how much of it has been read.
To get these from the books' own files, the library would have to open several files for each page of its list.
So `LibraryIndex` (`books/library_index.h`) keeps them in one file on the card, `/.biblionaut/library`, with one *record* for each book.
The [responsiveness test](x4-responsiveness.md) uses a separate index so the reader's recent books cannot change the selection.

The index writes a record in three cases:

- **The reader leaves a book for the library.**
  The index saves that book's title, author, and progress.
- **The library shows a book that has never been opened.**
  The library reads the title, the author, and the location of the cover from the EPUB ([The title of a book that has not been opened](title-reader.md)), and adds a record.
  The row shows "New" until the reader opens the book.
- **The library shows a book whose record is out of date.**
  The library reads the EPUB again and replaces the record ([An EPUB replaced by another](#an-epub-replaced-by-another), [A cover that other rules looked for](#a-cover-that-other-rules-looked-for)).

The index writes nothing at a page turn.
Between two visits to the library, only the open book's progress can change, and the index saves it at the next visit.
If the device loses power before the reader returns to the library, the index keeps the old percentage until the next visit.
The book still opens at the right page, because the [place file](place-file.md) is separate.

## A visit to the library

1. The [screen switcher](screens.md#the-screen-switcher) passes the open book to `SetOpen()`: the title and the author from the bundle, and the [percentage](book-progress.md) for the page shown.
   The open book's row therefore does not wait for the card.
   The switcher also passes the title of the part of the book that the reader is in, such as a chapter (`OpenPart()`).
   The index does not write that title to the file.
2. `BeginOrder()` begins one *pass* over the file, and `ReadStep()` reads `kRecordsPerStep` records in each call.
   The pass finds out when each book was read ([The order of the books](#the-order-of-the-books)), the position of the open book's record, and a free position for a new record.
   The index also keeps a 16-bit hash of the name in each record, the *tag*.
3. The library lists the books, and calls `BeginRead()` and `ReadStep()` for the rows of the page.
   `ReadStep()` compares the tags with the names on the page, at most `kTagsPerStep` in each call, and reads only the records that match.
   A page therefore costs about one sector for each row, however many books the index holds.
   Two names have the same tag with a chance of 1 in 65,535.
   `ReadStep()` also compares the whole name, so such a match costs only one extra read.
4. Once `RowsKnown()` returns true, the library draws the page.
5. While the panel refreshes, the library calls `Save()`, which writes the open book's record.
   `Save()` has nothing to write if the record already holds the same data and is the most recent record.
6. The library reads the titles of new books, and calls `Add()` for each.
   For the listed books that are not on the page, `MayHold()` compares the tags to find out which have no record yet.

`Add()` also stores the location of the book's cover.
`ReadCover()` reads the location from the record again when the library makes the [cover](library-cover.md), so the index does not hold a location in memory for each row.
`Save()` stores no cover, because the bundle of an opened book records it.

### The order of the books

The library lists the open book first, then the books that have been read, with the most recent first, and then the other books by name.
`ReadingOrder` (`books/reading_order.h`) gives each book a number for this order, and the [shelf](book-shelf.md#responsibilities) lists the books with higher numbers first.

- The pass over the file adds each book that has been read to `ReadingOrder`, with the number in its record.
  A listing of the books folder then reads no records, because `ReadingOrder` finds each file by a hash of its name and size.
- Two books have the same 32-bit hash about once in 4 billion pairs.
  The effect is only a wrong place in the list, because the row comes from the record with the book's own name.
- The open book is first even if the index has no memory or the card fails.
- If the card fails, the books whose records the pass did not read are among the books that have not been read.
- The library reads the order once, when the reader enters the library, and keeps the order until the reader leaves.
  All pages of the list therefore have the same order, even if the library writes to the index meanwhile.

The library cannot draw its first page before the whole pass.
On an X4, the pass takes about 0.2 seconds for 300 books (calculated).
Later pages need no pass.

### An EPUB replaced by another

Each record holds the size of its EPUB, and the time at which the file was last written.
The listing of the books folder reports both, so the index can compare them without reading the EPUB:

- **A different size** means a different book.
  The row ignores the record and shows "New", because the [saved place](place-file.md) does not apply to this EPUB and the book opens at its start.
- **The same size and a different time** most likely mean that someone copied the same file to the card again.
  The row keeps the percentage.

In both cases, the library reads the title again, and `Add()` overwrites the old record.
If the file is full, `Save()` may have given the record's position to the open book, and `Add()` then stores nothing.

The open book's record holds the size and the time from the book's bundle.
A computer that makes a bundle records the time in a different form from the card's, so the index uses the time from the listing if the sizes are equal.

If the viewer does not know how much of the open book has been read, the index keeps the percentage in the record, but only if the record is for an EPUB of the same size.

### A cover that other rules looked for

A firmware update can enable the package reader to find a cover in a book where it found none before ([Finding the cover](package.md#finding-the-cover)).
Each record therefore holds the version of the rules that looked for its cover (`epub::kCoverRules`).
If a record has no cover and a different version, `ReadStep()` marks the row as `changed`.
The library then reads the EPUB again, and `Add()` overwrites the record but keeps the book's progress.

After such an update, the library reads the EPUB of each book without a cover in its record once, when it first shows the book's row.
That includes books that have been opened, because `Save()` stores no cover.
If an earlier importer made such a book's bundle without finding the cover, [the row](library-cover.md#books-with-a-cover) takes the cover from the new record.
The library does not read the open book's EPUB, because the viewer has already made its bundle again under the current rules.

## If the card fails

If a read fails, `Save()` writes nothing, because it could otherwise write a second record for the same book.
A row without a record then shows the file name, and does not show "New".
After a failed read or write, the index begins a new pass for the next page.

If the file is lost, the library reads the titles again.
It shows each book as new until the reader opens the book and returns to the library.

## The file

The file is an array of records, each in its own 512-byte sector.
Each record is a slot (`core/slot_file.h`, [Storage](storage.md)), so a power loss during a write can damage only the record that the index is writing.

| Offset | Bytes | Content |
|---|---|---|
| 0 | 4 | `BNLB` |
| 4 | 2 | the version of the format, `kLibraryFormat` |
| 6 | 1 | the progress, in percent, or 255 if it is not known |
| 7 | 1 | 1 if the percentage is exact, 0 if it is an estimate |
| 8 | 4 | the book's number in the order of reading: a higher number is more recent, and 0 is a book that has never been opened |
| 12 | 1 | the length of the EPUB's file name |
| 13 | 1 | the length of the title |
| 14 | 1 | the length of the author |
| 15 | 1 | the version of the rules that looked for the cover, or 0 if the record does not state it |
| 16 | 248 | the EPUB's file name |
| 264 | 120 | the title |
| 384 | 64 | the author |
| 448 | 4 | the size of the EPUB, in bytes |
| 452 | 4 | the time of the EPUB's last change, as the card records it |
| 456 | 24 | the ZIP entry and the type of the cover's file, as [a bundle records them](bundle.md) |
| 480 | 2 | the cover's number among the book's pictures |
| 482 | 2 | the number of pictures in the book |
| 484 | 4 | the checksum of the EPUB's ZIP directory |
| 488 | 20 | zeros |
| 508 | 4 | a CRC-32 of the 508 bytes before it |

Numbers are little-endian.
The 32 bytes for the cover are zeros if the library can show no cover for the book.

If a record's checksum is wrong, or a length or the percentage is out of range, the index treats the position as free, and the next new record overwrites it.
The index finds a book by its file name, and ignores the case of ASCII letters, as the card does.
If two records name the same book, the index uses the first.

## Its limits

- **Memory**: about 8 KB while the library shows, from the part of the [reader workspace](import-memory.md#reader-workspace) in which the shelf checks a book's EPUB when it opens the book.
  Without a workspace, the index allocates this memory on the heap.
  If the memory is not free, the library shows only file names.
- **Heap**: two bytes for each tag, with space for `kMostAdded` more books.
  The order takes 8 bytes for each record, and at most 4 KB.
  Without the tags, each page costs a pass over the whole file, and `Add()` stores no new books.
- **Rows**: `kMostRows` on a page.
  The library shows only the file name for a row after those.
- **Books**: `kMostRecords`.
  If the file is full and the open book has no record, `Save()` overwrites the record of a book that has never been opened, or otherwise of the book read longest ago.
  `Add()` stores no new book in a full file, so the library reads the titles of further new books each time it shows them.
- **Order**: the last `ReadingOrder::kMostBooks` books read.
  The library lists books read before those by name, with the books that have not been read.
- **Texts**: the index cuts a title or the title of a part after 120 bytes, and an author after 64, at the end of a character.
  A row on an X4 has space for less than that.
- **Removed books**: a book that is removed from the card keeps its record, so its row is complete again if someone copies the book back.
- **Replaced books**: if another EPUB of the same name and size replaces a book, its row keeps the old percentage until the reader opens it.
  If the time is the same too, the row also keeps the old title.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='LibraryIndex.*:ReadingOrder.*'
```

`tests/unit/reader/library_index_test.cpp` reads and saves records on a simulated card, and checks the limits on reads, failures of the card, a full file, and replaced EPUBs.
`tests/unit/reader/reading_order_test.cpp` tests the order, and `tests/unit/reader/library_screen_test.cpp` and `tests/unit/reader/screen_switcher_test.cpp` test the index in the library.
The fuzz target `library_index` ([Fuzzing](fuzzing.md)) reads arbitrary bytes as the file, writes records into it, and reads it again.
