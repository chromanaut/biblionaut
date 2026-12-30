# The library's index

`reader::LibraryIndex` (`books/library_index.h`) keeps what the [library](screens.md#the-library) shows of each book: its title, its author, and how much of it has been read.
It keeps them in one file on the card, `/.biblionaut/library`, so that the library can fill a page of rows without opening each book's own files.
A book has a record once the library has shown it.
The first time, the library reads the title and the author of a book that has never been opened from its EPUB, and finds its cover there ([The title of a book that has not been opened](title-reader.md)).

## When it is read and written

**A page turn writes nothing here.**
Only the open book's progress can change between two visits to the library.
So as the library enters, the screen switcher passes it the open book (`SetOpen()`): the title and the author from the book's bundle, and the [percentage](book-progress.md) of the page that the panel shows.

- The open book's row shows what the switcher passed, so it does not wait for the card.
- The switcher also passes the title of the part of the book that the reader is in, such as a chapter, which the index keeps for the row (`OpenPart()`) and does not write to the file.
- The switcher first opens the bundle's file again if the card failed a call on it (`BookShelf::MendFile()`), because storage may refuse every later call on that file ([Storage](storage.md)).
- `BeginOrder()` and `ReadStep()` then make one pass over the file, eight records in each step, before the library lists the books.
  The pass tells the library when each book was read ([The order of the books](#the-order-of-the-books)).
  It also finds the place of the open book's record and a free place for a new one, and keeps a number of 16 bits for the name in each record.
- `BeginRead()` and `ReadStep()` fill in the rows of a page.
  `RowsKnown()` returns true once every row of the page has its record, and the library then draws the page.
- For each page, the index reads only the records whose numbers match the page's books, one sector for each.
  Each step checks at most 128 of the saved numbers against the page (`LibraryIndex::kTagsPerStep`).
  If none matches and more remain, the next step continues where it stopped, without reading the card in between.
  So a page costs about as many reads as it has rows, however many books the index holds.
  A match can be another book's, because about one name in 65,535 has any given number; the index compares the name in the record, so that costs a read and nothing else.
- `Save()` writes the open book's record and syncs, once the library has drawn its page.
  It writes nothing where the record already holds the same and is the one saved last.
- `Add()` shows the title of a book that has never been opened in its row, and writes its record.
  The number that says how recently the book was read is 0 there, and the row shows "New" until the book is opened.
  The library sets aside a turn for each such update, so the loop can follow the panel and handle input before and after it.
  The open, write, sync and close stay together on the application task.
  A title abandoned before the write can be read again on the next visit.
  Where another EPUB has taken the book's place ([below](#an-epub-replaced-by-another)), the new title replaces the record.
  `MayHold()` tells the library, from the 16-bit numbers alone, which of the other books it listed have no record yet.
- `Add()` also stores where the book's cover is in the EPUB, and the row then says that the book has one (`BookRow::cover`).
  `ReadCover()` reads that part of the record again when the library makes the [cover](library-cover.md), which costs one read for each book, so that the index does not have to hold it for every row.
  A book that has been opened needs none, because its bundle records the cover, so `Save()` leaves that part empty.
  Only where the library reads the title of such a book again does its record have the cover, until the reader next leaves the book.
- Where the viewer did not know how much had been read, the row and the record keep the percentage in the file.
- Where the card fails to read the file, the index saves nothing, because it might write a second record of the same book.
  The library then calls no book new: a row without a record has only the file name.
- After a read or a write that fails, the index reads the file from its start again for the next page.

### The order of the books

The library lists the open book first, then the books that have been read, the one read last first, and then the others by their names.
`reader::ReadingOrder` (`books/reading_order.h`) gives each book its number in that order, and the [shelf](book-shelf.md#what-it-does) lists the books with higher numbers first.

- The pass over the file adds each book that has been read to the order, with the number in its record.
  A listing of the books folder then needs no record: it looks each file up by a hash of its name and its size.
- The hash has 32 bits, so the order takes one book for another about once in 4 billion pairs of books.
  Such a book is only in the wrong place in the list, because its row comes from the record of its own name.
- An EPUB of another size than the record's is another book ([below](#an-epub-replaced-by-another)), and so is among the books that have not been read.
- The open book is first whatever its record holds, also where the index has no memory or the card fails.
  Where the card fails, the books whose records the pass has not read are among the others, by name.
- The library fills in the order once, as it enters, and keeps it until it ends.
  So every page of the list is of the same order, whatever the library writes to the index in between.

A first page costs the whole pass before it is drawn, and then a read of one sector for each row but the open book's.
On an X4, that is about 65 ms for an index of 100 books and 0.2 s for one of 300, at about 5 ms for a read of eight records (calculated).
Later pages need no pass.

### An EPUB replaced by another

Each record keeps the size of the EPUB that it was written from, and when that file was last written.
The listing of the books folder reports both for each book, so the index compares them without another read of the card, as it finds the records of a page's rows:

- **Another size** is another book.
  Its row shows nothing of the record, and "New", because it opens at its start: a place that was saved in an EPUB of another size does not apply to it ([Where a book was left](place-file.md)).
- **The same size and another time** is most likely the same file, copied to the card again.
  Its row keeps the percentage.

The library reads the title again in both cases, and `Add()` writes the new record over the old one.
In a full file, the open book can have taken that place first, and the index then does not store the title.

The open book's record names the EPUB that its bundle was built from.
A bundle made on a computer records the computer's time of the file, so the index uses the listing's time where the size is the same.
Where the viewer did not know how much had been read, the index keeps the percentage in the file only if that is of an EPUB of the same size.

### A cover that other rules looked for

A firmware update can make the package reader find a cover in a book where it found none ([Which file is the cover](package.md#which-file-is-the-cover)).
So each record keeps the version of the rules that looked for the book's cover (`epub::kCoverRules`).
Where a record has no cover and its version is not the firmware's, `ReadStep()` marks the row as `changed`, as it does for an EPUB copied again.
The row keeps its title, its percentage and whether it is new, the library reads the EPUB once more, and `Add()` writes the new record over the old one.

- After an update that raises the version, that costs one reading of an EPUB for each book without a cover in its record, when the page with its row first shows.
  A reading takes about 50 ms on an X4 (calculated, as for [new titles](screens.md#titles-of-new-books)).
- A new book whose record has a cover keeps it, and the library does not read its EPUB.
- A book that has been opened has no cover in its record, so the library reads its EPUB too.
  Its bundle can be one that an earlier importer made, which stays without the cover until the reader opens the book, and [its row](library-cover.md#which-books-have-one) then takes the cover from the record.
- The open book's EPUB is not read, because the viewer has made its bundle again if its import rules were others.

If the device loses power before the reader goes back to the library, the index keeps the older percentage until the next visit.
The book itself still opens where it was left, because the [place file](place-file.md) is separate.

## The file

The file is a run of records of 512 bytes, each in a sector of its own.
Each is a slot (`core/slot_file.h`, [Storage](storage.md)), so a power loss while one is written loses that record and no other.

| Offset | Bytes | What |
|---|---|---|
| 0 | 4 | `BNLB` |
| 4 | 2 | the version of the format, 3 |
| 6 | 1 | how much has been read, in percent, or 255 where that is not known |
| 7 | 1 | 1 where the percentage is exact, 0 where it is an estimate |
| 8 | 4 | how recently the book was read: a later number is more recent, and 0 is a book never opened |
| 12 | 1 | the length of the EPUB's file name |
| 13 | 1 | the length of the title |
| 14 | 1 | the length of the author |
| 15 | 1 | the version of the rules that looked for the cover, or 0 where the record does not say |
| 16 | 248 | the EPUB's file name |
| 264 | 120 | the title |
| 384 | 64 | the author |
| 448 | 4 | the size of the EPUB, in bytes |
| 452 | 4 | when the EPUB was last written, as the card records it |
| 456 | 24 | the cover that the library found: where its file is in the EPUB, as [a bundle records it](bundle.md) |
| 480 | 2 | the cover's number among the book's pictures |
| 482 | 2 | how many pictures the book has |
| 484 | 4 | the checksum of the EPUB's ZIP directory |
| 488 | 20 | zeros |
| 508 | 4 | a CRC-32 of the 508 bytes before it |

Numbers are little-endian.
A record that is not whole, or that holds a length or a percentage out of range, is a free place, and the next new book takes it.
The 32 bytes for the cover are zeros where the book has none that a row can show, and the index ignores them where they name no JPEG, PNG, or GIF file of the EPUB.
The index finds a book by its file name, and takes no account of the case of ASCII letters, as the card does not.
Where two records name one book, it uses the first.

If the file is lost, the library reads the titles again, and shows each book as new until it is opened and left for the library once more.

## Its limits

- **Memory**: about 8 KB while the library shows, borrowed from the part of the [reader workspace](import-memory.md#reader-workspace) that otherwise checks a book's EPUB as it opens.
  A device with PSRAM allocates it on the heap.
  Without the memory, the library shows only the names of the files.
  The 16-bit numbers are on the heap: two bytes for each record, and for 512 more books that a visit may add.
  Without them, each page costs a pass over the whole file, and the index adds no book that has not been opened.
  The order is there too: 8 bytes for each record, and 4 KB at most.
- **Rows**: 16 on a page.
  The library shows only the file name of a book past the sixteenth.
- **Books**: 4,096.
  A book that is opened then takes the record of one that never was, or else of the one read longest ago.
  `Add()` adds no more, so the library reads the titles of other new books again each time it shows them.
- **Order**: the 512 books read last (`ReadingOrder::kMostBooks`).
  The library lists the books read before those with the others, by name.
- **Texts**: a title, or the title of a part, of more than 120 bytes and an author of more than 64 are cut at a character, which is longer than a row has room for on an X4.
- **A book removed from the card keeps its record**, so its row is complete again if it is put back.
- **An EPUB replaced by another of the same name and the same size** keeps the old percentage until it is opened.
  If it also has the same time, it keeps the old title too.

## Tests

`tests/unit/reader/library_index_test.cpp` reads and saves records on a simulated card.
It checks that a book keeps one record however often it is left, that a visit which changes nothing writes nothing, and that a damaged record goes to the next new book.
It checks the bound on each step's reads, that a later page reads one sector for each of its books, that a failed read saves nothing, and that the index returns its memory to the workspace.
It checks that a book never opened keeps its title and stays new until it is opened, that its row shows the title even where the card fails to store it, and that a full file gives up such books first.
It checks that an EPUB of another size becomes a new book in the old one's record, that one copied again keeps its progress, that neither shows the percentage of an EPUB that it replaced, and that the open book's record is never lost to a changed one.
It checks that a new book's record keeps its cover until the book is opened or its EPUB is replaced, that reading it back costs one read, and that a row has none where the card failed to store it.
It checks that a record without a cover from other rules has its EPUB read once more, that the book keeps its progress and its place in the file, and that a record with a cover and the open book's are left alone.
It checks that a pass tells the order when each book was read, and that the rows and the records written after that leave the order as it is.
It checks that the index keeps the title of the open book's part until it forgets the book, cut at a character where it is too long.
`tests/unit/reader/reading_order_test.cpp` checks the numbers that the order gives: the open book's, those of books that another EPUB has replaced, and which books it keeps where there are more than it has room for.
`tests/unit/reader/library_screen_test.cpp` checks what the rows show, that the library reads the title of a replaced EPUB once, and that it saves the open book's record before it sleeps.
It also checks how many reads come before the first drawing.
`tests/unit/reader/screen_switcher_test.cpp` checks that the library opens no EPUB again whose file has not changed.
The fuzz target `library_index` ([Fuzzing](fuzzing.md)) reads arbitrary bytes as the file, writes records into it, reads it again, and checks the order that it gives.
