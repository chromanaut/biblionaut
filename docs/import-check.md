# Importing books on a device

The book viewer reads a book from one file on the card, its [bundle](bundle.md).
The importer builds the bundle from the EPUB once, and then adds the chapters one at a time ([Importing a chapter](chapter-import.md)).
The import check does this to every book on the card.

The same code runs on the desktop, but only a device shows:

- how long an import takes, and how much of that time the card spends on reads, writes, and syncs;
- whether each step of the importer is short enough for a loop that also serves a panel and buttons;
- whether the device's card and memory produce the same bundle as a computer.

You can also use the check to import every book on a card before someone reads them.

## Running the check

```
tools/idf --device x4 -DBN_IMPORT_CHECK=ON build flash
./build/host/tools/trace/bn-trace | tee import.log
tools/idf --device x4 -DBN_IMPORT_CHECK=OFF build flash     # back to the normal firmware
```

The check runs at start, and again at each press of the Power button after a run has ended.
It finds the books in `/books`, as the book check does ([Finding books on a card](book-walk.md)).
On the desktop, set `BN_IMPORT_CHECK`, and set `BN_STORAGE` to a folder that stands in for the card.
The build rejects the import check together with the storage, book, layout, or pages check.

To parse chapters [on the second core](book-importer.md#parsing-chapter-text-on-the-second-core), add `-DBN_IMPORT_JOBS=ON` on a dual-core board, or set `BN_IMPORT_JOBS=1` on the desktop.
The check then ends its turn whenever it has to wait for the worker.

### The folder for the bundles

The check writes one bundle for each book to `/imported`, and creates the folder if necessary.
To use another folder, add `-DBN_IMPORT_CHECK_FOLDER=/.biblionaut/bundles`, or set `BN_IMPORT_CHECK_FOLDER` on the desktop.
`/.biblionaut/bundles` is the folder of the [book viewer](book-viewer.md), which then opens these bundles for the EPUBs at the top of `/books`.
The [pages check](pages-check.md) also looks for bundles there.

The check replaces a bundle that the folder already has for a book.
It changes no other file in the folder, and no book.

## Procedure

The check imports with the [book importer](book-importer.md), in these parts:

1. **Open.**
   It opens the EPUB and reads the book's package.
2. **Make.**
   It builds a bundle without chapters: the book's strings, its spine, its pictures, and its table of contents.
   The bundle has the name that the book viewer uses, such as `alice~82e7b503.bundle` for `/books/alice.epub`, where the number is the CRC-32 of the path ([The book shelf](book-shelf.md)).
3. **Import.**
   It imports and commits each document of the spine, in order.
4. **Read back.**
   It closes the bundle and opens it again for reading.
   It compares the bundle's tables with their checksums and the chapters' records with the records that it committed, and then reads every byte after the first page.
5. **Characters.**
   It gathers the characters that the chapters use ([Segments](segment.md)).
   If the device has a fonts image, the check counts the characters that no face of the image has (`layout/font_coverage.h`).
   It ignores the characters that a page does not draw, such as a soft hyphen.

A book fails if the check cannot open it, build its bundle, commit a chapter, or read the bundle back as it wrote it.
The check logs the reason, deletes what it wrote of the bundle, and continues with the next book.
A document that the importer cuts short or refuses does not fail the book, because the importer does the same with that book on a computer.

The run fails if a book failed, if the card has no book, or if the check could not list the card or create the folder.

### Steps

The check works in steps, for about 20 ms in each turn of the loop.
Each step is one call into the code under test, or a small piece of the check's own work, such as reading back one page of the bundle.
The check also ends its turn after each line that it logs about a book.
The loop then pauses, so that the serial line can send the line before the next one.

### Memory

The importer gives the parser, the table of style rules, and the package reader the memory that the device's budget sets ([Import memory budgets](memory-budgets.md)).
`bn-bundle import` gives them the same amounts if `BN_DEVICE` names the device, so the tool and the device refuse the same documents for lack of memory.

The check itself is one block of the heap, and consists mostly of its importer.
The importer allocates the rest of its memory in separate pieces ([Importing a book](book-importer.md)).
If it cannot allocate them, the check does not run, and the firmware logs that there is not enough memory.
If the importer lacks only the memory for reading the pictures' sizes, the check runs, and logs for each book that it read no sizes.

## Reading the output

This run is from a desktop, on two of the books in `corpus/`, *Alice's Adventures in Wonderland* and *Hamlet*:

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

A line with times gives the whole time of one part of the work first.
The card's share of that time follows: reading (which includes opening files), writing, and syncing.

- **`bundle`** gives the figures that the bundle's first page records.
  `package` and `directory` are the checksums of the package and of the EPUB's ZIP directory.
  `Amiss: 1.` after them means that the table of contents is incomplete, and `Amiss: 2.` that the package file had an error after its spine.
  The check adds the two numbers if both are true.
- **`chapter`** has a line for each document of the spine.
  The result is `whole`, `cut short` or `refused` with a reason, or `no document`.
  `left out` is the number of things that the importer omitted from the chapter, and `dropped` is the number of blocks that begin with a drop cap.
  `directory` is the checksum of the directory of the chapter's segment.
- **`none of the book's`** counts pictures that a chapter shows but the book does not have.
  `standing by themselves` counts pictures that are not in a line of text.
  `sizes read` counts pictures whose size the importer read from the picture's file.
- **`rules left out`** counts style rules that a chapter could use but that did not fit in the table.
  If the table had no room for all of the book's rules, one more line reports how many chapters kept only the rules that they can use ([More rules than the table has room for](chapter-import.md#more-rules-than-the-table-has-room-for)).
- **`read back`** has the length of the bundle, the checksum of its chapters' records, and the checksum of everything after its first page.
- **`characters`** is the number of characters that the book uses, and the number of rows of 256 that contain them.
  `and more with no room` follows if a chapter or the book has more rows than the check can keep.
  If the device has a fonts image, the line also reports how many of the characters a page draws, and how many of those no face has.
  `whose faces were not all read` follows if the check could not map a face.

## Comparing a device with the desktop

`bn-bundle figures` prints the lines that do not depend on the device, in the same words as the check.
Build the bundle of the same EPUB on a computer, and compare the lines with the device's log:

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

If both checksums on the `read back` line match, the two bundles have the same bytes after the first page.
The first page differs, because it records the program that built the bundle and the EPUB's modification time.
A card and a computer report that time differently.

Add `--fonts IMAGE` to compare the characters with a fonts image, as a device with that image does.

`bn-bundle import` prints each chapter's drop caps, steps, and pictures, and the memory used.
`rules_used` must match the size that the check logs for the table of rules.
`parser_used` is smaller on a device, because the parser's memory depends on the size of a pointer.

## Metrics and trace

- `import_check` is 1 if the run passed, and 0 if it failed.
- `import_chapter_us` is the average time of an imported chapter, over all the books.
- `import_longest_step_us` is the longest step of the importer.

The trace has a span for the run (`reader/import_check`) and for each book (`reader/import_check_book`).

## Tests

```
./build/host/tests/checks_tests --gtest_filter='ImportCheck.*'
ctest --preset host -R e2e.ImportCheck
```

`e2e.ImportCheck` runs the check in the desktop application, and compares its bundles and its log with those of `bn-bundle`.
`e2e.CorpusCosts` compares what the check counts for the books in `corpus/` with a baseline ([Import and layout costs](costs.md)).
