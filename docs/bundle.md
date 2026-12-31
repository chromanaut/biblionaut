# The bundle

Biblionaut imports a book once, into its own file on the card, called a *bundle*, and afterwards reads the book from that file.
`epub/bundle.h` implements the bundle as a container: what it writes once when it creates the bundle, the record it keeps of each chapter, and how it adds a chapter so that a power loss at any moment loses no chapter added earlier.
The container treats a chapter's bytes as a plain run of bytes, called a *segment*, and the chapter's record holds the segment's position.
[Segments](segment.md) describes what those bytes contain.
`epub/book_bundle.h` builds a book's bundle from its EPUB, with no chapter imported ([A bundle made from a book](#a-bundle-made-from-a-book), below).
`epub/chapter_import.h` imports a chapter from a book ([Importing a chapter](chapter-import.md)).
The book viewer reads a bundle to show the book ([The book viewer](book-viewer.md)), and the pages check and `bn-pages` lay out its chapters in pages ([A chapter in pages](pages.md)).

```
0          the header page                4,096 bytes
4,096      the book's five tables         one after another: strings,
                                          spine, pictures, contents, paths
A          slot 0                         a whole number of pages
A + S      slot 1                         the same size
A + 2S     the chapters' segments         each begins on a multiple of 512
```

Numbers are little-endian.
A checksum is a CRC-32, the one a ZIP file uses.

**The format's version** is `kBundleFormat`, 12, stored in the header page.
Any change to what a bundle or a segment holds, byte for byte, raises it.
Opening a bundle of another version fails with `kOtherVersion`, and the bundle has to be rebuilt from its EPUB: no code reads an older version.

- **The header page and the tables**: the container writes them when it creates the bundle, and never again.
  The header page records which EPUB the bundle was built from (its size, when it was last written, and the checksum of its ZIP directory), how many documents and pictures the book has, where the tables, the slots, and the segments are, and each table's checksum.
  Its last four bytes are the checksum of the rest of the page.
  The spine table and the pictures table hold a 24-byte record for each file: where the file is in the EPUB, as `ZipEntry` describes it, and two bytes whose meaning the code that fills the table defines.
  The paths table holds 6 bytes for each document and each picture, and a bit for each document (`BundlePathsBytes()`), and a header that gives it any other size is damaged.
  The container treats that table's bytes, and the other two tables, as plain bytes.
- **A slot** holds an 88-byte record for each document of the spine.
  The record holds the chapter's state (not imported, imported whole, imported and cut short, not a document, refused because it could not be read at all, or started), where its segment is, where the segment's directory is within the segment and the directory's checksum, how many blocks and characters the chapter has, its text counted by class of font family, and which rows of 256 characters it uses.
  Besides the records, a slot holds a sequence number, the offset where the segments end, and a checksum of the slot.
- **A started chapter** has only its first blocks in the bundle, because the importer stopped there for a reader who was waiting for the chapter's first page ([The start of a chapter](chapter-import.md#the-start-of-a-chapter)).
  Its segment can be read as any other can.
  The slot's totals (`Bundle::Totals()`) count the chapter among those that are not imported, and leave its characters out of the book's, but they count its text by class of font family.
  When the importer later imports the whole chapter, it writes a new segment, and the commit replaces the record.
  The segment of the start stays in the file, unused.
- **Two slots, written in turn.**
  To add a chapter, the caller writes its segment where the segments end; the commit then pads the segment with zeros to the end of its last sector and syncs.
  It then writes the slot that is not the newer one, as a copy of the newer slot with that chapter's record changed and the next sequence number, and syncs again.
  Opening chooses the slot with the higher sequence number that passes its checksum.
  So if the power fails before the new slot is complete, the other slot remains, and that slot does not record the new segment: the segment's bytes lie past the end that slot records, and the next segment overwrites them.
  At most the chapter being added is lost.
