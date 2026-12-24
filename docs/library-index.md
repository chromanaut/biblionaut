# The library's index

`reader::LibraryIndex` (`reader/library_index.h`) keeps what the [library](screens.md#the-library) shows of each book: its title, its author and how much of it has been read.
It keeps them in one file on the card, `/.biblionaut/library`, so that the library can fill a page of rows without opening each book's own files.
A book has a record once it has been opened and the reader has gone back to the library.
Until then the library knows only the name of the book's file.

## When it is read and written

**A page turn writes nothing here.**
Only the open book's progress can change between two visits to the library.
So as the library enters, the shell passes it the open book (`SetOpen()`): the title and the author from the book's bundle, and the [percentage](book-progress.md) of the page that the panel shows.

- The open book's row shows what the shell passed, so it does not wait for the card.
- The shell first opens the bundle's file again if the card failed a call on it (`BookShelf::MendFile()`), because storage may refuse every later call on that file ([Storage](storage.md)).
- `BeginRead()` and `ReadStep()` read the whole file once for each page of rows, eight records in each step, and fill in the rows whose books have a record.
  The same pass finds the place of the open book's record.
- `Save()` writes that record and syncs, once the library has drawn its page and the panel is refreshing.
  It writes nothing where the record already holds the same and is the one saved last.
- Where the viewer did not know how much had been read, the row and the record keep the percentage in the file.
- Where the card fails to read the file, the index saves nothing, because it might write a second record of the same book.
  The library then calls no book new: a row without a record has only the file name.

If the device loses power before the reader goes back to the library, the index keeps the older percentage until the next visit.
The book itself still opens where it was left, because the [place file](place-file.md) is separate.

## The file

The file is a run of records of 512 bytes, each in a sector of its own.
Each is a slot (`core/slot_file.h`, [Storage](storage.md)), so a power loss while one is written loses that record and no other.

| Offset | Bytes | What |
|---|---|---|
| 0 | 4 | `BNLB` |
| 4 | 2 | the version of the format, 1 |
| 6 | 1 | how much has been read, in percent, or 255 where that is not known |
| 7 | 1 | 1 where the percentage is exact, 0 where it is an estimate |
| 8 | 4 | how recently the book was read: a later number is more recent |
| 12 | 1 | the length of the EPUB's file name |
| 13 | 1 | the length of the title |
| 14 | 1 | the length of the author |
| 15 | 1 | zero |
| 16 | 248 | the EPUB's file name |
| 264 | 120 | the title |
| 384 | 64 | the author |
| 448 | 60 | zeros |
| 508 | 4 | a CRC-32 of the 508 bytes before it |

Numbers are little-endian.
A record that is not whole, or that holds a length or a percentage out of range, is a free place, and the next new book takes it.
The index finds a book by its file name, and takes no account of the case of ASCII letters, as the card does not.
Where two records name one book, it uses the first.

Everything in the file except how recently each book was read can be made again: opening a book and going back to the library writes its record.

## Its limits

- **Memory**: about 8 KB while the library shows, borrowed from the part of the [reader workspace](import-memory.md#reader-workspace) that otherwise checks a book's EPUB as it opens.
  A device with PSRAM allocates it on the heap.
  Without the memory, the library shows only the names of the files.
- **Rows**: 16 on a page.
  The library shows only the file name of a book past the sixteenth.
- **Books**: 4,096.
  A new book then takes the record of the one read longest ago.
- **Texts**: a title of more than 120 bytes and an author of more than 64 are cut at a character, which is longer than a row has room for on an X4.
- **A book removed from the card keeps its record**, so its row is complete again if it is put back.
- **An EPUB replaced by another of the same name** shows the old title and percentage until it is opened.

## Tests

`tests/unit/reader/library_index_test.cpp` reads and saves records on a simulated card.
It checks that a book keeps one record however often it is left, that a visit which changes nothing writes nothing, and that a damaged record goes to the next new book.
It checks the bound on each step's reads, that a failed read saves nothing, and that the index returns its memory to the workspace.
`tests/unit/reader/library_screen_test.cpp` checks what the rows show, and that the library saves the open book's record before it sleeps.
The fuzz target `library_index` ([Fuzzing](fuzzing.md)) reads arbitrary bytes as the file, saves a record into it and reads it again.
