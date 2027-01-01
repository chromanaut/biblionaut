# The bundle

Biblionaut imports each book into one file on the SD card, called a *bundle*, and shows the book's text from that file.
The pictures stay in the EPUB ([Page pictures](page-pictures.md)).
To show a chapter directly from its EPUB, the firmware would have to decompress the chapter, parse its XML, and apply its style sheets.
An ESP32-C3 device, such as the Xteink X4, needs several seconds to do this for a long chapter.
The [chapter importer](chapter-import.md) does that work once for each chapter and stores the result in the bundle.

The importer adds one chapter at a time, often while someone is reading the book, and the device can lose power at any moment.
The format is therefore built around one guarantee: a power loss costs at most the chapter that the importer is adding.

Two headers in `epub` define a bundle:

- `bundle.h` defines the file as a container.
  `BundleMaker` creates it, and `Bundle` opens it, reads it, and adds chapters to it.
- `book_bundle.h` fills a new bundle from an EPUB, before any chapter is imported (`BookBundler`).

The container stores each chapter as a run of bytes, called a *segment*, which it does not interpret.
[Segments](segment.md) describes the contents of a segment.

## The file

```
0          header page       4,096 bytes
4,096      tables            strings, spine, pictures, contents, and paths
A          slot 0            a whole number of pages
A + S      slot 1            the same size
A + 2S     segments          each starts on a multiple of 512
```

A page of the file is 4,096 bytes, numbers are little-endian, and checksums are CRC-32, as in a ZIP file.
`epub/src/bundle.cpp` defines the offset of each field.

- **The header page** identifies the EPUB that the bundle was made from, and holds the position of every other part and a checksum of each table.
  Its last four bytes are its own checksum.
- **The tables** hold facts about the book that the firmware would otherwise have to read from the EPUB each time, such as its title and the position of each chapter's file ([Making a bundle from a book](#making-a-bundle-from-a-book)).
- **Each slot** holds a record for every document of the book's *spine*, the EPUB's list of its documents in reading order.
  Biblionaut treats each of these documents as a chapter.
  A chapter's record holds its state (`ChapterState`), the position of its segment, and figures such as its number of characters.
  The slot also holds a sequence number, the offset where the segments end, and a checksum.
  Of the slots that match their checksums, the slot with the higher sequence number is *in force*, and `Bundle` ignores the other slot.
  In a new bundle, both slots record that no chapter is imported.
- **The segments** follow one another in the order in which the importer added them.

`BundleMaker` writes the header page and the tables when it creates the bundle, and nothing changes them afterward.

When you change the bytes that a bundle or a segment holds, raise `kBundleFormat`.
`Bundle` rejects a file of any other version (`kOtherVersion`).
When the reader next opens the book, the book viewer makes the bundle again if the EPUB is still on the card, and imports the chapters again.
When you change what the importer writes but not the format of the bytes, raise one of the importer's versions instead, which the header page also records ([The versions](chapter-import.md#the-versions)).

## Adding a chapter

The importer writes a chapter's segment where the segments end (`DataEnd()`), and then commits the chapter with a record that holds the segment's position (`BeginCommit()`).
A commit has three parts:

1. Pad the segment with zeros to the end of its last 512-byte sector, and sync the file.
   A chapter without a segment, such as one that the importer could not read, skips this part.
2. Write the slot that is not in force, as a copy of the slot in force with the chapter's new record and the next sequence number.
3. Sync the file again.

After that, the new slot is on the card, and it is in force because it has the higher sequence number.
If the power fails earlier, the card may hold only a part of the new slot, which then does not match its checksum.
In that case, the other slot is still in force.
It does not record the new segment, so the importer writes the next segment in the same place.

Three rules make this safe, and a change to the format must keep them:

- **The card stores a whole segment before a slot records it.**
  Until the code syncs the file, a card may store the bytes written to it in any order.
  Without the first sync, a power loss could leave a slot that records a segment the card never stored.
- **The card stores a new slot before the next commit writes over the other slot.**
  Without the second sync, a power loss could leave neither slot complete.
- **Nothing committed shares a 512-byte sector with anything written later.**
  A card writes whole sectors, and an interrupted write can leave any bytes in them.
  So the slots start on page boundaries, and each segment starts on a sector boundary and is padded to the end of its last sector.

