# Importing a book

`reader/book_importer.h` imports a book on the device.
It builds the [bundle](bundle.md) of an EPUB, and imports the documents of the EPUB's spine into the bundle as chapters ([Importing a chapter](chapter-import.md)), one at a time and in any order that the caller requests.
The [import check](import-check.md) uses it to import every book on a card.
The [book viewer](book-viewer.md) uses it to build the bundle of a book that has no usable bundle, and to import a chapter that has not been imported yet, when someone reading the book reaches it or ahead of that ([Importing ahead](book-viewer.md#importing-ahead)).

The importer does its work a piece at a time, as the pieces of code that it drives do theirs: the caller begins each piece, and then calls `Step()` until `Step()` reports that there is no more to do.

| Begun by | What it does |
| --- | --- |
| `OpenBook(path)` | Opens the EPUB twice, as [ZIP files](zip.md) recommends, and reads its [package](package.md). |
| `OpenBookOf(path, book, check)` | Opens the EPUB, and reads no package, only if `book`, read from a bundle's header page, records that the bundle was built from this EPUB (below). |
| `BeginBundle(path, modified, madeBy)` | Builds the book's bundle, with no chapter imported yet, and closes the file once the bundle is built. |
| `BeginAdding(path)` | Opens a bundle of the book for adding chapters, and reads its table of the book's paths. |
| `BeginAddingTo(bundle, file, path)` | Adds chapters to a bundle of the book that the caller has open, once it has read that table (below). |
| `BeginChapter(n)` | Imports and commits document `n` of the spine; commits an item that is not a document as no document, and one that has no file as refused, without importing either. |
| `BeginChapter(n, start)` | Does the same with [the start of the chapter](chapter-import.md#the-start-of-a-chapter), where the chapter importer finds that worthwhile. |
| `StopAfter(start)` | Asks for only the start of the chapter that is being imported. |
| `BeginReading(path)` | Opens a bundle for reading only. |
| `CloseBundle()` | Closes the bundle, and leaves the book open. |
| `Close()` | Closes everything. |

A step is one call into one of those pieces of code: a step of the code that computes the checksum of an EPUB's ZIP directory, of the package reader, of the bundle builder, of opening the bundle, of reading the bundle's table of paths, of the chapter importer or of a commit.
The caller may pause between any two steps, and may abandon all the work between any two steps (`Close()`).
The bundle then keeps every chapter committed before, and a chapter whose commit was abandoned is either committed or not, as when the power fails.

After a successful commit the caller can borrow the idle ZIP window through `AfterCommit()` for [contents locations](contents-places.md).
It must return the memory before starting another document or closing the importer.

The importer keeps the document's uncompressed size from the spine alongside its record (`DocumentBytes()`).
The [shelf importer](shelf-importer.md) uses both after a successful commit.

The chapter importer treats a document that it cannot read as damaged: it records the chapter as refused or cut short, and it imports a chapter without a style sheet or a picture's size that it could not read.
That record is wrong when the cause was a read that the card failed, and the bundle would keep it for as long as the bundle exists.
So the importer watches the reads of the EPUB and of the bundle while it imports a chapter (`core::BlockFile::FailedReads()`, [Storage](storage.md)).
When storage fails one, the importer opens the file that failed again ([Storage](storage.md)) and begins the chapter again, once, because a card can fail one read and succeed at the next.
It writes the chapter's segment again from its start, after everything that the bundle has committed, so the segment misses nothing that the failure may have lost.
It first makes the sheet finder forget the book's sheets, because the finder keeps a sheet that the card failed to read as read or as missing.
If storage fails another read, the importer fails with `the card failed to read the book` and commits nothing, so the chapter stays not imported and a later import can succeed.
A file that is damaged in the EPUB fails no read of storage, and its chapter is still refused or cut short.
Before it begins a chapter, the importer opens again each file on which storage has failed a call, so that a failure in one chapter does not fail the next.
It never tries a commit again: a commit that fails closes the bundle, and opening the bundle again finds the chapter committed or not ([The bundle](bundle.md)).

When the card fails a read of the EPUB while the importer opens the book, reads its package or makes its bundle, or when there is no card, the importer fails with `the card failed to read the book` too, and not as for an EPUB that is missing or damaged.
It does not try such a read again by itself: the caller can open the book again.

When the card has no room to create the bundle or to write to it, the importer fails as it does for any other storage failure, and `CardFull()` returns true.
The bundle builder and the bundle report every storage failure as `store failed`, so the importer reads the bundle file's last status (`core::BlockFile::LastStatus()`) to tell a full card from another failure.
The [book viewer](book-viewer.md) uses `CardFull()` to ask the reader to delete files from the card.
On the device, FatFS usually creates a file even when the card is full, and the storage reports `no space` for the first write to it.
When the folder must grow to hold the new file, FatFS refuses to create the file, and the storage reports `no space` for that too ([Storage](storage.md#a-full-card)).

When opening the book fails for memory, `OutOfMemory()` returns true.
That is the case where the book's package needs more than the memory the package reader has (`no memory`), and where there is no room for the book's paths (below).
Trying again with the same memory fails the same way, and the [book viewer](book-viewer.md) uses `OutOfMemory()` to tell the reader that the book is too large for the device.

A chapter is the same wherever its segment lies in the bundle, so the order in which the caller imports the chapters changes nothing except where each segment lies.
Importing a chapter again commits it again, and leaves its old segment unused; a caller that imported a chapter's start imports the whole chapter in this way.
A caller may add to a bundle whether it was built a moment ago or long before, by this importer or another, but the bundle must belong to the book that is open.
`OpenBookOf()` opens an EPUB only if a bundle records that it was built from that EPUB.
The EPUB must have the length the bundle records, and its ZIP directory must have the checksum the bundle records; the importer computes that checksum first, a step at a time.
It does not compare when the EPUB was last written, since a bundle built on a computer records the computer's time.
`OpenBookOf()` does not read the EPUB's package: what a chapter needs of it is in the bundle (below).
For any other EPUB it fails with `the EPUB is not the one its bundle was made from` and the reason: `its length is not the one its bundle records`, or `its directory's checksum is not the one its bundle records`.
An EPUB of the right length that is not a ZIP file the importer can read fails with `the importer cannot read the EPUB as a ZIP file`.
A caller that has computed the checksum itself since storage last started, as the [book shelf](book-shelf.md) does when it opens a book, passes `Check::kLengthOnly`, and the importer then compares the EPUB's length alone and has the book open at once.
The card cannot have changed since: a card that someone takes out and puts back answers nothing until storage starts it again ([Storage](storage.md)).
The book viewer's [shelf importer](shelf-importer.md) gives the importer the EPUB that the [book shelf](book-shelf.md) listed for the book, and the code that makes the [pictures of a book's pages](page-pictures.md) reads the same file.

`BeginAddingTo()` adds chapters to a bundle that the caller has open, through the caller's `epub::Bundle` and the file it reads through, which the caller has opened for update.
The caller also passes the file's path, with which the importer opens the file again after a failed read.
The importer then reads only the book's language and the table of its paths from the bundle, a page of the file to a step, where `BeginAdding()` first reads the bundle's header and the records of its chapters.
The book viewer's shelf importer adds each chapter to the bundle that the shelf has open this way, so that neither the importer nor the shelf reads those again.
Once a chapter is committed, the caller's bundle is up to date, and the caller can read it as before.
After a failure, or work abandoned partway, the bundle may be in the middle of a commit, and the caller opens it again, which finds the chapter committed or not, as after a loss of power.
The importer closes neither the caller's bundle nor its file.

The importer provides the parser, the package reader and the table of a book's rules with the memory that the device's budget sets ([Import memory budgets](memory-budgets.md)).
It does all its reading and writing of the card through the storage that the caller passes; for the import check, that storage is the meter that counts what the card did.

The importer occupies 40 KB on the device.
Most of that is the pages through which it reads and writes a book's files and its bundle, and the memory in which it gathers a book's style sheets.
Without PSRAM, it allocates 109 KB more in separate pieces, none larger than 32 KB:

- the inflater's window (32 KB);
- the parser's memory (24 KB);
- the memory that the package reader and the table of rules share (24 KB, below);
- the chapter importer's working memory (25 KB), which the package reader borrows (below);
- the memory that holds a chapter's characters (4 KB, [Segments](segment.md)).

Once the chapters are imported, the importer lends that last piece, as it lends a spare page, to any code that reads a bundle back through it.
For example, the import check gathers a book's characters in it.

The package reader and the table of rules never work at the same time.
The package reader fills its memory while the importer opens the book, and the table of rules holds a chapter's rules only while the importer imports a chapter.
So the two share one piece, as large as the larger of their two budgets ([Import memory budgets](memory-budgets.md)).
The chapter importer does not work then either, so the importer lends the package reader the chapter importer's working memory as well.
Without PSRAM, the package reader then has 50,576 bytes, enough for a book of 2,107 chapters, or of 20 chapters and 3,131 other files ([Limits](limits.md#a-book)).
The importer builds the bundle from the package where the package reader left it.
Once a bundle is open for adding chapters, the importer has the package forget the book's files (`Package::ForgetFiles()`), and both pieces are free for the code that imports a chapter.
From then on, as after `OpenBookOf()`, the importer cannot build the bundle of that book until the caller opens the book with `OpenBook()`.

A chapter needs only two things of the package: the book's language, and which chapter or picture each path is.
The bundle records both, and the importer reads them from there, the paths into a piece of exactly their size (`epub::BookPaths`, [Importing a chapter](chapter-import.md#where-a-path-leads)).
It compares the table of paths with its checksum, because a wrong path would stay in every chapter imported with it, and where they differ, it fails with `the importer cannot open its bundle to add chapters: damaged`.
The paths take 6 bytes for each chapter and each picture, and a bit more for each chapter: 101 bytes at the median of the books in `corpus/`, and 931 at the most (calculated).
For a book that fills the package reader's memory without PSRAM, they take 13 KB where the book's files are all chapters, and 19 KB where nearly all are pictures.
In the [reader workspace](import-memory.md), the paths have a region of 18,975 bytes, which `epub::BookPaths::MostBytesFor()` computes from the memory that the package reader has.
It holds the table of any book that fits the package reader's memory, except that a book whose spine lists files again or lists pictures can need more ([Limits](limits.md#a-book)).
The importer allocates the paths there before the picture-size reader, and a table of up to 5,504 bytes leaves room for that reader.
When a larger table leaves too little space, the importer constructs the reader in the XML parser's 24 KB after it finishes the document.
The parser keeps the document's final offset and reclaims the memory when it begins the next document.
If the workspace cannot provide the reader even then, the importer reports the memory failure and leaves the chapter uncommitted.
The importer keeps the table across bundle changes and returns the space when it closes the book.
Outside the workspace the importer allocates its pieces on the heap at construction and allocates the paths when it needs them.

With PSRAM, the parser's memory and the shared piece total 192 KB, and the importer allocates them from PSRAM.
Outside the workspace the importer allocates 13 KB separately for the picture-size reader (`draw::PictureSizes`).
If that allocation fails, the importer reads no sizes.
If the importer cannot allocate any other piece, `HasMemory()` returns false, and the caller must not use the importer.
If it cannot allocate the piece for the book's paths, opening a bundle for adding chapters fails (`the importer cannot open its bundle to add chapters: no memory to keep the book's paths`), and `OutOfMemory()` returns true.

The importer reports what failed in the import check's words, with the status of the piece of code that failed: `the importer cannot read the book's package: no container`.
A call made out of order, such as a request for a chapter while no bundle is open for adding, fails and changes nothing.

Its tests build a bundle and import every chapter, in order and last first.
They import one chapter twice, and two chapters one at a time with a separate importer for each.
They also abandon a chapter after each of its steps in turn, and then import it again.
They abandon the reading of the book's paths in the same way, and fail it by a failed read and by a table with one bit changed.
They check that adding chapters to a bundle reads nothing of the EPUB's package.
They import a chapter that has a style sheet and two pictures once for each read of storage that the import makes, from a book whose files lie in separate blocks of the card, with that read failing.
The chapter must have the record and the segment of an import that no read failed, and the importer must report that it began the chapter again.
With two reads failing in a row, the importer must fail, the bundle must record the chapter as not imported, and a later import must produce the same record and segment.
A read that fails through the file that the caller lent, between two chapters or during one, must leave the chapters after it as they are when no read fails.
With each read of the EPUB failing in turn as the importer opens the book and makes its bundle, the importer must report the card, and must open the book once the card reads again.
They check that the importer does not open an EPUB of another length, or one of the same length whose files are in another order, to add to a bundle of the book, and that it does open the book itself.
Told to compare the length alone, the importer must still reject an EPUB of another length, and must read the card less often for the book itself.
They add two chapters to a bundle that the test has open: the importer must read nothing of the bundle to begin, the test's bundle must have each chapter's record after its commit, and closing the importer must leave the bundle open.
They also abandon a chapter that they add to such a bundle after each of its steps in turn, open the bundle again, and import the chapter again.
One importer imports a chapter of each of two books whose style sheets have the same name and other rules, then the first book again into a bundle that the test has open, then the second into a bundle of its own: each chapter must have its own book's rules, and the record and the segment of an import in order.
Each chapter must have the record and the segment that it has when the tests import the chapters in order, except for where its segment lies.
They check that the package has forgotten the book's files once a bundle is open for adding chapters and keeps the book's language, that the importer then refuses to build the bundle again and leaves it unchanged, and that it builds it again once the book is opened again.
A chapter of a book of 1,000 chapters and 1,660 pictures, whose package fills the package reader's memory without PSRAM, must have its link and its picture lead where the package had them, and must be the same when the importer opens the book and imports the chapter again.
A book of two pictures more must fail for memory.
In the reader workspace, a book of one chapter whose other files are all pictures, as many as the package reader has room for, must import its chapter, and a book whose table of paths is larger than the workspace's region must fail for memory.
