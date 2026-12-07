# The book viewer's books

`reader::BookShelf` (`reader/book_shelf.h`) holds the [book viewer](book-viewer.md)'s books.
It lists the bundles in the card's `/pages` folder and the EPUBs there that have no bundle, opens the book the viewer asks for, reports whether that book's bundle must be rebuilt, and keeps where each book was left.

## What it does

- **The books** are the files in the folder, in the order of their names, 64 at most.
  The shelf skips any name that begins with a dot, such as the `._` files a Mac writes beside each file it copies to a card.
  An EPUB (a file whose name ends in `.epub`, in any case) is the same book as a bundle beside it whose name, without `.bundle` if it ends in that, is the EPUB's name without `.epub`, ignoring case.
  The shelf does not list such an EPUB separately.
  The shelf lists an EPUB with no bundle beside it as the bundle it is to have: its name with `.bundle` in place of `.epub`.
- **The shelf opens a book** a step at a time ([The file a book is imported into](bundle.md)), after closing whatever book was open.
  If the file cannot be opened, `BeginOpen()` returns why, and the viewer shows a note that the book cannot be opened and logs the reason.
  Once the book is open, the shelf reads its count of chapters and its own language from its bundle, and treats a language that cannot be read as no language named.
- **The shelf reports that a book must be rebuilt** from its EPUB when the book's bundle cannot be used (`ToBeMade()`); the viewer rebuilds it with the book importer ([Books that have no bundle it can use](book-viewer.md#books-that-have-no-bundle-it-can-use)).
  This applies to a book listed for an EPUB with no bundle; to one whose bundle is of another version of the format, is damaged, or is not a bundle at all; and to one whose bundle is not of the EPUB beside it.
  The shelf closes the bundle's file, so that the viewer can build the bundle there.
- **The shelf checks the EPUB beside a bundle** each time the book is chosen, once its bundle is open.
  The EPUB must have the length the bundle records, and its ZIP directory must have the checksum the bundle records ([ZIP files](zip.md)); the shelf computes that checksum a step at a time.
  The shelf does not compare when the EPUB was last written, since a bundle built on a computer records the computer's time, and one built on a device records the card's.
  When the shelf opens the bundle again after something else wrote to it, it does not check the EPUB again.
  If the EPUB does not open, or the shelf cannot allocate the memory to compute its checksum, the shelf accepts the bundle as it is, and logs the reason.
- **The shelf closes the book's bundle so that something else can write to it**, and opens it again afterward, a step at a time, leaving the place it kept or read unchanged.
  The viewer does this while it imports a chapter into the bundle.
- **The shelf keeps where each book was left** on the card, in the `.places` folder inside `/pages`, in a file for each book with the bundle's name ([Where a book was left](place-file.md)).
  The name `.places` begins with a dot, so the shelf does not list it as a book.
  The shelf reads the place as it opens the book.
  If the place is of the same EPUB as the bundle, and of a chapter the bundle has, the book opens there, and the shelf logs a line that says where, and whether the bundle was built under other text rules than the place was.
  Otherwise the book opens at its start, and if a place was saved but cannot be used, the shelf logs the reason.
- **The shelf keeps the place of the page shown**, and saves it when the viewer asks ([Where a book was left](book-viewer.md#where-a-book-was-left)), but only if it differs from the place already saved, or read when the book was opened.
  The shelf logs a line that says it saved the place and how long saving took, or why it could not save it.
  If saving fails, the shelf creates the folder again before it tries to save the next place it keeps.
  Opening another book discards a place that the shelf kept and has not saved, and the viewer saves that place before it opens another book.

## Its limits

- **Memory**: the shelf is about 10 KB on the device, and is part of the viewer.
  Most of that is the two pages through which it reads a bundle's file and its records, and about 0.6 KB is the buffer through which it reads and saves the file of a book's place.
  The names of the books, and of the EPUBs beside them, are allocated on the heap: a name of 255 bytes at most for each of 64 books at most.
  Checking the EPUB beside a bundle allocates about 8 KB from the heap, which the shelf frees once the check is done.
- **Flash**: about 15 KB, as compiled for the device, and about 1 KB for the file of a book's place.
- **What a book can do to it**: nothing worse than failing to open.
  The shelf does not open a file that is not a bundle, and it ignores a place that cannot be read or that is not one of the book's.

## Checked

Its unit tests write bundles and files onto a simulated card, and check:

- that the books are listed in the order of their names, with hidden files, the folder of places and another folder skipped, and EPUBs beside bundles not listed separately;
- that an EPUB with no bundle is listed as the bundle it is to have, in any case, and reported as needing to be built when it is opened;
- that no more than 64 books are listed, bundles and EPUBs together;
- that a bundle of another version, and a file that is not a bundle, are reported as needing to be rebuilt, with their files closed;
- that a bundle the book importer built opens with its EPUB beside it;
- that the bundle is reported as needing to be rebuilt when the EPUB beside it has the same length but its files are in another order, has the same length but is not a ZIP file, or has another length;
- that the bundle is accepted as it is when no EPUB is beside it;
- that the shelf checks the EPUB once each time the book is chosen, and not when it opens the bundle again;
- that a book opens, its chapters and language are read, and another book opens after it;
- that a file that is not a bundle does not open;
- that a place is kept and saved once, not saved again while it stays the same, and read back by a shelf at the next start, which does not save it again either;
- that a saved place in a chapter past the book's last is not used;
- that a kept place is discarded when another book is opened.

The book viewer's tests check when the viewer saves a place, and that the book opens where it was left ([A book on the panel](book-viewer.md#checked)).
