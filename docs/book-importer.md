# Importing a book

`BookImporter` (`books/book_importer.h`) imports a book on the device.
It builds the [bundle](bundle.md) of an EPUB, and then imports the documents of the EPUB's spine into the bundle as [chapters](chapter-import.md), one at a time and in any order.

It has two main callers:

- The [book viewer](book-viewer.md) uses it through the [shelf importer](shelf-importer.md).
  The viewer builds the bundle of a book that has no usable bundle, and imports chapters when the reader reaches them or [ahead](import-ahead.md).
- The [import check](import-check.md) imports every book on a card with it.

## The order of calls

The caller begins each piece of work, and then calls `Step()` until `Step()` returns false.

| Call | Work |
| --- | --- |
| `OpenBook()` | Opens the EPUB and reads its [package](package.md). |
| `OpenBookOf()` | Opens the EPUB from which a bundle was built, and does not read its package. |
| `BeginBundle()` | Builds the book's bundle, with no chapter imported, and closes the bundle's file. |
| `BeginAdding()` | Opens a bundle of the open book for adding chapters. |
| `BeginAddingTo()` | Begins adding chapters to a bundle that the caller has already opened. |
| `BeginChapter()` | Imports one document of the spine, and commits it to the bundle. |
| `StopAfter()` | Lets the current import stop after [the start of the chapter](chapter-import.md#the-start-of-a-chapter). |
| `BeginReading()` | Opens a bundle only for reading. |
| `CloseBundle()` | Closes the bundle, and leaves the book open. |
| `Close()` | Closes everything. |

`BeginBundle()` creates or truncates the file and reports creation failures as `kBundleNotCreated`.
The first `Step()` reserves the header page and reports write failures as `kBundleNotMade`.

A step is one call into the code that does the work, such as the package reader or the chapter importer, which bounds its own steps.
The caller may pause between any two steps, or abandon the work with `CloseBundle()` or `Close()`.
The bundle then keeps every chapter that the importer has already committed.
If the caller abandons a commit, the chapter is either committed or not, as after a power loss.

The importer writes each chapter's content as a [segment](segment.md) of the bundle.
The order of the imports changes the segment's position, but not its content.
If the caller imports a chapter again, for example the whole chapter after its start, the new segment replaces the old one, whose space stays unused.

## Adding chapters to an existing bundle

A chapter needs two things from the book's package: the book's language, and the table that maps each path to a chapter or a picture ([Resolving a path](chapter-import.md#resolving-a-path)).
The bundle records both, so an import into an existing bundle does not read the package, which would delay a chapter for which the reader is waiting.
The importer compares the table with its checksum, because a wrong path would stay in every chapter imported with it.

The bundle must belong to the open EPUB.
`OpenBookOf()` therefore compares the EPUB with two values that the bundle records: the length of the file, and the checksum of its ZIP directory, which the importer computes in steps.
It does not compare the time at which the file was written, because a bundle built on a computer records the computer's time.

The [book shelf](book-shelf.md) has usually computed the checksum already when it opened the book.
The caller then passes `Check::kLengthOnly`, and the importer compares only the length.

`OpenBook()` and `OpenBookOf()` open the directory handle first.
The first `Step()` opens a second handle for entries.
Later steps find the [ZIP directory](zip.md), even when the shelf has already checked its checksum.
Call `Step()` until it returns false and check for `kBookOpen` before using the book.
This is safe only if the caller has not started storage again since the shelf's check.
The card cannot have changed in the meantime: if someone takes it out and puts it back, it does not answer until storage starts again ([Storage](storage.md)).

`BeginAddingTo()` reads and writes the bundle through the caller's `epub::Bundle` and file, which the caller must have opened for update.
The importer therefore does not read the bundle's header and its chapter records again.
After each commit, the caller's `epub::Bundle` is up to date.
The importer leaves both objects open.
If a commit fails or is abandoned, the caller must open the bundle again.

## When the card fails

The chapter importer cannot distinguish a damaged file in the EPUB from a read that the card failed.
In both cases, it records the chapter as [refused or cut short](chapter-import.md#failures), or imports it without a style sheet or a picture's size.
After a failed read, that record would be wrong, and the bundle would keep it.

So `BookImporter` counts the failed reads of the EPUB and of the bundle during a chapter (`core::BlockFile::FailedReads()`):

1. After the first failed read, it opens the file again and begins the chapter again, because a card can fail one read and succeed at the next.
   It also clears the book's style sheets from [`DocumentSheets`](document-sheets.md), which may have recorded an incomplete sheet, or recorded a sheet as missing.
2. After another failed read in the same chapter, it fails with `kCardNotRead` and commits nothing, so a later import can still succeed.

The importer does not retry a commit.
A failed commit closes the bundle, and the next opening finds the chapter either committed or not ([The bundle](bundle.md)).
The importer also does not retry a read that fails while it opens the book or builds the bundle.
It then reports `kCardNotRead` instead of a damaged EPUB.

Two other failures need a different response from the reader, so the importer reports them separately:

- **`CardFull()`**: the card has no room for the bundle.
  The bundle's own status does not distinguish this from other failed writes, so the importer reads the status of the bundle's file ([A full card](storage.md#a-full-card)).
- **`OutOfMemory()`**: the importer does not have enough memory for the book's package, its paths, or its picture sizes.
  The same import fails again with the same memory, so the viewer shows that the book is too large for the device.

After any failure, including a call out of order, every other call fails until the caller calls `Close()` or opens a book again.

## Memory

The importer occupies about 40 KB itself, mostly page buffers and the memory in which it gathers style sheets.
Without PSRAM, it needs another 109 KB, which it allocates in pieces of at most 32 KB:

| Piece | Size without PSRAM |
| --- | --- |
| The inflater's window | 32 KB |
| The XML parser's memory | 24 KB |
| One piece for both the package reader and the table of style rules | 24 KB |
| The chapter importer's working memory | 25 KB |
| The characters of a chapter ([Segments](segment.md)) | 4 KB |

The device's [memory budget](memory-budgets.md) sets the sizes of the second and the third piece, which are larger with PSRAM.
On a device without PSRAM, the importer allocates the pieces in the [reader workspace](import-memory.md#reader-workspace), the memory that the viewer uses for its pages at other times.
Without a workspace, it allocates them on the heap.
If an allocation fails, `HasMemory()` returns false, and the caller must not use the importer.

**The package reader shares its memory.**
It works only while the importer opens a book, and the table of rules and the chapter importer work only while the importer imports a chapter.
So the package reader uses the shared piece and the chapter importer's working memory together, which roughly doubles the number of files that a book can have without PSRAM ([Limits](limits.md#a-book)).
When the importer opens a bundle for adding chapters, it discards the package's list of files.
After that, it cannot build the book's bundle until the caller calls `OpenBook()` again.

**The table of paths** has exactly the size that the bundle records.
The reader workspace has a region for the table.
This region is large enough for every book whose package fits in memory, unless the spine lists a file twice or lists a picture.
The importer keeps the table until it closes the book.

**The picture-size reader** (`draw::PictureSizes`) needs another 13 KB.
In the reader workspace, it uses the rest of the region for the table of paths.
If the table leaves too little room, the importer creates the picture-size reader in the XML parser's memory after the parser has finished the document.
Without a workspace, the importer allocates the picture-size reader on the heap.
If that allocation fails, it imports chapters without picture sizes.

A caller can borrow some of the importer's memory while the importer does not use it:

- The ZIP window after a commit (`AfterCommit()`), in which the shelf importer [saves the locations of contents entries](contents-places.md).
- A page and the piece for characters (`SparePage()`, `SpareCharacters()`), with which the import check reads a bundle back.

## Parsing chapter text on the second core

On a device with two cores, a worker on the second core can parse a chapter's text while the application handles the XML events that the worker has already parsed.
Add `-DBN_IMPORT_JOBS=ON` to a build of the book viewer or the [import check](import-check.md), or set `BN_IMPORT_JOBS=1` for the desktop application.
The option is off by default.
The importer and the [pictures](pictures.md#dithering-on-the-second-core) share one [job executor](architecture.md#the-job-executor).

`epub::XmlJobs` (`epub/xml_jobs.h`) divides the work while the chapter importer reads a document's text.
It uses the worker only if the document is compressed, and is at least 8 KiB long when inflated.

- **The application** reads the compressed bytes from the card, and does everything that depends on the order of the text.
  It applies styles, composes the text, writes the segment, and commits the chapter.
- **The worker** inflates the bytes for one step of the parser, repairs the markup, and runs Expat.
  It records the events in one of two buffers, while the application handles the events in the other buffer.

The worker never touches storage.
Before the importer uses the parser or the ZIP window for something else, it stops the worker and waits for it.

Some documents need the parser to call the importer directly: one with a tag that is too long for a buffer, or one whose DTD gives attributes default values.
The importer then starts the chapter again without the worker.
It also imports without the worker if it cannot allocate the 28 KB for the buffers.

### Splitting the work at deadlines

The longest step of an import parses a piece of the text and handles its events.
`SplitBatches()` makes the importer return between parsing and handling, whether or not it uses the worker.
The shelf importer always calls it.
On a T5, this reduces the longest step from about 4.5 ms to 3 ms, at a cost of less than 1% of the import's time.
Parsing the text in smaller pieces would cost far more.
If the events come from the worker, the importer also returns after every `XmlJobs::kDeliveryTags` tags or `kDeliveryBytes` bytes of text.

During an import ahead, the importer also checks the deadline between two events, so that a press does not wait for the rest of the events.
On an X4, this costs up to 5% of the import's time, so the importer does not check the deadline between events while the reader waits for the chapter.

### Why the worker parses

Measured on a T5 with three books, the worker shortens an import by 3 to 18%.
Other ways to divide the work have disadvantages:

- **The worker only inflates the text.**
  The import is then only about 2% shorter.
- **The worker also applies styles, composes the text, or writes the segment.**
  Styles depend on the element's ancestors, the composer carries text from one call to the next, and the segment writer must write in order.
  A book needs thousands of such calls, and each call would need a separate handoff between the cores.
- **Two importers import two chapters at the same time.**
  Together they import about three quarters more text in the same time, but each chapter takes longer, and the reader waits for only one.

### Measuring it

`-DBN_IMPORT_JOB_CHECK=ON` builds a firmware that compares imports with and without the worker.
Use a separate build directory, so that ESP-IDF enables the counters of each core's idle time:

```sh
tools/idf --board t5 -B "$PWD/app/firmware/build-t5-import-jobs" -DBN_IMPORT_JOB_CHECK=ON build
```

The check (`app/firmware/main/import_job_check.cpp`) contains three EPUBs from `corpus/`, and writes each bundle to RAM, so its times exclude the card and the panel.
It imports each book with and without the worker, and with and without splitting, in alternating order.
It fails if a chapter is not whole, or if a bundle differs in its length or its CRC-32 from the first bundle of the same book.
Its log has the time of each import, the idle time of each core, and the longest step.
It also has the longest slice, which is the work of one turn of the loop, with the time budget of an import ahead.

The check also times simulated presses during an import without the worker, with the time budget that the viewer uses while the reader waits.
It compares an import that checks for a press only at the end of a slice with an import that checks after each step.
On a T5, checking after each step reduces the longest wait of a press from about 20 ms to 3 ms.

These times exclude the card and the panel.
Before you enable import jobs by default on a board, measure the contention for the card, the response to a press, the panel's timing, and the energy on that board ([Comparing jobs](x4-responsiveness.md#comparing-jobs)).

## Tests

```
./build/host/tests/reader_tests --gtest_filter='BookImporter.*'
```

`tests/unit/reader/book_importer_test.cpp` imports generated books from a simulated card.
Most of its tests compare an import with an undisturbed import of the same book.
For example, they repeat an import and make a different read of the card fail each time, or abandon the work after a different step.
