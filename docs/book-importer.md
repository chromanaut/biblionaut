# Importing a book

`books/book_importer.h` imports a book on the device.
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

A step is one call into one of those pieces of code: a step of the code that computes the checksum of an EPUB's ZIP directory, of the package reader, of the bundle builder, of opening the bundle, of reading the bundle's table of paths, of the chapter importer, or of a commit.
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

When the card fails a read of the EPUB while the importer opens the book, reads its package, or makes its bundle, or when there is no card, the importer fails with `the card failed to read the book` too, and not as for an EPUB that is missing or damaged.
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

The importer provides the parser, the package reader, and the table of a book's rules with the memory that the device's budget sets ([Import memory budgets](memory-budgets.md)).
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
Without PSRAM, the package reader then has 50,704 bytes, enough for a book of 2,112 chapters, or of 20 chapters and 3,139 other files ([Limits](limits.md#a-book)).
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

## Parsing chapter text on the second core

For an ESP32-S3 or ESP32-S31 book viewer or [import check](import-check.md), add `-DBN_IMPORT_JOBS=ON` to the build.
The desktop equivalent is the environment variable `BN_IMPORT_JOBS=1`.
This option is off by default.
It covers reading a chapter on demand and importing ahead.
It shares the [job executor](architecture.md#the-job-executor) with pictures, with each use enabled independently.

[XmlJobs](../epub/src/xml_jobs.cpp) runs only during the content pass of a deflated document of at least 8 KiB uncompressed.
The application reads at most 4 KiB of compressed data per step.
It stages enough for the inflater's [worst case](../core/include/core/inflate.h) and the ZIP reader's final length check.
The worker inflates, checks the CRC, repairs markup, limits tokens, and runs Expat for one parser step.
It records each event and its byte offset in one of two buffers.
The application can handle the previous buffer while the worker fills the next.
Only the application touches storage, applies styles, composes text, sizes pictures, writes segments, and commits chapters.

The viewer splits serial parsing from delivery so the loop can check its deadline between the two.
With read-ahead it also returns after the event that reaches eight tags or 512 bytes of event text.
A single event can be longer.
A costly style match can ask for an earlier pause.
An import ahead also checks its deadline between events, whether the worker or the application parsed them.
At a press the reader omits those extra clock reads.
Waiting for a worker ends the current slice in both foreground and background imports.
The importer joins an outstanding job before reusing the parser or ZIP window, including on early stop, retry, and close.

The importer borrows its usual 32 KiB ZIP window.
The optional allocation holds 20 KiB of compressed input and two 4 KiB event buffers, 28,800 bytes including bookkeeping on the T5.
A build with import jobs reserves a 12 KiB stack for the shared worker.
If either allocation fails the ordinary reader still works.
If another client owns the slot, the importer runs one batch locally.
A token that cannot be batched or a DTD with default attributes requires direct callbacks.
The application restarts that uncommitted chapter serially from its original offset, preserving the separate retry for a card read failure.

### Standalone comparison

Use a separate build directory so that ESP-IDF picks up the per-core idle counters.

```sh
tools/idf --board t5 -B "$PWD/app/firmware/build-t5-import-jobs" -DBN_IMPORT_JOB_CHECK=ON build
```

The [check](../app/firmware/main/import_job_check.cpp) reads three embedded EPUBs from flash and writes each bundle in RAM.
It times importing and committing every chapter after opening the book and building an empty bundle.
Each of four rounds runs serial and worker imports, each with and without split delivery, reversing the order every round.
The split runs include the deadline checks used for an import ahead.
Every chapter must be whole, every worker run must submit work, and every bundle must match that book's first length and CRC.
The log includes elapsed time, per-core idle time, the longest application step, steps over 2 ms, and waits for the worker.
It also reports the number and maximum duration of slices with a 5 ms budget, including the last step that can carry a slice past its deadline.
A wait ends the slice, so the duration excludes time asleep waiting for the worker.
These are importer measurements.
They exclude the card, viewer scheduling, input handling, and panel refresh.

The following measurements are from one optimized LilyGo T5 image (ESP32-S3).
Elapsed times are medians of four runs per mode.
The last two columns compare the longest step and the longest slice in any round of serial import and split worker import.

| Book | Serial | Split serial | Worker | Split worker | Longest step | Longest slice |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Alice | 893.7 ms | 907.9 ms | 809.1 ms | 823.6 ms | 4.59 → 2.97 ms | 8.96 → 6.37 ms |
| Kafka | 491.7 ms | 499.3 ms | 401.4 ms | 408.8 ms | 4.68 → 2.84 ms | 8.66 → 5.95 ms |
| Faust | 1,667.3 ms | 1,699.9 ms | 1,623.1 ms | 1,655.5 ms | 4.33 → 2.88 ms | 8.03 → 6.62 ms |

In the split worker runs, core 1 was busy for about 41%, 53%, and 27% of the elapsed time respectively.
All 49 chapters imported whole in every mode.
The CRC-32 values were `21b81e3b`, `7e5f2276`, and `b93ff084` respectively.
Compared with the worker alone, splitting delivery and checking the deadline added 1.8–2.0% to elapsed time.
The median counts of application steps over 2 ms fell from 211 to 63.5, 115 to 17, and 162.5 to 60 respectively.
Check card contention, input latency, panel timing, and energy on each board before enabling import jobs by default.

### Returning to the input queue

The same check also runs four pairs of foreground imports of Alice with split serial delivery and a 20 ms budget.
A timer samples a script of 16 presses at 1 ms intervals, beginning 11 ms into the import with presses 23 ms apart.
The two policies alternate order.
Both drain the queue at the end of each slice, and `early=1` also checks for pending input between steps.
Each `jobs: input` line reports elapsed import time, the count of collected presses, total and maximum time from sampling to collection, the timer's worst lateness and the bundle CRC.
Every run must collect all 16 presses and produce the same bundle.
The trial measures a chance to dispatch input.
It leaves the book open and does not act on the presses or draw a page.

An optimized T5 run measured both policies in one image, with 64 presses per policy.
Every import delivered all presses and matched the original bundle CRC.

| Check for pending input | Mean time to collect | Worst time to collect | Worst timer lateness | Median import |
| --- | ---: | ---: | ---: | ---: |
| At the end of a slice | 12.07 ms | 20.64 ms | 0.69 ms | 943.7 ms |
| Between steps | 1.09 ms | 2.95 ms | 0.87 ms | 945.3 ms |

A press can still wait for the current step, and the application may have more work before it draws.
A reader with a real card and panel needs a [separate test of the visible response](x4-responsiveness.md).

On the desktop, the [import check](import-check.md) read all 28 EPUBs in `corpus`.
Of 840 spine items, 834 imported whole and six were not documents.
The serial and threaded runs produced byte-for-byte identical bundles, including the header pages.
Each run made 4,121 reads, 8,238 writes, and 1,674 syncs on the simulated card.

### Scheduling on one core

A separate optimized X4 check used one image, a bundle in RAM, and a single chapter excerpt from each of the three books.
Each mode ran four times in rotating order with a 5 ms slice budget and produced the same bundle length and CRC as the serial run.
The check used the import-ahead budget for all modes to isolate the effect of splitting the work.
The viewer normally allows 20 ms for foreground work and 5 ms for work ahead.
The times below are medians of the longest slice in each run.
The last column gives the extra elapsed time for the chapter compared with serial import.

| Excerpt | Serial | Split at a press | Split with a deadline during import ahead | Extra time at a press / ahead |
| --- | ---: | ---: | ---: | ---: |
| Alice | 11.56 ms | 9.27 ms | 6.24 ms | 0.6% / 2.7% |
| Kafka | 12.85 ms | 11.48 ms | 6.43 ms | 0.7% / 2.4% |
| Faust | 12.55 ms | 11.18 ms | 6.84 ms | 0.6% / 5.0% |

Checking the time between events costs more on the single core, so the viewer does it only while importing ahead, when a press can interrupt the work.
The clock cannot interrupt one event, a call into the parser, or a storage operation.
The measurements exclude card and panel activity and do not measure the delay from a press to a visible page.

### Choosing work for the second core

In a separate Alice experiment on the T5, one image compared these boundaries with the same 889 ms serial import.
Inflating alone took 872 ms, inflating and repairing markup took 844 ms, and capturing XML events took 795 ms.
That experiment could stage an entire compressed entry and use larger event buffers.
The implementation above bounds both and needs no knowledge of the book.

A separate instrumented run spent about 49 ms in 1,490 style matches, 79 ms in 7,829 composition and casing calls, and 99 ms in 12,280 segment operations.
The counters add overhead.
The cascade depends on its ancestor stack, composition carries text between calls, and the segment writer owns the order and offsets of writes.
The application can do all three while the worker parses the next batch.
A handoff per call would add thousands of dependencies.

Two independent copies of Alice took 1,741 ms in sequence and 999 ms concurrently on the same T5 image.
That increased throughput by 74%, but an individual import took about 15% longer and the longest application step rose from 4.49 to 5.15 ms.
The copies had separate importers and separate bundles in RAM.
This trial did not share a card or combine chapters into one bundle.

In another comparison, halving a serial parser input piece to 512 bytes cost 16% on Alice.
Halving the tag limit from 16 to eight cost 7%.
Checking the deadline between parsing and delivery instead cost about 0.2% and reduced the longest step from 4.48 to 3.05 ms.
