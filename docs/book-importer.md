# Importing a book

`reader/book_importer.h` imports a book on the device.
It makes the [bundle](bundle.md) of an EPUB, and imports the documents of its spine into it as chapters ([Importing a chapter](chapter-import.md)), one at a time and in whatever order they are asked for.
The [import check](import-check.md) imports every book on a card with it.

Its work is done a piece at a time, as the readers it drives do theirs: each piece is begun, and then `Step()` is called until it says there is no more.

| Begun by | What is done |
| --- | --- |
| `OpenBook(path)` | The EPUB is opened, twice, as [ZIP files](zip.md) advise, and its [package](package.md) read. |
| `BeginBundle(path, modified, madeBy)` | Its bundle is made, with every chapter not yet imported; the file is closed once it is. |
| `BeginAdding(path)` | A bundle of the book is opened to be added to. |
| `BeginChapter(n)` | Document `n` of the spine is imported and committed; one that is no document, or has no file, is committed as such. |
| `BeginReading(path)` | A bundle is opened as something that only reads it would. |
| `CloseBundle()` | The bundle is closed, and the book stays open. |
| `Close()` | Everything is closed. |

A step is one call into one of those readers: a step of the package reader, of the bundle's maker, of opening the bundle, of the chapter importer or of a commit.
Whoever drives it may let go between any two steps, and may give it all up between any two (`Close()`).
The bundle then keeps every chapter committed before, and a chapter whose commit was given up is committed or is not, as when the power goes.

A chapter is the same wherever in the bundle its segment goes, so the order the chapters are imported in changes nothing but where each segment is.
A chapter imported again is committed again, and its old segment is left unused.
A bundle may be added to whether it was made a moment ago or long before, by this importer or another; but it has to be of the book that is open, which is the caller's to know (`epub::Bundle::IsOf()`).

The parser, the package reader and the table of a book's rules are given what the device's budget gives them ([What a device gives an import](memory-budgets.md)).
It does all it does to the card through the storage it is given, which for the import check is the meter that counts what the card did.

It is 39 KB on the device, most of it the pages a book's files and its bundle are read and written through, and what a book's style sheets are gathered in.
Without PSRAM it takes 129 KB more from the heap in pieces of its own, none larger than 32 KB: the inflater's window (32 KB), the parser's memory, the package reader's and the table of rules' (24 KB each), and what the chapter importer works in (25 KB).
With PSRAM the parser's, the package reader's and the table of rules' are 256 KB together, and come from PSRAM.
What reads the pictures' sizes is 20 KB more, apart from it too; without it, no size is read.
If any other piece cannot be had, it is not to be used (`HasMemory()`).

What failed it says in the import check's words, with the status of the reader it failed in: `its package cannot be read: no container`.
Something asked out of turn, such as a chapter while no bundle is open to be added to, fails and changes nothing.

Its tests make a bundle and import every chapter, last first, one again, and one at a time by an importer each; and give up a chapter after each of its steps in turn, and then import it again.
Each chapter has to come out with the record and the segment it has when the chapters are imported in order, but for where its segment is.