- **After the first commit, a commit writes only the pages that change.**
  The first commit after the bundle is opened copies every page of the newer slot, since the older slot may hold anything, such as what a commit cut short left there.
  After a commit, the older slot is the newer one as it was before that commit, and the bundle knows which record that commit changed.
  So each later commit writes only the pages in which the two slots will differ.
  These are the first page, with the sequence number and the segments' end, and the last, with the checksum.
  They also include the page or two that hold the chapter's record, and the page or two that hold the record that the last commit changed.
  That is at most six pages, however many documents the book has.
  The commit computes the new checksum from the old one and the bytes that change (`core::Crc32Change`), without reading the rest of the slot, since a CRC is linear in the bytes it covers.
  Either way, the slot ends up with the same bytes.
  A commit takes the older slot to be as the bundle's own last commit left it, so nothing else may write the file while a bundle has it open.
- **A commit does not read a page that the bundle holds.**
  Between pieces of work, the bundle's page of memory holds the page of the slot in force that the bundle read or wrote last: the slot's last page after opening, and after a commit the page that the commit wrote last.
  A commit takes the chapter's current record from that page where the page holds all of the record, and copies that page to the other slot without reading it.
  A commit that writes only the pages that change writes that page first, where it is one of them, and then the others in the slot's order.
  The order makes no difference to the slot, which passes its checksum only once the commit has written every page that changes.
  Where the page in memory does not hold the chapter's current record, the commit reads the record through the file's buffer ([Storage](storage.md)), and then copies that page of the slot from the buffer.
  So a commit to a slot of one page (a book of up to 46 documents) reads nothing from the card.
  A later commit to a longer slot reads one page fewer than it writes, where the page in memory is one of them and the chapter's record lies in one page.
  A commit pads a segment from a constant sector of zeros, not from the page.
  A check of a table reads the table into the page, so the commit after it reads every page that it copies.
- **A read that returns wrong bytes never becomes a slot that passes its checksum.**
  A card can return wrong bytes from a read without reporting an error.
  A commit that copies every page computes the new slot's checksum from the bytes it reads, so it also computes the checksum of the slot in force as it reads it.
  Before it writes the last page, which holds the new checksum, it compares the two: the slot in force must have the checksum that opening found or that the last commit wrote.
  If they differ, the commit ends in `kStoreFailed` and the bundle closes, as after any other failed read.
  The commit does not write the page that holds the new checksum, so the other slot does not match its checksum, or, where a slot is a single page (a book of up to 46 documents), keeps its older bytes and the checksum that matches them.
  Either way, opening the bundle again finds the slot in force as it was.
  The check costs no card I/O, only the checksum of each page the commit reads, which is the work opening does for each page.
  A commit that copies only the pages that change computes the checksum from the changes, so wrong bytes in a page that it copies leave a slot that does not match its checksum.
  Such a commit cannot detect them, and ends in `kOk`.
  Opening the bundle again uses the other slot, without that commit's chapter.
  Until then the bundle takes the damaged slot to be the one in force, and if the next commit copies the wrong bytes into the other slot as well, both slots fail and the bundle must be rebuilt.
  The book viewer adds each chapter it imports to the bundle that its shelf keeps open while the book is open ([The book viewer](book-viewer.md)), and `bn-bundle import` and the import check keep one bundle open for all the chapters they import, so each copies the whole slot only at its first commit after opening the bundle.
- **Nothing committed shares a sector with anything written later.**
  A card writes whole sectors of 512 bytes, and a write that is interrupted may leave any part of them.
  So the slots begin on page boundaries and are written in whole pages, and every segment begins on a sector boundary and is padded to the end of its last sector before it is committed.
- **Created in one pass, with the header page last.**
  The caller passes `BundleMaker` the tables in their order, and then the description of the book, which is only complete once the tables are written (how many entries the table of contents produced, for example).
  `BundleMaker` writes both slots with no chapter imported, then the header page, and then syncs.
  Until `BundleMaker` writes that last page, the file does not begin the way a bundle does, and opening it reports that: a bundle whose creation was interrupted is rebuilt.
