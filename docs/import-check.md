# Importing books on a device

A book is read from one file on the card, its [bundle](bundle.md), which is made from the EPUB once and then added to a chapter at a time ([Importing a chapter](chapter-import.md)).
A firmware built with `-DBN_IMPORT_CHECK=ON` does that to every book on the card, says what it cost on the device, and says of each bundle enough to show that it is the one a computer makes of the same book: at start, and again at each press of the Power button.
(On the desktop, set `BN_IMPORT_CHECK`, with `BN_STORAGE` naming the folder that stands for the card.)
It goes with none of the other checks, and it is the one check that writes books' worth to the card: a bundle for each book.

```
tools/idf --device x4 -DBN_IMPORT_CHECK=ON build flash
./build/host/tools/trace/bn-trace | tee import.log
tools/idf --device x4 -DBN_IMPORT_CHECK=OFF build flash     # back to the normal firmware
```

The bundles are made in the card's `/imported` folder, which the check makes if it is not there.
`-DBN_IMPORT_CHECK_FOLDER=/pages` (on the desktop, `BN_IMPORT_CHECK_FOLDER`) has them made in another folder: in `/pages` they are where the [pages check](pages-check.md) looks for bundles, which then goes through every book the card has.
A bundle of the same name already in the folder is made again from nothing; nothing else in the folder is touched, and no book is.

What it does (`reader/import_check.h`).
The books are found as the [book check](book-check.md) finds them: every file ending in `.epub` in `/books` and in each folder of it, one level down and no further; or in the top directory and its folders, if there is no `/books` or no book in it.
For each book:

1. **Opened.**
   The file is opened as a reader opens it, twice, and its package read.
2. **Made.**
   Its bundle is made: the book's strings, its spine, its pictures and its table of contents, with every chapter not yet imported.
   The bundle is named for where the book is under the directory the books were looked for in, with a `-` for each `/` and `.bundle` for `.epub`: `/books/core/a.epub` is `core-a.bundle`.
3. **Imported.**
   The bundle is opened to be added to, and each document of the spine imported and committed, in order.
4. **Read back.**
   The bundle is closed, opened again as something that only reads it would, and read: its four tables against their checksums, every chapter's record, which have to be the records that were committed, and then every byte of it after its first page.
5. **Its characters.**
   The characters its chapters use are gathered from each imported chapter's page of characters ([A chapter's bytes](segment.md)), and where the device has a fonts image, set beside it: of the characters a page draws, those no face of the image has (`layout/font_coverage.h`).
   A character counts if it is no control character and not one that is never drawn, such as a soft hyphen; a face has it if it has a glyph for it, whatever the face's role, style or size.
   The faces are looked in one at a time, each mapped while it is and then let go.

It does the first three, and opens the bundle again, with the [book importer](book-importer.md), whose steps are its steps.

The parser, the table of a book's rules and the package reader are given what the device's budget gives them ([What a device gives an import](memory-budgets.md)): 24,576 bytes each on a device without PSRAM, as an X4 and an X3 are, and more on one whose heap has PSRAM, as a T5's has.
That is what `bn-bundle import` gives them when `BN_DEVICE` names the device, so that a document refused for want of memory is refused in both.

