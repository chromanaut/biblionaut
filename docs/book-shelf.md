# The book shelf

`BookShelf` (`books/book_shelf.h`) manages the books on the card.
It lists them, opens the bundle of one of them, and saves the place at which the reader left each book.
The [screen switcher](screens.md) owns the only shelf, and the [library](screens.md#the-library) and the [book viewer](book-viewer.md) share it.

A book consists of two files on the card: the EPUB in `/books`, and the [bundle](bundle.md) that the importer made from it in `/.biblionaut/bundles`.
The shelf opens the bundle, and checks whether it still belongs to the EPUB.
If not, the viewer makes the bundle again with the [shelf importer](shelf-importer.md).

## Responsibilities

### Listing the books

The books are the files at the top of `/books` whose names end in `.epub`, in any case.
The shelf skips folders and every name that begins with a dot, such as the `._` files that a Mac writes to a card.

The folder can hold thousands of books, whose names would not fit in the memory of an X4.
So each listing reads the whole folder, but keeps only a *window* of at most `kMostListed` books (`BookShelf::Window`).
The caller chooses a position in the order of the books: the start, the end, or a book.
The window holds the books nearest to that position, before and after it.
The library lists the folder again for each page of books whose names it does not have.

The shelf orders the books by name, and ignores the case of ASCII letters.
If two names differ only in case, the shelf compares their bytes, so every two names have an order.
It compares all other characters by their UTF-8 bytes, so a name that begins with an accented letter comes after every name that begins with an unaccented letter.
The library passes a `ReadingOrder`, which puts the open book first, and then the most recently read books ([The order of the books](library-index.md#the-order-of-the-books)).

`BeginList()` starts a listing, and each `ListStep()` reads one entry of the folder.
`ListTurn()` reads up to 16 entries per turn, including names it skips.
It [yields between reads](architecture.md#time-budgets) when input arrives or time runs out.
After the last entry, `Listed()` returns the books of the window, with the size and the modification time of each EPUB.
The [library's index](library-index.md#an-epub-replaced-by-another) uses both to detect that another EPUB has replaced a book.
`FirstRead()` returns the order number of the first of all the books, which shows whether the list begins with the open book, even if the window does not contain it.
If the card fails a read, the listing ends with the storage error and keeps no books.

`FindBook()` finds one book by the path of its EPUB, without a listing.
The switcher uses it at startup to open the last book from the [settings](settings.md).

Call `ForgetListed()` before an import, because the names are small blocks that fragment the heap, and an import needs large blocks.

### Naming a bundle

`BundleName()` (`books/card_paths.h`) makes the name of a bundle from the path of its EPUB: `/books/Dune.epub` becomes `Dune~xxxxxxxx.bundle`.
The digits are the CRC-32 of the path in lower case, because a card treats names that differ only in case as the same name.
The function shortens a long name, so the path of the bundle is never too long for the card.
If the path of the EPUB itself is too long for the card (`NameTooLong()`), the viewer asks the reader to give the file a shorter name.

If someone renames or removes an EPUB, its bundle stays on the card, and the shelf does not use it.

### Opening a book

`BeginOpen()` starts to open a book, and each `OpenStep()` does a small part of the work:

1. The shelf opens the bundle, which checks the bundle's header and its chapter records.
2. It compares each of the bundle's tables with its checksum.
   One wrong bit in a table could make the importer record a chapter as cut short, and the bundle would keep that record.
3. It compares the length of the EPUB with the length that the bundle records.
4. It compares the import rules under which the importer made the bundle (`kImportTextRules`, `kImportVersion`) with the rules of this firmware.
   Otherwise one bundle could hold chapters imported under different rules.
5. It locates the [ZIP directory](zip.md), then computes its checksum in separate steps and compares it with the bundle's value.
   It does not compare the time of the EPUB, because a bundle made on a computer records the computer's time.

If the bundle is missing, has another version of the format, or does not pass a check, the shelf closes the bundle, and `ToBeMade()` returns why the viewer has to make the bundle again.

If the card fails a read in step 1, the book does not open, but the viewer does not make the bundle again.

**If the shelf cannot complete a later check, it accepts the bundle.**
A check is incomplete if the card fails a read, the EPUB is missing, or the shelf cannot allocate the memory for the checksum.
The bundle is probably correct, and making it again would lose every chapter imported into it.
A reader can therefore read the imported chapters of a book whose EPUB is gone, even under other import rules.
The importer must not add chapters to a bundle made under other rules, so the shelf importer calls `HasCurrentRules()` first.

The shelf does not repeat a check that has succeeded until the next `BeginOpen()`.
`EpubChecked()` returns whether the check of the EPUB's checksum has succeeded, and lets the importer skip the same check ([Adding chapters to an existing bundle](book-importer.md#adding-chapters-to-an-existing-bundle)).

### Sharing the bundle with the importer

The importer adds chapters to the bundle through the shelf's own objects, so neither the shelf nor the importer has to read the bundle again.
`OpenFileAgain()` opens the file for update, and afterward for reading, and the bundle stays open.

If an import fails or stops during a commit, the bundle's records in memory may be wrong.
The caller then calls `CloseBundle()` and `BeginReopen()`, and steps the shelf as after `BeginOpen()`.
The shelf keeps the place and the number of chapters in the meantime, because the viewer's [note](book-notes.md) of a chapter shows the number.

After the card fails a call on a file, storage may refuse every later call on that file ([Storage](storage.md)).
Before the viewer tries again, it calls `MendFile()`, which opens the file again if a call has failed.

### Keeping the place

The shelf saves one place for each book, in a file in `/.biblionaut/places` with the name of the book's bundle ([Saved places](place-file.md)).

`ReadPlace()` reads it when a book opens.
The book opens at its start if the place belongs to another EPUB or to a chapter that the bundle does not have.
The book also opens at its start if the card fails two reads of the file.
The file may still hold a good place in that case, so the shelf does not overwrite it until the reader turns to another page.

`KeepPlace()` records the place of the page shown in memory, and `SavePlace()` writes it if it differs from the saved place.
The viewer decides when to save ([Saving the place](book-viewer.md#saving-the-place)).
After a failed write, the shelf tries again at the next `SavePlace()`, and makes at most `kMostPlaceTries` attempts for one place.
Opening another book discards a place that is not saved, so the viewer saves it first.

The shelf also reads and writes the [reading statistics](reading-stats.md).
Places and statistics share one buffer, because the shelf uses only one of the two files at a time.

## Memory

The shelf occupies about 10 KB, mostly the two pages through which it reads a bundle.
It allocates the names of a listing on the heap.
While it computes the checksum of an EPUB's directory, it needs about 8 KB more.
It allocates them in the [reader workspace](import-memory.md) if the device has one, and otherwise on the heap.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='BookShelf.*:CardPaths.*:BundleName.*:PicturesPath.*'
```

`tests/unit/reader/book_shelf_test.cpp` uses a simulated card with real EPUBs and bundles.
It compares each kind of window with a sorted list of a thousand books, changes a byte in each table of a bundle, and fails each read of the card that opening a book makes.
