# The book shelf

The [screen switcher](screens.md) owns one `reader::BookShelf` (`books/book_shelf.h`) for the [book viewer](book-viewer.md).
It lists the EPUBs in the card's `/books` folder, opens the book that the viewer requests from its bundle, reports whether that book's bundle must be rebuilt, and keeps where each book was left.

## What it does

- **The books** are the EPUBs at the top of `/books` (files whose names end in `.epub`, in any case), in the order of their names, however many the folder holds.
  The order takes each capital letter of ASCII as the small one, so `apple.epub` comes before `Banana.epub` and `Zen.epub`.
  Names that differ in nothing but that case are in the order of their bytes, so that any two names have an order.
  Every other character is in the order of its UTF-8 bytes, so a name that begins with an accented letter comes after every name that begins with a plain one.
  The shelf keeps no list of them: it keeps the name of the book that is open, and the names that its last listing kept.
  With each of those names it keeps the size and the time of the file, which the listing reports, so that the [library's index](library-index.md#an-epub-replaced-by-another) can tell when another EPUB has taken a book's place.
  The library gives its listings an order in which the open book and the books read last come before the others ([The order of the books](library-index.md#the-order-of-the-books)), and names decide only among the others.
  A listing reads the whole folder and keeps a window of the books in its order (`BookShelf::Window`), whatever order the card lists its files in.
  The window starts before the first book, at a book's name, just after a book's name, or after the last book, and holds the last of the books before its start and the first of the books from there on, 48 at most (`kMostListed`).
  The [library](screens.md#the-library) lists the folder for each page of books whose names it has not kept, and the [screen switcher](screens.md#the-screen-switcher) lists it for the first book, and on a tour for the book after the open one.
  `BeginList()` discards what the last listing kept, and the first call to `ListStep()` opens the folder.
  Each call asks storage for at most one entry, even when the shelf skips that entry.
  The library and switcher call `ListTurn()` to examine up to 16 entries, including skipped names, with a 20 ms deadline checked between reads.
  A single storage call may run past the deadline.
  While the listing continues, `ListStep()` returns no status and `Listed()` stays empty.
  At the end of the folder the shelf closes the directory and returns `kOk`.
  It then reports the names it kept (`Listed()`), the place of the first of them among all the books (`ListedFirst()`), and how many books the folder holds (`Books()`).
  If the card is absent, the folder is missing, or a read fails, `ListStep()` returns the storage error and the shelf keeps no names.
  A read failure, a call to `CancelList()`, or destruction of the shelf closes an open directory and discards the incomplete listing.
  `ForgetListed()` frees the names, so that they leave no small blocks in the heap where an import needs large ones.
  The shelf skips any name that begins with a dot, such as the `._` files a Mac writes beside each file it copies to a card, every other file, and the folders in `/books`.
- **`FindBook()` finds a book by its EPUB's path**, such as the path of the last book that the [settings](settings.md) keep, without listing the folder.
  It returns the book's name if the path names an EPUB at the top of `/books` and the card holds a file there, and nothing for an empty path, a path elsewhere, a folder, or a hidden file.
- **A book's bundle** is in the reader's hidden folder, `/.biblionaut/bundles`, under a name that `BundleName()` (`books/card_paths.h`) makes from the EPUB's path: the start of the EPUB's name, cut to 64 bytes between two characters, a tilde, the CRC-32 of the path with A to Z in lower case, and `.bundle`.
  A card treats names that differ only in case as the same, so the checksum ignores case too, and two EPUBs of the same name in two folders have different bundles.
  A bundle's name is at most 80 bytes, so its path, and its place's, fit on the card whatever the EPUB's name.
  An EPUB whose own path is longer than the card accepts cannot be opened, and the viewer asks for a shorter name.
  The shelf does not list the bundle folder: a bundle whose EPUB has gone stays there, unlisted, until someone deletes it.
- **The shelf opens a book** by its EPUB's name, a step at a time ([The bundle](bundle.md)), after it closes the book that was open, if any.
  `Book()` is a number that changes only when the shelf opens another book than the last, so that the viewer can tell whether the page on the panel is of the open book.
  If the file cannot be opened, `BeginOpen()` returns why, and the viewer shows a note that the book cannot be opened and logs the reason.
  Once the book is open, the shelf reads the book's chapter count and language from its bundle, and treats a language that cannot be read as no language named.
- **The shelf reports that a book must be rebuilt** from its EPUB when the book's bundle cannot be used (`ToBeMade()`); the viewer rebuilds it with the book importer ([Books without a usable bundle](book-viewer.md#books-without-a-usable-bundle)).
  This applies to a book that has no bundle yet; to one whose bundle is of another version of the format, is damaged, or is not a bundle at all; to one whose bundle was not built from its EPUB as the EPUB is now; and to one whose bundle was built under other import rules than the importer's own.
  The shelf closes the bundle's file, so that the viewer can build the bundle there.
- **The shelf checks a book's bundle's tables** each time the book is chosen, once its bundle is open: it reads each of the four tables, at most one read of the card at a step, and compares it with the checksum that the header page records ([The bundle](bundle.md)).
  A bundle with a table that does not match is damaged, and the shelf logs which table it is.
  A table records, for example, where each chapter's file is in the EPUB and its checksum, and one changed bit there can have the importer record a chapter as cut short, for good.
  The tables of each book in `corpus/` fill one to three pages, so the check makes one to three reads.
  If the card fails to read a table, the shelf accepts the bundle as it is, logs the reason, and goes on to check the EPUB.
  When the shelf opens the bundle again after something else wrote to it, it does not check the tables again once it has found all four to match, since nothing writes to them once the bundle is made.
- **The shelf checks a book's EPUB** each time the book is chosen, once it has checked the bundle's tables.
  The EPUB must have the length the bundle records, and its ZIP directory must have the checksum the bundle records ([ZIP files](zip.md)); the shelf computes that checksum a step at a time.
  The shelf does not compare when the EPUB was last written, since a bundle built on a computer records the computer's time, and one built on a device records the card's.
  When the shelf opens the bundle again after something else wrote to it, it does not check the EPUB again.
  If the EPUB has been removed since the shelf listed the books, or does not open, or the card fails to read it, or the shelf cannot allocate the memory to compute its checksum, the shelf accepts the bundle as it is, and logs the reason.
  A card can fail one read and succeed at the next, and making the bundle again would lose every chapter imported into it.
  `EpubChecked()` reports whether the shelf has found the checksum to be the bundle's own since the book was chosen, so that the book importer need not compute it again for each chapter ([Importing a book](book-importer.md)).
- **The shelf compares the import rules that built the bundle** with the importer's own (`kImportTextRules` and `kImportVersion`, [Importing a chapter](chapter-import.md)) each time the book is chosen.
  It does so once it has found the EPUB with the length that the bundle records, and before it computes the EPUB's checksum.
  If either number differs, whether it is lower or higher, the bundle must be rebuilt, and the shelf logs the bundle's two numbers and the importer's.
  Otherwise a chapter that the bundle already has would stay as the other rules made it, and the importer would add the remaining chapters under its own rules.
  The shelf does not compute the EPUB's checksum for such a bundle, because the importer reads the EPUB to rebuild it.
  If the shelf cannot find the EPUB, the reader can still read the chapters that the bundle holds.
  The [shelf importer](shelf-importer.md) checks the same rules (`HasCurrentRules()`) before adding a chapter, in case the card finds the EPUB on a later try.
- **The shelf opens its bundle's file again for update, and keeps what it has read of the bundle** (`OpenFileAgain()`), so that the book importer can add a chapter to the bundle through the shelf's objects, and neither of them reads the bundle again.
  Afterward the shelf opens the file for reading again.
  If the file does not open, as when something else has it open, the shelf closes the bundle.
- **The shelf opens its bundle's file again after the card failed a call on it** (`MendFile()`), and keeps the bundle open and what it has read of it.
  Storage may refuse every later call on a file once a write to it has failed ([Storage](storage.md)), so whoever reads the bundle again after a failure calls this first: the viewer, when it looks for a page and when it shows the menu, and the shelf itself, after a failed check of the bundle's tables.
  It does nothing where no call has failed.
- **The shelf closes the book's bundle so that something else can write to it**, and opens it again afterward, a step at a time, and leaves the place it kept or read unchanged.
  It keeps the number of chapters too, also where it cannot open the bundle again, because the viewer's [note](book-notes.md) of a chapter states it.
  The viewer does this when an import into the bundle fails or is canceled partway, which can leave the bundle in the middle of a commit.
- **The shelf keeps where each book was left** on the card, in `/.biblionaut/places`, in a file for each book with its bundle's name ([Where a book was left](place-file.md)).
  It creates the folder, and the folders above it, when it first saves a place.
  The shelf reads the place as it opens the book.
  If the place was saved from the same EPUB as the bundle, and names a chapter that the bundle has, the shelf opens the book there and logs where, and whether the bundle was built under different text rules from those the place was saved under.
  Otherwise the shelf opens the book at its start, and if a place was saved but cannot be used, the shelf logs the reason.
  If the card fails to read the place, the shelf reads it once more.
  If that read fails too, the file may still hold a place, so the shelf does not save the page that the book opens at: it saves a place only once the reader turns to another page.
- **The shelf keeps the place of the page shown**, and saves it when the viewer requests it ([Where a book was left](book-viewer.md#where-a-book-was-left)), but only if it differs from the place already saved, or from the place the shelf read when it opened the book.
  The shelf logs that it saved the place and how long saving took, or why it could not save it.
  If saving fails, the shelf keeps the place, and writes it again when the viewer next requests a save, which it does before the device sleeps and before another book opens.
  The shelf recreates the folder before it tries again.
  It tries at most three times to save one place (`kMostPlaceTries`), so that a card that stores nothing costs no more than that, and then waits for the next place that it keeps.
  Opening another book discards a place that the shelf kept and has not saved, and the viewer saves that place before it opens another book.
- **The shelf reads and saves [reading statistics](reading-stats.md)** for the open book at the viewer's request.
  With a valid date it also reads and saves [daily reading](reading-stats.md#daily-reading) across books.
  The statistics, daily, and place files share their buffers, since only one file needs them at a time.

## Its limits

- The shelf occupies 10,472 bytes in the X4 firmware.
  Most of that is the two pages through which it reads a bundle's file and its records.
  The statistics files use 1,164 bytes within the shelf, including the space it shares with the place file.
  The shelf allocates the names that a listing keeps on the heap, 48 at most of 255 bytes at most each, with 8 bytes for each book's file, and frees them when `ForgetListed()` is called.
  During a listing the shelf can also keep one other spelling of the open book's name, to find the book after its name has changed only in case.
  The library requests at most 47 names, leaving room for that spelling within 48 names.
  It allocates two names of 255 bytes as it is made, for the open book and for the name where a listing's window starts, so that it never allocates them again.
  Checking a book's EPUB takes about 8 KB in the [reader workspace](import-memory.md) or on the heap when the workspace is unavailable.
  The shelf returns this memory as soon as the check finishes.
  At trace level 3 it logs `book: verified EPUB directory` when the checksum matches.
- The X4 firmware compiler emits 14,634 bytes of code and constants for `book_shelf.cpp` before linking.
- **Bad input**: a book can do nothing worse than fail to open.
  The shelf ignores unreadable places and saved records that belong to a different EPUB.

## Tests

Its unit tests write EPUBs, bundles, and other files onto a simulated card, and check:

- that the shelf lists the EPUBs in the order of their names, whatever the case of their `.epub`, and skips hidden files, other files, and folders;
- that the order takes no account of the case of ASCII's letters, that names that differ in nothing else are in the order of their bytes, and that windows of a folder of such names hold the books that a sorted list of them holds there;
- that in a folder of a thousand books, listed in either order, each of 200 windows, of each kind and of sizes past the most that a listing keeps, holds the books that a sorted list of them holds there, and never more than 48;
- that each listing finds the open book's place among the books, and none once its EPUB is gone;
- that names appear only after the last entry, another listing discards them, and destroying the shelf closes an unfinished listing;
- that a failed read before or after the first entry closes the directory, leaves no names, and allows a fresh listing;
- that the shelf finds a book by its path only where the card holds an EPUB there, at the top of the books folder, and finds it once the card is put back;
- that the shelf finds a book's bundle under the name made from the EPUB's path, and reports that the bundle needs to be built when there is none;
- that the shelf reports an EPUB whose path is too long for the card, and still opens the other books;
- that the shelf keeps the places of two books whose long names begin alike in two files, at paths that the card accepts;
- that the shelf reports a bundle of another version, and a file that is not a bundle, as needing to be rebuilt, and closes their files;
- that a bundle the book importer built opens with its EPUB;
- that the shelf reports the bundle as needing to be rebuilt when its EPUB has the same length but its files are in another order, has the same length but is not a ZIP file, or has another length;
- that the shelf accepts the bundle as it is when its EPUB has been removed since the shelf listed the books;
- that the shelf reports a bundle built under other text rules or another import version, lower or higher, as needing to be rebuilt, logs the numbers, and does not read the EPUB, and that it accepts such a bundle as it is when its EPUB has been removed;
- that the shelf reports a bundle as damaged, and logs which table, when the last byte of any one of its four tables has changed;
- that a card failing one read, at each read that opening a book makes in turn, never makes the shelf rebuild the bundle, and that when the read that failed was of the bundle's tables, the shelf still checks the EPUB and the book opens;
- that the shelf checks the bundle's tables and the EPUB once each time the book is chosen, and not when it opens the bundle again, and reports whether it has checked the EPUB, which it has not where the card failed a read of that check;
- that the shelf checks every table of a book chosen while it checks the tables of another, from the first;
- that the shelf opens its bundle's file again for update and for reading without reading the bundle again, and closes the bundle where the file does not open;
- that the shelf keeps the number of chapters where it cannot open the same book's bundle again, and has none for another book that it cannot open;
- that a book opens, the shelf reads its chapters and language, and another book opens after it, and that the book's number changes only then;
- that a file that is not a bundle does not open;
- that the shelf creates the folder of places, and the folder above it, to save a place;
- that the shelf keeps and saves a place once and does not save it again while it stays the same, and that a shelf at the next start reads it back and does not save it again either;
- that the shelf does not use a saved place in a chapter past the book's last;
- that the shelf reads a place again when the card fails to read it once, and, when the card keeps failing, saves no place for the first page kept and saves the place of the next;
- that the shelf saves a place at the next request where the card failed to store it, and gives it up after three tries;
- that the shelf discards a kept place when another book is opened;
- that the bundle of a book that the shelf opened can be read, whichever read the card failed as the book opened, and can be read again after a later failure once the shelf has opened the file again.

The book viewer's tests check when the viewer saves a place, and that the book opens where it was left ([The book viewer](book-viewer.md#tests)).