What it finds goes out as log text, a line at a turn so that the serial line is not given more than it holds.
Over two of the books in `corpus/` (Alice's Adventures in Wonderland and Hamlet), on a desktop:

```
import check: every EPUB under /books made a bundle in /imported, every chapter imported; the parser has 24576 bytes, the table of rules 24576, the package reader 24576.
book 1: 189249 bytes, /books/alice.epub
book 1: bundle: 15 documents, 1 picture, 16 entries of the contents; package 5ff7b0c8, directory 82e8550c.
book 1: opened in 0 ms, reading 0 ms in 7 reads of 18 KB; the package took 696 bytes.
book 1: made in 0 ms, reading 0 ms in 5 reads of 13 KB, writing 0 ms in 5 writes of 20 KB, 0 ms in 1 sync; 1 of its pictures in the book, found in 1 pass.
book 1: its bundle is /imported/alice.bundle
book 1: chapter 0: whole, 1 block, 1 character, 131 bytes, 0 left out, directory 34ae8edd; 0 dropped, 40 steps, 0 ms, the card 0 ms of it.
book 1: chapter 1: whole, 39 blocks, 1327 characters, 4769 bytes, 0 left out, directory 87597129; 0 dropped, 49 steps, 0 ms, the card 0 ms of it.
...
book 1: chapters: 15 whole, 0 cut short, 0 refused, 0 no document; 879 blocks, 168838 characters, 0 left out; segments of 236689 bytes.
book 1: 0 blocks begin with a dropped capital; the importer took 725 steps; 1 picture, 0 of them none of the book's, 1 standing by themselves; 1 size read.
book 1: imported in 12 ms, reading 0 ms in 80 reads of 320 KB, writing 1 ms in 96 writes of 295 KB, 2 ms in 30 syncs.
book 1: the longest chapter, 6, took 1 ms; the longest step of the importer 144 us.
book 1: memory: the parser 12544 bytes at the most, the table of rules 2217 (0 rules left out), the names of its sheets 38.
book 1: read back: 257024 bytes; records 319b8455, bundle 410bbb7f.
book 1: read back in 1 ms, reading 0 ms in 99 reads of 394 KB.
book 1: characters: 91 in 3 rows.
book 2: 650898 bytes, /books/hamlet.epub
...
import check: 2 books, 27 documents: 27 whole, 0 cut short, 0 refused, 0 no document; 5614 blocks, 345783 characters.
import check: opened in 1 ms, made in 0 ms, imported in 35 ms, 1304 us a chapter imported, the longest 4 ms; read back in 2 ms.
import check: importing, the card: reading 2 ms in 162 reads of 647 KB, writing 3 ms in 272 writes of 932 KB, 4 ms in 54 syncs.
import check: memory: the parser 12544 bytes at the most, the table of rules 4135 (0 rules left out), the package reader 696; bundles of 856 KB.
import check: passed.
import check: the longest step: 430 us, opening a book.
```

Of each book it says, once the bundle is made, what the bundle's first page says of the book (its documents, its pictures, the entries of its contents, the checksums of its package and of the EPUB's directory, and after them `Amiss:` with the bits of what was amiss with the book when the bundle was made, if anything was: 1 for a table of contents that is not the whole of the book's, 2 for a package file that went wrong after its spine), what opening the book cost and what making the bundle cost, and where the bundle is.
Then a line for each document of the spine: what became of it (whole; cut short or refused, and why; or no document), and of one that was imported its blocks and characters, the bytes of its segment, how many things were left out of it and the checksum of its segment's directory; and after the semicolon what only importing knows, how many of its blocks begin with a dropped capital, how many steps the importer took, and how long it took with the card's share of that.
Then the chapters together; the dropped capitals and the steps together, with the pictures the chapters show (all of them, those that are none of the book's, those that stand by themselves, and those of the chapters' directories whose size was read from their files); what importing cost; the chapter that took longest and the longest step of the importer; how much the book used of the parser's memory, of the table of rules and of the room for the names of its sheets; and the bundle as it was read back: how long it is, the checksum of its chapters' records as they are in the file, and the checksum of all of it after its first page; and its characters, how many and in how many rows of 256 (with `, and more with no room` where a chapter or the book had more rows than are kept), and with a fonts image how many of them a page draws and how many of those no face has (with `, whose faces were not all read` where a face could not be mapped).
(The first page says when the EPUB was last written, which a card and a computer do not say alike, and what made the bundle.)
Each cost is the time the part took, and of that the card's: reading (opening a file is in it), writing and syncing.
Reading the characters back is part of reading the bundle back.

`bn-bundle figures` says of a bundle what the check says of it that does not depend on the device, in the same words, so that a bundle made on a computer can be set beside what a device said of its own; with `--fonts IMAGE`, its characters beside that fonts image, as a device with that image in its fonts partition says them.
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

Where the two checksums agree, the device's bundle is the computer's in every byte but its first page; and the lines `bn-bundle import` prints have each chapter's dropped capitals, steps and pictures, and the memory used (`parser_used`, which goes by the size of a pointer and is smaller on a device, and `rules_used`).

The run passes if there was a book, and every book found was opened, its bundle made, every chapter committed, and the bundle read back as it was written.
A document that is cut short or refused is the book's own affair, as it is for `bn-bundle import`, and fails nothing.
A book that fails is said with why, the books after it are still imported, and what was made of its bundle is taken off the card again; a card with no book fails the run, and so does a folder for the bundles that cannot be made.

It is also in the metrics (`import_check=1` if it passed; `import_chapter_us`, what a chapter that was imported took over all the books; and `import_longest_step_us`, the longest step of the importer) and in the trace (`reader/import_check`, and `reader/import_check_book` for each book).

It works for about 20 ms each turn and then lets the application carry on.
A step of it is one call into what is being checked: a step of the package reader, of the bundle's maker, of the importer or of a commit, a table checked, sixteen chapters' records or 4 KB of the bundle read back; or a line of what it found.
The check is 43 KB on the device, 39 KB of it its importer's: most of it the pages a book's files and its bundle are read and written through, and what a book's style sheets are gathered in.
Without PSRAM it takes 134 KB more from the heap in pieces of its own, none larger than 32 KB: the inflater's window (32 KB), the parser's memory, the package reader's and the table of rules' (24 KB each), what the importer works in (25 KB) and what it keeps a chapter's characters in (4 KB).
With PSRAM the parser's, the package reader's and the table of rules' are 256 KB together, and come from PSRAM.
So the device's heap need give it no block larger than its own 43 KB ([The largest block the heap can allocate](checks.md#the-largest-block-the-heap-can-allocate)); if a piece cannot be had, the check does not run, and the device says there is not the memory for it.
What reads the pictures' sizes is 20 KB more, apart from it too.
If that cannot be had, no size is read, and each book says none was.

What it does not say: what a chapter's pages cost, which is the [pages check](pages-check.md)'s to say of the bundles this makes; nor what a picture's size costs to read, or a link to follow, which importing does not yet do.
`e2e.ImportCheck` runs the check in the desktop application over books the test makes, among them one whose documents end in each way a document can and one whose table of contents goes wrong part of the way through, and holds each bundle to the one `bn-bundle make` and `bn-bundle import` make of the same book, byte for byte after its first page, and each line the check said to `bn-bundle figures` and to what `bn-bundle import` printed.
What the check counts of the books in `corpus/`, the times and the memory used left out, is kept in a baseline that `e2e.CorpusCosts` holds every change to ([What the real books cost](costs.md)).
