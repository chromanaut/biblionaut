# The package

`Package` (`epub/package.h`) reads the two files that describe an EPUB.
`META-INF/container.xml` names the *package file*.
The package file is an XML file, usually with a name that ends in `.opf`, and has three parts:

- the *metadata*, such as the title and the author;
- the *manifest*, which lists the book's files, each with an id, a path, and a media type;
- the *spine*, which lists the ids of the book's documents in reading order.

After `Package` has read a book, it provides:

- **The title, the author, and the language**: the first value of each that is not empty.
- **The identifier**, such as an ISBN or a UUID.
  A package can mark one identifier as unique (`unique-identifier`).
  `Package` returns that identifier, or the first that is not empty if the unique identifier is empty or missing.
  A book may have no identifier, and two books can have the same one.
- **The spine**: for each document, the position of its record in the ZIP file's directory, its kind, and whether it belongs to the main flow of the text.
  The package marks a document outside the main flow, such as a page of notes, with `linear="no"`.
- **The ZIP entries** of the cover, the EPUB 3 table of contents (the *nav*), and the EPUB 2 table of contents (the *NCX*).
  `TocReader` reads the tables of contents ([The table of contents](toc.md)).
- **The pictures**: the count of JPEG, PNG, GIF, and SVG files in the manifest, and the number of the picture at a given path (`PictureOf()`).
  `Package` numbers the pictures in the order of the manifest.

## How Package reads a book

The book determines how long a read takes: its package file can be megabytes long, and its ZIP file can have tens of thousands of entries.
So `Package` works in steps of bounded size.
The caller calls `Begin()`, and then `Step()` until it returns false.
Tools and tests can call `Read()`, which does both.

1. `Package` searches the ZIP directory for `container.xml`, and parses it.
2. It searches for the package file, from the point where the first search stopped, and parses it.
   It records each file of the manifest and each document of the spine.
3. It matches each id in the spine to a file of the manifest, and chooses the cover and the tables of contents.
4. It reads the ZIP directory once from the start, to find the files that it needs: the documents of the spine, the cover, and the tables of contents.
   It compares the name of each entry with the paths of these files, and stops when it has found all of them.

A ZIP file seldom has its files in the order of the package.
If `Package` looked up each file by name instead, each lookup could read the whole directory again.

Each search for the container or package file saves the matching entry for the next step.
The caller can check for input and elapsed time before reading its local header, even when the library shares one file buffer between the directory and entries.

Each step does only one of these:

- It examines up to `kEntriesPerStep` ZIP directory entries.
  Only the first entry can require storage reads.
  The [ZIP reader](zip.md) stops before the next header or name would require another block.
  In the last search, it also makes at most `kComparesPerStep` comparisons between these entries and the paths.
- It reads the local header to open a ZIP entry.
- It parses 1 KB of a file.
- It looks up ids of the spine in the manifest, with at most `kComparesPerStep` comparisons.
- It walks the manifest a few times, to choose the cover and the tables of contents.
  The size of the caller's memory limits the length of the manifest.

A step exceeds `kComparesPerStep` only if a single document or a single entry needs more comparisons.
This requires a manifest or a spine of more than 16,000 items.

If the caller reads the files in blocks of 4 KB (`BlockFile`), a step reads at most five blocks from storage, and usually one or none.

On an X4, opening a book and reading its package takes about 45 ms for a typical book, and up to 0.3 seconds (measured on the device).
The card accounts for nearly half of that, at about 5 ms for each read, and parsing for most of the rest.
Reading in steps takes about a tenth longer than reading in one call, but one call could block the application's loop for several hundred milliseconds.

## Memory

The caller provides a block of memory, and `Package` allocates nothing itself.
A device without PSRAM has little memory, so `Package` stores the manifest as numbers instead of text:

- 16 bytes for each file of the manifest: 48-bit hashes of its id and its path (`NameHash()` and `PathHash()`, `epub/book_path.h`), its kind, its flags, and its first index in the spine;
- 8 bytes for each document of the spine.

A book of 800 files and 400 documents therefore needs 16 KB, however long its names are.

The 8 bytes of a document (`SpineItem`) hold the position of its directory record, instead of a copy of the entry (`ZipEntry`), which needs 24 bytes.
Code that needs the entry reads it with `ZipArchive::ReadEntry()` ([ZIP files](zip.md)).