The importer can commit a chapter more than once.
If a reader is waiting for a page of a long chapter, the importer can first commit only the start of the chapter, as far as that page needs (`ChapterState::kStarted`), and commit the whole chapter later ([The start of a chapter](chapter-import.md#the-start-of-a-chapter)).
The later commit replaces the chapter's record and leaves the first segment in the file, so code that has the start open can continue to read it.
The bundle does not use the space of the first segment again.

### The size of a commit

A slot takes one page for a book of up to 46 documents, but about 180 KB for a book of 2,000.
The first commit after `Bundle` opens the file copies the whole slot.
At that point, the slot that the commit overwrites can hold anything, such as the remains of an interrupted commit.

After that commit, the two slots differ only in what the commit changed.
So each later commit writes only the pages of the older slot whose bytes have to change: the first and last pages, the pages that hold this chapter's record, and the pages that hold the record that the previous commit changed.
These are at most six pages, however long the book is, because a record can lie across two pages.
The commit computes the checksum of the new slot from the checksum of the slot in force and the bytes that change (`core::Crc32Change`), and so does not read the rest of the slot.

Keep a bundle open between chapters, as the book viewer and `bn-bundle import` do, because the first commit after each opening copies the whole slot again.

### Wrong bytes from the card

A card can return wrong bytes from a read without reporting an error, and a commit copies pages that it reads from the card:

- **A commit that copies the whole slot detects wrong bytes.**
  It computes the checksum of the pages that it reads, and compares the result with the checksum of the slot in force, which `Bundle` keeps in memory.
  If the two differ, the commit fails (`kStoreFailed`) before it writes the new slot's checksum, so the slot in force does not change.
- **A commit that writes only some of the pages does not detect them.**
  The slot that it writes then does not match its checksum, so the next opening uses the other slot, and the importer imports that one chapter again.
  Before that opening, another commit can copy the wrong bytes into the other slot, or a power loss can interrupt that commit.
  Then neither slot matches its checksum, and the viewer makes the whole bundle again.

A commit could detect every wrong read only by reading the whole slot, which would make every commit of a long book as slow as the first.
The format accepts the risk instead, because the viewer can make the bundle again from the EPUB.

## Opening and reading

When `Bundle` opens a file, it checks the header page, and then the slot with the higher sequence number.
It verifies the checksum of each, and rejects values that cannot be valid, such as a segment that extends past the end of the segments.
If that slot fails, `Bundle` checks the other slot.
It does not read the tables.
The [book shelf](book-shelf.md), the class that finds the books on the card and opens their bundles, checks the tables when the reader chooses a book (`BeginCheck()`).
It does not check them when it opens the bundle again after an import.

The checksums show whether a bundle has to be made again, but no code relies on them for memory safety.
`Bundle` checks every offset and length before it uses one, so opening or reading a file ends in a `BundleStatus` whatever the file holds.

Opening, checking a table, and committing all run in steps, so that the firmware's loop keeps running however long the book is.
A call such as `BeginCommit()` starts the work, and the caller then calls `Step()` until it returns false.
A step reads at most one page, writes at most one, and syncs at most once.
In a [trace](diagnostics.md), the span `epub/bundle_commit` covers a whole commit.
Inside it, each step has its own span: `epub/commit_fill`, `epub/commit_sync_segment`, `epub/commit_copy`, or `epub/commit_sync_slot`.
The trace therefore shows which step the card delayed.

## Making a bundle from a book

`BookBundler` makes a bundle from an EPUB once the [package reader](package.md) has read the book's package file, which lists the title, the files, and the reading order.
It writes the tables through `BundleMaker` and imports no chapter, so a reader who opens a new book does not wait until the whole book is imported.

| Table | Contents |
|---|---|
| Strings | The title, the first author, the language, and the identifier. Each is a two-byte length and then the text |
| Spine | A 24-byte record for each document, in reading order: the position of its file in the EPUB (`ZipEntry`), the file's type, a mark if the spine lists it as part of the main text (*linear*), and a mark if the EPUB contains the file |
| Pictures | A 24-byte record for each picture in the EPUB's list of its files (the *manifest*), in the manifest's order: the same facts, with a mark for the book's cover instead of the mark for *linear*. The chapters refer to a picture by its index in this table |
| Contents | The entries of the table of contents: depth (1 byte), length of the fragment (1), document (2), length of the label (2), the fragment (the id that the entry points to), and the label ([The index of the contents](contents-index.md)) |
| Paths | A hash of the path of each document and each picture, by which the importer finds what a link or an `img` element names ([Resolving a path](chapter-import.md#resolving-a-path)), and a bit for each document, set if it is not linear |

**Work per step.**
Call `Begin()` and then `Step()` until the build ends.
Each step looks up at most `kEntriesPerStep` spine or picture records.
Only the first lookup can read storage.
For later records, the [ZIP buffer](zip.md) must hold the fixed header for spine entries and both the header and name for pictures.
If the records would fill the output page, `BookBundler` yields before writing it.
Otherwise it can pass the records to `BundleMaker` in the same step.
After computing the directory checksum, it yields before opening the table of contents.

**The order of the work.**
The spine and the manifest each have their own order, and the EPUB's ZIP directory lists the files in a third order.
Finding one file by its name can require a read of the whole directory, so `BookBundler` does not look the files up one at a time.
Instead, it fills a page with the records of up to 170 files during one pass over the directory, writes the page, and continues with the next 170 files.

**The EPUB that a bundle belongs to.**
The header page records the EPUB's size, the time it was last written, and a checksum of its ZIP directory (`ZipDirectorySum`).
The directory holds the name, the size, and the checksum of every file in the EPUB, so its checksum changes when any of the files changes.
When the reader chooses the book, the shelf compares the size and the checksum, but not the time, and the viewer makes the bundle again if either differs ([The book shelf](book-shelf.md)).

**A damaged table of contents** does not stop `BookBundler`.
The bundle then holds the entries that `BookBundler` could read, and its header page records that some are missing (`amiss`).
If the card fails while `BookBundler` reads the table of contents, `BookBundler` fails instead, because another attempt may read all of it.

`BundleMaker::Begin()` leaves the file untouched so the caller can yield after creating it.
The first `BeginTable()` writes a page of zeros to reserve the header.

**An interrupted creation** leaves a file without a header page (`kNotBundle`), because `BundleMaker` writes that page last.
`BundleMaker` syncs the file only once, after that page, so a power loss at the very end can leave the header page on the card, but not everything that `BundleMaker` wrote before that page.
A checksum then fails (`kDamaged`), either when `Bundle` opens the file or when the book shelf checks the tables.
In all these cases, the viewer makes the bundle again.

## The tool

`bn-bundle` makes a bundle on the desktop and prints what it holds:

```
./build/host/tools/bundle/bn-bundle make book.epub book.bundle
./build/host/tools/bundle/bn-bundle import book.epub book.bundle 0
./build/host/tools/bundle/bn-bundle info book.bundle
./build/host/tools/bundle/bn-bundle card-path /books/book.epub
```

`make` imports no chapter, and `import` adds one or all of them ([Importing a chapter](chapter-import.md#the-tool)).
`card-path` takes the path of an EPUB on a card, and prints where the firmware keeps the book's bundle and the reader's place in the book ([Saved places](place-file.md)).
`info` prints the header page, the tables, and the slot in force:

```
format: 12
text rules: 16
importer: 17
made by: bn-bundle
epub: 2099 bytes, written 1795000000, directory a0daf6bd
package: 78364a7e
amiss: -
title: A Small Book
...
spine: 3
+ xhtml 930 151 7d3fc9f1
...
- xhtml 1251 155 9178d0bf
pictures: 3
png 1418 508 6c9822e7
jpeg 1476 703 9dfd7ed8 cover
?
contents: 3
0	0	-	One
1	0	part-2	A part of it
...
slot: sequence 3, 4096 bytes, segments from 16384 to 16896
chapters: 2 not imported, 1 whole, 0 cut short, 0 no document, 0 refused, 0 started
chapter 0: whole, 2 blocks, 8 characters, 0 left out, 233 bytes at 16384, directory of 56 at 177 29d3e7b7
tables: ok ok ok ok ok
```

A line of the spine or the pictures gives the kind of file, the offset of its header in the EPUB, its size, and its checksum.
`+` marks a linear document, `-` marks any other document, and `?` marks a file that the EPUB does not contain.
A line of a chapter gives its state, its number of blocks (paragraphs, headings, and the like), and its length in characters (each byte of UTF-8 text counts as one).
Then it gives how many things the importer left out, and where the chapter's segment and the segment's directory are ([Segments](segment.md)).

## Tests

```
./build/host/tests/epub_tests --gtest_filter='Bundle*:BookBundler.*'
ctest --preset host -R e2e.BundleTool
```

`tests/unit/epub/bundle_test.cpp` tests the guarantee against power loss.
One test creates a bundle and adds chapters, and repeats this for each change that the work makes to the card, with the power cut at that change.
It does this for cards that keep all, some, or none of the bytes written since the last sync.
After each cut, the test requires every committed chapter to be in the bundle.

`e2e.BundleTool` compares the bytes of a bundle with what Python reads from the same EPUB, and `tools/check-books.py` does the same for a folder of real books.
The fuzz targets `bundle` and `book_bundle` read damaged files ([Fuzzing](fuzzing.md)).