- **A piece at a time.**
  Opening, committing, and checking a table each start with a call that begins the work, and then the caller calls `Step()` until it reports that there is no more to do.
  A step reads at most one page of the file, writes at most one, and syncs at most once, however many documents the book has.
  A slot is 4 KB for a book of up to 46 documents and 180 KB for a book of 2,014.
  The bundle reads the whole slot when it opens, and writes the whole slot at the first commit after that and at most six pages of it at each later one.
  Each step of a commit is a span in the trace, named for what it did (`epub/commit_fill`, `epub/commit_sync_segment`, `epub/commit_copy` with the page of the slot it copied, `epub/commit_sync_slot`), and the whole commit is the span `epub/bundle_commit`, with the chapter's number.
  With the card's own spans inside them ([Storage](storage.md)), a trace shows which of a commit's steps the card made slow.
- **Memory**: one page of 4,096 bytes that the caller owns, beginning at a multiple of four so that a card's driver can use it directly.
  Between pieces of work the page holds a page of the slot in force (above), so the caller leaves it unchanged while the bundle is open.
  The bundle keeps nothing else of the book in memory: it reads any other record from the file.
- **The book's strings**: `ReadString()` reads them one at a time, into a buffer the caller provides, as much of each string as the buffer holds.
  `ReadString()` reads the length of each string before the requested one, and then its bytes: at most five records.
  A length that runs past the table's end makes the read return `kDamaged`.
  The book viewer, the pages check, and `bn-pages` read the book's language this way, and the language decides which of its text is hyphenated ([Choosing a table by language](hyphenation.md#choosing-a-table-by-language)).
- **What opening checks, and what it does not.**
  Opening checks the header page and the chosen slot against their checksums, and then against what a header and a slot can validly hold: tables that follow one another, slots whose length matches their records, segments that lie within the segments area, and a directory inside its segment.
  Opening also totals the chapters' figures (`Totals()`), since it reads every record anyway.
  It does not read the tables: `Check()` reads a table and compares it with its checksum when the caller requests it.
  The book shelf requests it for each table each time a book is chosen ([The book shelf](book-shelf.md)), since a table records, for example, where each chapter's file is in the EPUB, and the importer relies on that.
- **Bad input**: whatever a file holds, opening it ends in a status: `kNotBundle` (the file is too short, or does not begin as a bundle does), `kOtherVersion`, `kDamaged` (it fails a checksum, or contains values that cannot be valid), or `kStoreFailed`.
  A checksum shows when a bundle has to be rebuilt, but reading a bundle does not rely on its checksums to be safe.
  The fuzz target passes `Bundle` files whose checksums it corrects to match the rest of their bytes.

**Power loss.**
The tests' fake storage loses power after as many changes to the card as a test chooses.
It can also lose power partway through a write: it then writes some of the write's first bytes, and leaves garbage in the rest of every sector that the write would have touched.
Each test also chooses what the card keeps of the bytes written since the last sync: none of them, all of them, only those that overwrote bytes the file already had, or, of those, only the bytes that the last write put there.
A card may keep the bytes written to it in any order until the code syncs it.
One test creates a bundle and commits six chapters to it.
It cuts the power at every change to the card that this involves, in each of those four ways, and cuts the write in progress short in eight ways: about 2,000 cuts.
It does this for a book whose slots are a page each, and for one whose slots are three pages, where the commits after the first write only the pages that change.
After each cut, the file is either not a bundle, which only an unfinished creation leaves, or a bundle in which every chapter is as the last commit that returned left it, or as the commit in progress would have left it, with all of its segment.
The test then commits two more chapters to such a bundle, the second of which writes only the pages that change.
A second test cuts the power twice: first while the card holds a segment whose chapter the bundle does not record yet, and again while the test writes another segment over that one, with the card keeping only its last write.
The sync between writing a segment and writing its slot ensures that a chapter recorded after that has its own segment.

**Tests.**
Beside the power-loss tests, `tests/unit/epub/bundle_test.cpp` checks:

- the bytes of a bundle against the layout above, read with none of the code under test;
- the book's strings, each read by itself, truncated to the buffer given, and reported as damaged where a length runs past the table's end;
- a change to any one byte of the header page or of the slot in force;
- headers and slots that pass their checksums but contain values none should;
- records that lie across two pages of a slot;
- which pages of a slot each commit writes and in which order, which pages it reads from the card, and that a commit that writes only the pages that change leaves the same bytes as one that copies the whole slot;
- that neither a commit to a slot of one page nor a read of a chapter's record reads the card while the bundle holds the page;
- a read of the slot in force that returns one byte wrong, which fails a commit that copies the whole slot, without writing any of the other slot where a slot is a single page, and leaves a commit that copies only the pages that change with a slot that opening passes over (the fake storage inverts the byte in what it returns);
- and that a step stays within one page of work for a book of 2,014 documents.

The fuzz target `bundle` opens a file, checks that the slot in force is the right one, reads its records and the book's strings, checks its tables, commits two chapters to it, the second writing only the pages that change, and opens it again ([Fuzzing](fuzzing.md)).
`tests/fuzz/make_seeds.py`, which shares none of this code, writes its seeds, and each seed opens as what the script wrote it to be.

## A bundle made from a book

`epub/book_bundle.h` (`BookBundler`) fills a new bundle from an EPUB whose package has been read: it writes the five tables, and what the header page records about the EPUB.
It imports no chapter.

- **The strings**: the title, the first author, the language, and the identifier, as the package provides them ([The package](package.md)), each stored as a two-byte length followed by its bytes.
- **The spine**: a record for each document, in reading order, with where its file is in the EPUB, its kind, and flag bits for "in the book's linear reading order" and "the file is in the EPUB".
- **The pictures**: a record for each file in the manifest that is a picture (JPEG, PNG, GIF, or SVG by its media type), in the manifest's order.
  Everywhere else, a picture is identified by its index in this table, which `Package::PictureOf()` computes from a path.