The caller can lend `Package` a second block, which need not be next to the first.
`Package` puts the first files of the manifest there, and uses the first block for the rest of the manifest and for the spine.
The book importer lends memory that it does not use while it opens a book ([Import memory budgets](memory-budgets.md)).
If the manifest and the spine do not fit, `Package` rejects the book with `kNoMemory`.

After a read, `ForgetFiles()` makes `Package` stop using both blocks, so that the caller can use them for something else.
`Package` keeps the values that it stores in the object itself, such as the title, the language, and the cover.
If the caller needs to look up paths after that, it must first copy their hashes with `CopyPathHashes()`.
`BookBundler` does this for the bundle, the file on the card that holds the imported book ([Resolving a path](chapter-import.md#resolving-a-path)).

`Package` cannot detect two different names that have the same hash, and would mistake one for the other.
For a book of a thousand files, the probability is below one in a hundred million.
A caller that must be certain can read an entry's name from the ZIP file with `ReadZipEntryName()`.

## Paths and media types

`Package` resolves each path in the package file with `ResolveBookPath()`, which the importer also uses for the links in a chapter.
If the manifest lists something outside the book, such as an internet address, `Package` leaves it out.

A path matches an entry's name even if the case of ASCII letters differs, as in `ZipArchive::Find()` ([ZIP files](zip.md)).
This applies to the path in `container.xml`, to the paths in the manifest, and to the paths that a caller passes to `SpineIndexOf()` and `PictureOf()`.
An id must match exactly.

The kind of a file comes from the media type in the manifest (`MediaTypeOf()`), which also recognizes the Open eBook types that EPUB 2 allows, such as `text/x-oeb1-document`.
If the manifest gives no media type for a file, the ending of the file's name determines the kind (`MediaTypeOfPath()`), so that the importer can still import the chapters of such a book.
If the manifest gives an unknown media type, the kind is `other` even if the name ends in `.xhtml`, and the importer imports no text for the file.

## Faulty books

`Package` accepts these faults, because real books have them:

- metadata names with capitals or an unexpected prefix (`dc:Title`);
- an id in the spine that the manifest does not have: `Package` leaves the document out, and counts it (`UnknownSpineItems()`);
- a file that the ZIP file does not have: a document stays in the spine, with `present` set to false;
- two ZIP entries with the same name, or with names that differ only in case, which the EPUB standard forbids: `Package` uses the first;
- a path with percent escapes in `container.xml`;
- an XML error after the package file has listed some of the spine: `Package` keeps what comes before the error (`CutShort()`).

If a fault stops the read, `Status()` describes the fault (`PackageStatus`), and the spine is empty.
The spine is also empty until the last step, so that a caller cannot use a part of a book by mistake.

## Finding the cover

EPUB 2 and EPUB 3 identify the cover in different ways, and some books follow neither.
`Package` therefore looks for four clues (`CoverClue`), the strongest first:

1. **The property of EPUB 3**: the manifest marks a file with `properties="cover-image"`.
2. **The id of EPUB 2**: the `content` of `<meta name="cover">` is the id of a picture in the manifest.
3. **A path instead of the id**: that `content` is the path of a picture in the manifest.
   `Package` resolves the path from the package file's folder, like the manifest's own paths, so the path can start with `./` or contain percent escapes.
4. **A name**: the id or the file name of a picture has a word that begins with `cover`, in any case of ASCII letters, such as `cover.jpg`, `My_Cover-2`, or `coverimage`.

The cover is the file with the strongest clue.
If several files have that clue, the cover is the first of them in the manifest.
The last three clues count only for a picture, because some books give the id of the cover's page.
`Package` uses only the first `<meta name="cover">` whose `content` is not empty.

The fourth clue is a guess, so `Package` limits it:

- An ASCII letter directly before `cover` excludes the word, as in `discover`, `recover`, and `backcover`.
  Letters may follow `cover`, so `coverage.png` counts.
- A picture whose id or file name has the word `back`, such as `back-cover` or `cover-back`, does not count.
- An SVG file does not count, because no screen shows a drawing as the cover, and the manifest may list another picture of the cover after it.
- Folder names do not count.

`Package` does not read the cover's page or the package's `guide`, so it finds no cover in a book that identifies the cover only there.

If you change these rules so that `Package` finds a cover in a book where it found none, raise two versions:

- `kCoverRules`, so that the library looks for a cover again in books whose index record has none ([The library's index](library-index.md#a-cover-that-other-rules-looked-for));
- `kImportVersion`, because the bundle records the cover ([Importing a chapter](chapter-import.md)).

## The title, the author, and the cover alone

The library shows the title, the author, and the cover of a book that the reader has not opened ([The title reader](title-reader.md)).
For this, it calls `Begin()` with `PackageExtent::kNamesAndCover`.
`Package` then stores no files, so it needs no memory from the caller.
It counts the pictures while it parses the manifest, keeps the hash of the cover's path, and searches the ZIP directory for that path only.
The caller can pass the ZIP archive's own `BlockFile` for the entries, because `Package` opens only two entries, and so seldom switches between the directory and an entry.

The title, the author, the cover, and the cover's number (`CoverPicture()`) are the same as in a full read, with these exceptions:

- `Package` also accepts a package file without a spine, or with an XML error after the metadata.
  It then returns the title and the author, but may find no cover.
  If the XML error comes before `Package` has both the title and the author, and before the end of the metadata, the read ends with `kNotPackage`.
  If storage fails, the read ends with `kUnreadable`.
- If the metadata names the cover but comes after the manifest, `Package` finds the cover only if the manifest marks it with the EPUB 3 property.
  `Package` does not store the pictures of the manifest, so it cannot look up the picture that the metadata names.

The language, the identifier, and the other values may be incomplete.

## On the desktop

`bn-epub` runs the same code on the desktop:

```
./build/host/tools/epub/bn-epub info book.epub
./build/host/tools/epub/bn-epub info book.epub --memory 4096
./build/host/tools/epub/bn-epub names book.epub
```

For a small book with a few faults, `info` prints:

```
title: Untidy
author: -
language: -
package: deep/er/package.opf
manifest: 5
cover: -
nav: -
ncx: deep/er/toc.ncx
spine: 4
+ xhtml deep/er/cover.xhtml
+ xhtml ?
+ xhtml deep/er/one.xhtml
- xhtml deep/er/cover.xhtml
unknown: 2
checksum: cd21187e
memory: 224
cost: packages_read=1 packages_failed=0 xml_documents=2 xml_failures=0 xml_stops=0 zip_finds=0 zip_records=16 sd_reads=2 sd_read_bytes=2504 sd_writes=0 sd_write_bytes=0 sd_syncs=0 sd_seeks=0 xml_memory=9536[8752..9536]
```

- A `-` in place of a value means that the book has none.
- Each line of the spine begins with `+` for a document in the main flow of the text, or `-` for one outside it.
  The document's kind follows, and then its path, or `?` if the ZIP file does not have the document.
- `unknown` is the number of ids in the spine that the manifest does not have.
  `bn-epub` leaves the line out if the number is zero.
- `checksum` covers everything above it, but identifies each file by its ZIP entry instead of its name (`epub/package_digest.h`).
  A device's [book check](book-check.md) reports the same checksum for the same book.
- `memory` is the number of bytes of the caller's memory that `Package` used.
- `cost` lists the counters after the read.
  `zip_finds` is zero because `Package` searches the directory itself, and does not call `ZipArchive::Find()`.

`--memory` sets the size of the memory for `Package`.
Without it, `Package` has as much memory as the importer provides on the device that `BN_DEVICE` names, or more than any real book needs if `BN_DEVICE` is not set ([Import memory budgets](memory-budgets.md)).

`names` reads only the title, the author, and the cover, and prints them and the cost.

If `bn-epub` cannot read the file, it prints the reason and exits with 1.

## Tests

```
./build/host/tests/epub_tests --gtest_filter='Package.*'
```

The tests in `tests/unit/epub/package_test.cpp` check every step against the limits on reads and comparisons above, and some also count the entries.
`tests/e2e/epub_tool.py` builds books, and compares `bn-epub` with a second implementation in Python (`tests/e2e/reference/package.py`).
The fuzz target is `package` ([Fuzzing](fuzzing.md)).
