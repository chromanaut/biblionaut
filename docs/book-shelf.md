# The book shelf

`reader::BookShelf` (`reader/book_shelf.h`) holds the [book viewer](book-viewer.md)'s books.
It lists the bundles in the card's `/pages` folder and the EPUBs there that have no bundle, opens the book that the viewer requests, reports whether that book's bundle must be rebuilt, and keeps where each book was left.

## What it does

- **The books** are the files in the folder, in the order of their names, 64 at most.
  If the folder holds more, the shelf lists the first 64 in that order, whatever order the card lists its files in, and logs that it left some out.
  The shelf skips any name that begins with a dot, such as the `._` files a Mac writes beside each file it copies to a card.
  An EPUB (a file whose name ends in `.epub`, in any case) and a bundle beside it are the same book when the bundle's name, without `.bundle` if it ends in that, matches the EPUB's name without `.epub`, ignoring case.
  The shelf does not list such an EPUB separately.
  The shelf lists an EPUB with no bundle beside it as the bundle it is to have: its name with `.bundle` in place of `.epub`.
- **The shelf opens a book** a step at a time ([The bundle](bundle.md)), after it closes the book that was open, if any.
  If the file cannot be opened, `BeginOpen()` returns why, and the viewer shows a note that the book cannot be opened and logs the reason.
  Once the book is open, the shelf reads the book's chapter count and language from its bundle, and treats a language that cannot be read as no language named.
- **The shelf reports that a book must be rebuilt** from its EPUB when the book's bundle cannot be used (`ToBeMade()`); the viewer rebuilds it with the book importer ([Books without a usable bundle](book-viewer.md#books-without-a-usable-bundle)).
  This applies to a book listed for an EPUB with no bundle; to one whose bundle is of another version of the format, is damaged, or is not a bundle at all; and to one whose bundle was not built from the EPUB beside it.
  The shelf closes the bundle's file, so that the viewer can build the bundle there.
- **The shelf checks the EPUB beside a bundle** each time the book is chosen, once its bundle is open.
  The EPUB must have the length the bundle records, and its ZIP directory must have the checksum the bundle records ([ZIP files](zip.md)); the shelf computes that checksum a step at a time.
  The shelf does not compare when the EPUB was last written, since a bundle built on a computer records the computer's time, and one built on a device records the card's.
  When the shelf opens the bundle again after something else wrote to it, it does not check the EPUB again.
  If the EPUB does not open, or the shelf cannot allocate the memory to compute its checksum, the shelf accepts the bundle as it is, and logs the reason.
- **The shelf closes the book's bundle so that something else can write to it**, and opens it again afterward, a step at a time, and leaves the place it kept or read unchanged.
  The viewer does this while it imports a chapter into the bundle.
- **The shelf keeps where each book was left** on the card, in the `.places` folder inside `/pages`, in a file for each book with the bundle's name ([Where a book was left](place-file.md)).
  A path on the card holds at most 255 bytes, so a bundle's name of more than 240 bytes does not fit in that folder.
  The place file of such a book is named with the beginning of the bundle's name, cut between two characters, then a tilde and the CRC-32 of the whole name in eight hexadecimal digits.
  The name `.places` begins with a dot, so the shelf does not list it as a book.
  The shelf reads the place as it opens the book.
  If the place was saved from the same EPUB as the bundle, and names a chapter that the bundle has, the shelf opens the book there and logs where, and whether the bundle was built under different text rules from those the place was saved under.
  Otherwise the shelf opens the book at its start, and if a place was saved but cannot be used, the shelf logs the reason.
  If the card fails to read the place, the shelf reads it once more.
  If that read fails too, the file may still hold a place, so the shelf does not save the page that the book opens at: it saves a place only once the reader turns to another page.
- **The shelf keeps the place of the page shown**, and saves it when the viewer requests it ([Where a book was left](book-viewer.md#where-a-book-was-left)), but only if it differs from the place already saved, or from the place the shelf read when it opened the book.
  The shelf logs that it saved the place and how long saving took, or why it could not save it.
  If saving fails, the shelf recreates the folder before it tries to save the next place it keeps.
  Opening another book discards a place that the shelf kept and has not saved, and the viewer saves that place before it opens another book.

## Its limits

- **Memory**: the shelf occupies about 10 KB on the device, as part of the viewer.
  Most of that is the two pages through which it reads a bundle's file and its records, and about 0.6 KB is the buffer through which it reads and saves the file of a book's place.
  The shelf allocates the names of the books, and of the EPUBs beside them, on the heap: a name of 255 bytes at most for each of 64 books at most.
  Checking the EPUB beside a bundle allocates about 8 KB from the heap, which the shelf frees once the check is done.
- **Flash**: about 15 KB, as compiled for the device, and about 1 KB for the file of a book's place.
- **Bad input**: a book can do nothing worse than fail to open.
  The shelf does not open a file that is not a bundle, and it ignores a place that cannot be read or that is not one of the book's.

## Tests

Its unit tests write bundles and files onto a simulated card, and check:

- that the shelf lists the books in the order of their names, skips hidden files, the folder of places and another folder, and does not list EPUBs beside bundles separately;
- that the shelf lists an EPUB with no bundle as the bundle it is to have, whatever the case of its `.epub`, and reports that the bundle needs to be built when the book is opened;
- that the shelf lists no more than 64 books, bundles and EPUBs together, and that they are the first 64 by name whatever order the folder lists its files in, each with the EPUB beside it, even where an EPUB's own name sorts elsewhere than its bundle's (`a.c.epub` comes before `a.epub`, but `a.bundle` before `a.c.bundle`);
- that the shelf reports a bundle of another version, and a file that is not a bundle, as needing to be rebuilt, and closes their files;
- that a bundle the book importer built opens with its EPUB beside it;
- that the shelf reports the bundle as needing to be rebuilt when the EPUB beside it has the same length but its files are in another order, has the same length but is not a ZIP file, or has another length;
- that the shelf accepts the bundle as it is when no EPUB is beside it;
- that the shelf checks the EPUB once each time the book is chosen, and not when it opens the bundle again;
- that a book opens, the shelf reads its chapters and language, and another book opens after it;
- that a file that is not a bundle does not open;
- that the shelf keeps and saves a place once and does not save it again while it stays the same, and that a shelf at the next start reads it back and does not save it again either;
- that the shelf does not use a saved place in a chapter past the book's last;
- that the shelf reads a place again when the card fails to read it once, and, when the card keeps failing, saves no place for the first page kept and saves the place of the next;
- that the shelf discards a kept place when another book is opened.

The book viewer's tests check when the viewer saves a place, and that the book opens where it was left ([The book viewer](book-viewer.md#tests)).