- **The paths**: which document and which picture each path in the book is, as hashes of the paths (`BookPaths`, [Importing a chapter](chapter-import.md#where-a-path-leads)).
  The [book importer](book-importer.md) looks up there what a chapter's links and pictures name, so it does not read the EPUB's package again to import a chapter.
  The table takes 101 bytes at the median of the books in `corpus/`, and 931 at the most.
  The record holds where the file is, its kind, a bit for "the file is in the EPUB", and a bit for the cover.
- **The contents**: the entries of the table of contents the book uses, one after another: the entry's depth, the document it points into, the place within that document, and the entry's title.
  A book without a table of contents has no entries.
  `epub::ContentsIndex` reads an entry by its number ([The index of the contents](contents-index.md)).
  For a book whose table cannot be read, fails partway, or has more than 65,535 entries, the table holds the entries that `BookBundler` could read, and the header page records that they are not all of the book's entries (`amiss`): `BookBundler` still creates the bundle.
- **Which EPUB it is built from**: the EPUB's size, when it was last written, and the checksum of its ZIP directory, computed over the bytes as they are in the file (`ZipDirectorySum`, [ZIP files](zip.md)).
  The directory holds every entry's name, size, and checksum, so any change to the file changes the directory's checksum.
  `Bundle::IsOf()` compares the three values with a file's.

**The spine's records need the entries that the package reader did not keep.**
The package holds where the EPUB's directory describes each document, and not the document's entry ([The package](package.md)).
So `BookBundler` reads the entries again for 170 documents at a time, assembles a page of their records in memory, and then writes it.
It reads a page's entries in the directory's order, whatever the spine's order is, so each page costs at most one reading of the directory: for a book of 2,100 chapters, 72 reads of storage in all where the two orders agree, and 462 where the directory's is random (counted on the desktop).
It computes the package's checksum from the same entries as it goes (`PackageDigest`, `epub/package_digest.h`).

**The pictures are in the manifest's order, but the EPUB lists its files in its own order.**
Looking up each picture by name would read through the EPUB's directory once per picture, and writing each record where it belongs would write part of a sector once per picture.
So `BookBundler` reads through the directory once for every 170 pictures, assembles a page of their records in memory, and then writes it: one pass for a book of up to 170 pictures (a book in `corpus/` has at most 38), and three for a book of 400 pictures.

**A piece at a time**, like everything else: `Begin()`, then `Step()` until there is no more to do.
A step reads no more of the EPUB than a step of the package reader or of the table of contents reader does (five blocks of 4 KB), writes at most two pages of the bundle, and syncs at most once.
Its memory is two pages the caller provides: one for the `BundleMaker`, and one for the files' records and the directory's bytes.
Besides those pages, the object itself is 1.4 KB in a desktop build, most of it the table of contents reader, and less on the device, where a pointer is half the size.

`bn-bundle` runs it on the desktop:

```
./build/host/tools/bundle/bn-bundle make book.epub book.bundle
./build/host/tools/bundle/bn-bundle info book.bundle
./build/host/tools/bundle/bn-bundle card-path /books/book.epub
```

`card-path` prints where the [book viewer](book-viewer.md) keeps the bundle of the EPUB at that path on a card, and then where it keeps the place where the book was left:

```
/.biblionaut/bundles/book~5fd5981e.bundle
/.biblionaut/places/book~5fd5981e.bundle
```

`make` prints how many of each item it wrote, and how many passes it made through the EPUB's directory for the pictures:

```
documents=3 pictures=3 pictures_present=2 contents=3 passes=1 amiss=0 bytes=16384
```

`info` prints what a bundle holds:

- the versions it was built under;
- the EPUB it was built from;
- the strings;
- a line for each document of the spine and each picture, with where the file is in the EPUB as three numbers: the offset of its header, how many bytes it holds, and their checksum;
- each entry of the table of contents, in the form `bn-epub toc` prints one;
- the slot in force;
- how many chapters are in each state;
- and whether each table matches its checksum.

```
format: 1
text rules: 1
importer: 5
made by: bn-bundle
epub: 2562 bytes, written 1795000000, directory cca5fb72
package: 0b438ebd
amiss: -
title: A Small Book
author: A. Writer
language: en-GB
identifier: urn:uuid:5f0c9d2e-1b7a-4c3d-9e8f-000000000001
spine: 3
+ xhtml 1646 37 62e76318
+ xhtml 1731 37 edf29a23
- xhtml 1890 39 3d327cc0
pictures: 3
png 1816 510 b99bdf85
jpeg 1368 680 73d176af cover
?
contents: 3
0	0	-	One
1	0	part-2	A part of it
0	1	-	Two
slot: sequence 2, 4096 bytes, segments from 16384 to 16384
chapters: 3 not imported, 0 whole, 0 cut short, 0 no document, 0 refused, 0 started
tables: ok ok ok ok ok
```

**Tests.**
`tests/unit/epub/book_bundle_test.cpp` builds books in memory and reads every table of the bundle back to compare with them.
It checks that:

- each record of the spine and of the pictures opens the file it describes;
- the spine's records are right for books of one to four pages of them, with the files of the ZIP file in three orders, a file that the spine lists three times, and one that the ZIP file lacks;
- `BookBundler` reads the directory at most once for each of those pages;
- `BookBundler` puts 400 pictures, which the test adds to the ZIP file in reverse order, in the manifest's order, in three passes;
- the table of paths gives each path the document and the picture that the package gives it;
- `BookBundler` still makes a bundle for a book whose table of contents is missing, is not a table, fails partway, or is too long;
- storage that fails before any step, or that fails the reads of any one step, ends the work in a status and leaves no bundle;
- and every step stays within what it may read and write, also where the documents' records are far apart in the directory.

`e2e.BundleTool` (`tests/e2e/bundle_tool.py`) reads a bundle's bytes independently, at the offsets the format defines, and compares them with a reading of the book by Python's `zipfile` and ElementTree (both in `tests/e2e/reference/bundle.py`); `bn-bundle info` must then print what that reading produces, line for line.
`tools/check-books.py` makes the same comparison on real books ([Real books](real-books.md)).
The fuzz target `book_bundle` builds a bundle from whatever book it is given ([Fuzzing](fuzzing.md)).
