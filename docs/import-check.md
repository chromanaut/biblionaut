# Importing books on a device

The book viewer reads a book from one file on the card, its [bundle](bundle.md).
The importer builds the bundle from the EPUB once, and then adds chapters to it one at a time ([Importing a chapter](chapter-import.md)).
A firmware built with `-DBN_IMPORT_CHECK=ON` does this to every book on the card, at start and again at each press of the Power button.
For each book it reports what the import cost on the device, and enough about the bundle to show that it is the same bundle a computer builds from the same book.
(On the desktop, set `BN_IMPORT_CHECK`, and set `BN_STORAGE` to the folder that stands for the card.)
For [parallel parsing](book-importer.md#parsing-chapter-text-on-the-second-core) add `-DBN_IMPORT_JOBS=ON` on a dual-core board or set `BN_IMPORT_JOBS=1` on the desktop.
The check yields as soon as it has no work until the worker finishes.
The import check cannot be combined with the other device checks, only with the power check, and it is the only check that writes books' worth of data to the card: a bundle for each book.

```
tools/idf --device x4 -DBN_IMPORT_CHECK=ON build flash
./build/host/tools/trace/bn-trace | tee import.log
tools/idf --device x4 -DBN_IMPORT_CHECK=OFF build flash     # back to the normal firmware
```

The check writes the bundles to the card's `/imported` folder, and creates the folder, and any folder above it, if it does not exist.
`-DBN_IMPORT_CHECK_FOLDER=/.biblionaut/bundles` (on the desktop, `BN_IMPORT_CHECK_FOLDER`) makes the check write them to another folder instead.
In `/.biblionaut/bundles` they are the bundles the [book viewer](book-viewer.md) opens for the EPUBs at the top of `/books`, and where the [pages check](pages-check.md) looks for bundles, so the pages check then covers every book on the card.
If the folder already holds a bundle of the same name, the check rebuilds it from scratch.
The check touches nothing else in the folder, and no book.

The check works as follows (`checks/import_check.h`).
It finds the books as the [book check](book-check.md) does, with [the walk over the books](book-walk.md).
For each book:

1. **Open.**
   The check opens the file twice, as code that reads a book does, and reads its package.
2. **Build.**
   The check builds the book's bundle: the book's strings, its spine, its pictures, and its table of contents, with no chapter imported yet.
   The bundle's name is the one the book viewer gives the bundle of the book's EPUB (`BundleName()`, [The book shelf](book-shelf.md)): `/books/a.epub` becomes `a~` followed by the CRC-32 of the path and `.bundle`.
3. **Import.**
   The check opens the bundle for adding, and imports and commits each document of the spine, in order.
4. **Read back.**
   The check closes the bundle, opens it again as code that only reads it would, and reads it.
   It checks the bundle's tables against their checksums, checks that every chapter's record is the record that the check committed, and then reads every byte after the bundle's first page.
5. **Characters.**
   The check gathers the characters that the chapters use from each imported chapter's page of characters ([Segments](segment.md)).
   Where the device has a fonts image, the check compares those characters with the image: of the characters a page draws, it finds those that no face of the image has (`layout/font_coverage.h`).
   A character counts unless it is a control character or a character that is never drawn, such as a soft hyphen.
   A face has a character if it has a glyph for it, whatever the face's role, style, or size.
   The check searches the faces one at a time: it maps each face only while it searches that face, and then frees the mapping.

The check does the first three steps, and reopens the bundle, through the [book importer](book-importer.md); the importer's steps are the check's steps.

The check's importer provides the parser, the table of a book's rules, and the package reader with the memory that the device's budget sets ([Import memory budgets](memory-budgets.md)).
That is 24,576 bytes each on a device without PSRAM, such as the X4 and the X3, and more on a device whose heap has PSRAM, such as the T5.
The package reader also has the memory that the importer lends it (`ChapterImporter::kWorkBytes`), and the check's first line reports the two together.
`bn-bundle import` provides the same amounts when `BN_DEVICE` names the device, so the device and the tool reject the same documents for lack of memory.

The check reports what it finds as log text.
It ends its turn after each line about a book, and the loop then pauses, so that the check does not send the serial line more than it can hold.
It sends the run's last lines all in its last step.
This is its output for two of the books in `corpus/` (Alice's Adventures in Wonderland and Hamlet), on a desktop:

```
import check: builds a bundle in /imported of every EPUB under /books and imports every chapter; the parser has 24576 bytes, the table of rules 24576, the package reader 50576.
book 1: 189249 bytes, /books/alice.epub
book 1: bundle: 15 documents, 1 picture, 16 entries of the contents; package 5ff7b0c8, directory 82e8550c.
book 1: opened in 0 ms, reading 0 ms in 7 reads of 18 KB; the package reader used 696 bytes.
book 1: made in 0 ms, reading 0 ms in 5 reads of 13 KB, writing 0 ms in 5 writes of 20 KB, 0 ms in 1 sync; 1 of its pictures in the book, found in 1 pass.
book 1: its bundle is /imported/alice~82e7b503.bundle
book 1: chapter 0: whole, 1 block, 1 character, 131 bytes, 0 left out, directory 34ae8edd; 0 dropped, 41 steps, 0 ms, the card 0 ms of it.
book 1: chapter 1: whole, 39 blocks, 1327 characters, 4769 bytes, 0 left out, directory 87597129; 0 dropped, 58 steps, 0 ms, the card 0 ms of it.
...
book 1: chapters: 15 whole, 0 cut short, 0 refused, 0 no document; 879 blocks, 168838 characters, 0 left out; segments of 236689 bytes.
book 1: 0 blocks begin with a drop cap; the importer took 825 steps; 1 picture, 0 of them none of the book's, 1 standing by themselves; 1 size read.
book 1: imported in 18 ms, reading 0 ms in 80 reads of 320 KB, writing 1 ms in 96 writes of 295 KB, 3 ms in 30 syncs.
book 1: the slowest chapter, 14, took 2 ms; the longest step of the importer 212 us.
book 1: memory: the parser 12544 bytes at the most, the table of rules 2217 (0 rules left out), the names of its sheets 38.
book 1: read back: 257024 bytes; records 319b8455, bundle 410bbb7f.
book 1: read back in 2 ms, reading 0 ms in 99 reads of 394 KB.
book 1: characters: 91 in 3 rows.
book 2: 650898 bytes, /books/hamlet.epub
...
import check: 2 books, 27 documents: 27 whole, 0 cut short, 0 refused, 0 no document; 5614 blocks, 345783 characters.
import check: opened in 2 ms, made in 1 ms, imported in 49 ms, 1826 us a chapter imported, the slowest chapter 7 ms; read back in 6 ms.
import check: the card's share of importing: reading 2 ms in 162 reads of 647 KB, writing 4 ms in 272 writes of 932 KB, 5 ms in 54 syncs.
import check: memory: the parser 12544 bytes at the most, the table of rules 4135 (0 rules left out), the package reader 696; bundles of 856 KB.
import check: passed.
import check: the longest step: 1521 us, opening a book.
```

For each book, the check first reports:

- once the bundle is built, what the bundle's first page records about the book: its documents, its pictures, the entries of its table of contents, and the checksums of its package and of the EPUB's ZIP directory;
- after those, if anything was wrong with the book when the bundle was built, `Amiss:` with bits that record what: 1 if the table of contents is not the book's whole table of contents, 2 if the package file had an error after its spine;
- what opening the book cost, and what building the bundle cost;
- where the bundle is.

Then the check logs a line for each document of the spine:

- the document's outcome: whole; cut short or refused, and why; or no document;
- for a document that was imported, its blocks and characters, the bytes of its segment, how many things the importer left out of it, and the checksum of its segment's directory;
- after the semicolon, what only importing reveals: how many of its blocks begin with a drop cap, how many steps the importer needed, and how long the import took, with the card's share of that time.

Then it reports for the book as a whole:

- the chapters together;
- the drop caps and the steps together, with the pictures the chapters show: all of them, those that are not among the book's pictures, those that stand by themselves, and those in the chapters' directories whose size the importer read from their files;
- what importing cost;
- the chapter that took longest, and the importer's longest step;
- how much the book used of the parser's memory, of the table of rules, and of the space for the names of its style sheets, and how many rules a chapter could use that had no room;
- the bundle as read back: its length, the checksum of its chapters' records as they are in the file, and the checksum of everything after its first page;
- its characters: how many, and in how many rows of 256 (with `, and more with no room` where a chapter or the book had more rows than are kept);
- with a fonts image, how many of those characters a page draws, and how many of those no face has (with `, whose faces were not all read` where the check could not map a face);
- where the table of rules had no room for all of the book's, how many chapters kept only the rules that they can use ([Importing a chapter](chapter-import.md#more-rules-than-the-table-has-room-for)).

(The first page also records when the EPUB was last written, which a card and a computer do not report alike, and what built the bundle.)
Each cost is the time the part took, and the card's share of that time: reading (which includes opening a file), writing, and syncing.
Reading the characters back counts as part of reading the bundle back.

`bn-bundle figures` reports, in the same words, everything the check reports about a bundle that does not depend on the device.
You can then compare a bundle built on a computer with what a device reported about its own.
With `--fonts IMAGE`, it compares the bundle's characters with that fonts image, as a device with that image in its fonts partition reports them.
For the first of those two books:

```
./build/host-release/tools/bundle/bn-bundle make alice.epub alice.bundle
./build/host-release/tools/bundle/bn-bundle import alice.epub alice.bundle all
./build/host-release/tools/bundle/bn-bundle figures alice.bundle
```

```
bundle: 15 documents, 1 picture, 16 entries of the contents; package 5ff7b0c8, directory 82e8550c.
chapter 0: whole, 1 block, 1 character, 131 bytes, 0 left out, directory 34ae8edd
chapter 1: whole, 39 blocks, 1327 characters, 4769 bytes, 0 left out, directory 87597129
...
chapters: 15 whole, 0 cut short, 0 refused, 0 no document; 879 blocks, 168838 characters, 0 left out; segments of 236689 bytes.
read back: 257024 bytes; records 319b8455, bundle 410bbb7f.
characters: 91 in 3 rows.
```

Where the two checksums agree, the device's bundle matches the computer's in every byte except its first page.
The lines that `bn-bundle import` prints report each chapter's drop caps, steps, and pictures, and the memory used: `parser_used`, which depends on the size of a pointer and is smaller on a device, and `rules_used`.
The check and the tool count the parser's memory only for documents that the importer can open, so the figure is 0 for a book without such a document.
An empty table of rules counts as 2 bytes.

The run passes if there was at least one book, and the check opened every book it found, built its bundle, committed every chapter, and read the bundle back as it was written.
The check attributes a document that is cut short or refused to the book itself, as `bn-bundle import` does, and does not fail the run for it.
When a book fails, the check logs it with the reason, still imports the books after it, and deletes from the card the part of that book's bundle that it had written.
A card with no book fails the run, and so does a folder for the bundles that the check cannot create.

The check also reports to the metrics and the trace.
The metrics are `import_check=1` if it passed; `import_chapter_us`, the average time an imported chapter took, over all the books; and `import_longest_step_us`, the importer's longest step.
The trace spans are `reader/import_check`, and `reader/import_check_book` for each book.

The check works for about 20 ms each turn and then lets the application continue.
One step of the check is one of these:

- one call into the code under check: a step of the package reader, of the bundle builder, of the importer, or of a commit;
- checking one table;
- reading back sixteen chapters' records, or 4 KB of the bundle;
- reading a chapter's characters, or looking for a row of them in a face;
- logging one line of what the check found.

The check occupies 44 KB on the device, of which its importer occupies 40 KB.
Most of that is the pages through which the importer reads and writes a book's files and its bundle, and the memory in which it gathers a book's style sheets.
Without PSRAM, the check's importer allocates 109 KB more from the heap in separate pieces, none larger than 32 KB:

- the inflater's window (32 KB);
- the parser's memory (24 KB);
- the memory that the package reader and the table of rules share (24 KB);
- the importer's working memory (25 KB), which the package reader borrows;
- the memory that holds a chapter's characters (4 KB).

It also allocates a small piece for the paths of each book's chapters and pictures, before it imports the book's chapters, so that the table of rules can use the memory that the package reader filled ([Importing a book](book-importer.md)).
With PSRAM, the parser's memory and the shared piece total 192 KB, and the importer allocates them from PSRAM.
So the device's heap never has to supply a block larger than the check's own 44 KB ([The largest block the heap can allocate](checks.md#the-largest-block-the-heap-can-allocate)).
If the importer cannot allocate a piece, the check does not run, and the device reports that there is not enough memory for it.
The code that reads the pictures' sizes (`draw::PictureSizes`) needs 13 KB more, which the importer also allocates separately.
If that allocation fails, the importer reads no sizes, and the check reports for each book that it read none.

The check does not report what a chapter's pages cost: the [pages check](pages-check.md) reports that for the bundles this check builds.
Nor does it time reading a picture's size, or writing a link, apart from the rest of a chapter's import.

`e2e.ImportCheck` runs the check in the desktop application over books that the test builds.
Among them are one whose documents end in every way a document can end, and one whose table of contents fails partway through.
The test checks that each bundle matches, byte for byte after its first page, the bundle that `bn-bundle make` and `bn-bundle import` build from the same book.
It also checks each line the check logged against `bn-bundle figures` and against what `bn-bundle import` printed.
The baseline `tests/corpus-costs.txt` keeps what the check counts for the books in `corpus/`, without the times and the memory used, and `e2e.CorpusCosts` checks every change against it ([What the real books cost](costs.md)).
