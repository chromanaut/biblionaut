# The package

`epub/package.h` reads the two files that describe an EPUB.
`META-INF/container.xml` names the package file.
The package file (the OPF) lists every file of the book and the order in which its documents are read.
`Package` reads them a piece at a time: the caller calls `Package::Begin`, then calls `Package::Step` until there is no more to do (`Package::Read` does both, for a tool or a test).
When the reading is over, `Package` holds:

- the title, the author, and the language: for each, the first one that is not empty.
  `Package` removes its leading and trailing spaces, tabs, and line ends, and collapses each run of them inside it to one space;
- the identifier: the `dc:identifier` that the package names as its unique one (`unique-identifier`), if that one is not empty, and otherwise the first one that is not empty.
  It is the identifier that the world knows the book by, such as an ISBN or a UUID.
  Two books can have the same one, and a book need not have one;
- the spine, which lists the documents in reading order, each with where the ZIP file's directory describes it, its kind, and whether the book counts it as part of the main flow of the text (`linear="no"` marks one that is not);
- the entries of the cover picture, of the EPUB 3 table of contents (the nav document), and of the EPUB 2 table of contents (the NCX), where the book has them.
  `Package` finds the tables of contents, and `TocReader` reads them ([The table of contents](toc.md));
- how many of the manifest's files are pictures (JPEG, PNG, GIF, or SVG, by the media type that the manifest declares for them), and which of them a path is (`PictureOf()`): `Package` identifies a picture by its index among the pictures, in the manifest's order.
  `Package` stores nothing more for this: `PictureOf()` computes the index when it is called, from the manifest's 16-byte records.
  Where the manifest lists a file more than once, `Package` counts the first of those entries that is a picture.

A file's kind comes from the media type that the manifest declares for it (`MediaTypeOf()`).
`Package` compares the type in any letter case, without the spaces around it and without parameters after it (`; charset=utf-8`), and knows the Open eBook types that EPUB 2 allows (`text/x-oeb1-document`, `text/x-oeb1-css`).
An item that declares no media type has the kind that its file's name ends in (`MediaTypeOfPath()`: `.xhtml`, `.html`, and `.htm` for a document), so that a chapter of such a book is still imported.
An item that declares any other type is of kind `other`, whatever its name ends in, and the importer imports nothing for a spine item of that kind.

How it works:

- **`Package` stores the manifest as numbers, not as text.**
  A book lists its files twice: the package names each file by an id and a path, and the ZIP file has an entry for each path.
  For every file that the package lists, `Package` stores 16 bytes: a 48-bit hash of its id, a 48-bit hash of its path (`NameHash` and `PathHash`, in `epub/book_path.h`), its kind, a byte of flags, and the index of the first document of the spine that is that file.
  A document of the spine occupies 8 bytes more: where its record is in the ZIP file's directory, its kind, and two flags.
  So `Package` reads a book of 800 files and 400 documents in 16 KB, whatever the length of its names.
- **It keeps no entry for a document**, only the place of its record in the directory, because an entry is 24 bytes, and a book of thousands of chapters has to fit on a device without PSRAM.
  Code that needs the entry reads it again with `ZipArchive::ReadEntry()` ([ZIP files](zip.md)), as the code that builds a book's bundle does ([The bundle](bundle.md#making-a-bundle-from-a-book)).
  From then on, the bundle holds each document's entry.
- **It reads the ZIP directory once.**
  After it has read the package, it reads every entry of the ZIP file in the file's own order, hashes the entry's name in the same way, and looks the hash up among the files it wants: the documents of the spine, the cover, and the tables of contents.
  For each entry, it compares the hash with the path of each document of the spine, and with those of the cover and the tables of contents, so an entry costs one walk of the spine, however many ids the manifest gives a file and however often the spine lists it.
  It stops when it has found them all.
  Looking each file up by name instead would read the directory again for every file, because a ZIP file's order is seldom the package's.
- **It works a piece at a time.**
  The book decides how long the whole reading takes, and a book can be built to make it long: a package file of megabytes, a ZIP file of tens of thousands of entries, or one listed file that is missing.
  The book does not decide how long a step takes.
  A step does one of these:

  - looks at 16 entries of the ZIP directory, or at as many as lie in 4 KB of it;
  - parses 1 KB of a file;
  - makes at most 16,384 comparisons among the files of the manifest or the documents of the spine;
  - or walks the manifest a few times, which the block's size bounds.

  Because `BlockFile` reads files 4 KB at a time, a step makes at most five reads from storage, and usually one or none.
  A step stops before the document or the entry whose comparisons would take it past the limit, and `Compares()` returns how many the last step made.
  Only where one document or one entry needs more than the limit by itself, which takes a spine of more than 16,381 documents or a manifest of more than 16,383 files, does a step make more.
  The tests check every step of every reading against the limit.
  `Package` also finds `container.xml` and the package file by walking the directory in such steps, and the second search starts where the first one stopped.
  It does not use the ZIP reader's `Find`, which keeps going until it has an answer.
  Until the last step, the book's documents, cover, and tables of contents are not available: the spine is empty.
- **Paths**: `Package` resolves a path in the package with `ResolveBookPath`, the function that resolves a link in the book.
  `ResolveBookPath` starts from the folder that holds the package file, or from the top of the book for a reference that begins with `/`, follows `..` and `.` (never above the top of the book), decodes `%20` and other percent escapes into bytes, and drops anything after a `#` or a `?`.
  A reference to something outside the book, such as an internet address, is not a file of the book, and `Package` leaves it out.
  A path names the entry whose name is the same but for the case of ASCII letters, as `ZipArchive::Find` matches names ([ZIP files](zip.md)).
  That holds for the container's path to the package file, for the manifest's paths, and for the paths that `SpineIndexOf()` and `PictureOf()` look up for the importer.
  `PathHash` reads each ASCII capital as its small letter before it hashes a path, so a path and a name in another case have the same hash.
  An id is not a path, and must match byte for byte.
- **Memory**: the caller provides a block, and `Package` builds its records in it, files from one end and documents from the other.
  The caller may lend `Package` a second block, anywhere in memory: the first files of the manifest then fill that one, and only the files past them go into the first block.
  The book importer lends it memory that is idle while a book is opened ([Importing a book](book-importer.md)).
  `Package` allocates nothing from the general heap.
  `Package` rejects a book that needs more than it has (`kNoMemory`).
  The caller also provides the parser's memory (`XmlParser`).
  Once the reading is over, the caller can have `Package` forget the records (`ForgetFiles()`).
  Both blocks are then free for another use, and `Package` keeps what it holds in itself, such as the title, the language, and the cover.
  `UseMemory()` gives `Package` memory to read the next book in.
  A caller that needs to look paths up without the package copies their hashes first (`CopyPathHashes()`), 6 bytes for each document and each picture, as `BookBundler` does for the bundle's table of paths ([Importing a chapter](chapter-import.md#where-a-path-leads)).
- **Speed**: on an X4, opening a book and reading its package takes 26 to 301 ms a book, with a median of 43 ms (measured on the device).
  The card accounts for nearly half of the time, at about 5 ms a read, and parsing the package file for most of the rest.
  Matching the spine to the manifest takes a few milliseconds at most.
  With the 24 KB that the book check gives it, `Package` rejects a book that lists 2,384 files after 0.5 s.
  None of that time is spent in one long call: the longest single step of the whole book check took 24.6 ms on an X4, and that step was opening a file, in which the card's file system finds a name in its folder.
  Reading each of the same packages in one call took 8% less time in total, but one call took up to 463 ms.
- **Two names with one hash.**
  Nothing checks a name against the text it came from, so if two different names in one book had the same hash, `Package` would mistake one for the other.
  With 48 bits, that happens to about one book in 500 million, for a book of a thousand files.
  `ReadZipEntryName` reads an entry's name back from the ZIP file, for a caller that needs to be sure.
- **What it tolerates**, because real books do these things:
  - metadata written with capitals or with any prefix (`dc:Title`);
  - an id in the spine that the manifest lacks (left out, and counted);
  - a file that the package lists and the ZIP file lacks (kept, and marked as missing);
  - a path that names a file in another case of ASCII letters than the ZIP file does, as a book made where file names ignore case can have; if the ZIP file has a name in two cases, which the EPUB standard forbids, the first entry counts, as it does for a name that the ZIP file has twice;
  - a cover that the package identifies only by its path or its name ([Which file is the cover](#which-file-is-the-cover));
  - a container that names its package with `%20` in the path;
  - a package that stops being valid XML after its spine (`CutShort()`).
- **Bad input**: `Package` trusts neither file.
  Whatever bytes they hold, reading ends with a status: `kNoContainer`, `kNoPackage`, `kNotPackage` for a package with no documents in its spine, `kUnreadable` for a ZIP file that is damaged where it had to be read, or `kNoMemory`.
  After any of those, the spine is empty.
  The tests read every book in steps and check that each step makes at most five reads from storage, both for the books built to be awkward (five thousand entries, a megabyte of package file, a directory whose records lie 40 KB apart) and for the damaged ones.

## Which file is the cover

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

- An ASCII letter directly before `cover` rules the word out, as in `discover`, `recover`, and `backcover`.
  Letters may follow `cover`, so `coverage.png` counts.
- A picture whose id or file name has the word `back`, such as `back-cover` or `cover-back`, does not count.
- An SVG file does not count, because no screen shows a drawing as the cover, and the manifest may list another picture of the cover after it.
- Folder names do not count.

Raise `kCoverRules`, the version of these rules, when you change them so that `Package` finds a cover in a book where it found none.
Raise `kImportVersion` too ([Importing a chapter](chapter-import.md)), because the bundle records the cover.
The library then looks for a cover again in books whose index record has none ([The library's index](library-index.md#a-cover-that-other-rules-looked-for)).

`Package` does not read the cover's page or the package's `guide`, so it finds no cover in a book that identifies the cover only there.

## The title, the author, and the cover alone

`Begin()` with `PackageExtent::kNamesAndCover` reads only the title, the author, and which file is the cover, for the [library's row](title-reader.md) of a book that has not been opened.
The reading keeps no file of the manifest.
It counts the pictures as it passes them, keeps a hash of the cover's path, and then searches the ZIP directory for that one path, a bounded number of entries in each step.
Each name is the one that a reading of the whole package gives, and so are the cover, its number among the pictures (`CoverPicture()`), and how many pictures there are.

Such a reading needs no memory for the book's files, and the caller can pass the ZIP archive's own file for the entries, because the reading opens only two of them.
It ends well for some files that a whole reading rejects: a package without a spine, and one that stops being valid XML after the metadata.
Such a book has its title and its author, but may have no cover.
The reading also finds no cover if the metadata names one but comes after the manifest, unless the manifest itself marks the cover.
The reading does not keep the manifest's pictures, so it cannot look up the picture that the metadata names.
The reading returns `kNotPackage` where the XML goes wrong before the end of the metadata, and `kUnreadable` where the storage fails.
The language, the identifier, and everything else that `Package` reports are not complete after it.

## On the desktop

`bn-epub` runs the same code on the desktop:

```
./build/host/tools/epub/bn-epub info book.epub
./build/host/tools/epub/bn-epub info book.epub --memory 4096
./build/host/tools/epub/bn-epub names book.epub
```

For a small book with a few faults, it prints:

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

A `-` for the author, the cover, or any of the first lines means that the book has none.
Each line of the spine starts with `+` for a document in the main flow of the text or `-` for a non-linear one, then shows its kind, then the name of its entry in the ZIP file, or `?` where the ZIP file has no such file.
`unknown` (printed only when it is not zero) counts the documents that the spine named and the manifest lacks.
`checksum` covers everything above it (`epub/package_digest.h`), and identifies each file by its entry rather than by its name.
Computing it reads each document's entry from the directory again.
A device's book check reports the same checksum for the same book, so the two can be compared.
`memory` is the number of bytes of the block that `Package` used, and `cost` lists the counters after the reading: here, 16 records of the directory and two reads of the file.
(`zip_finds` counts searches by the ZIP reader's `Find`, which reading a package does not use: `Package` looks for its two files itself, a piece at a time.)
`--memory` limits it to a block of that many bytes, as a device would.
Without it, `bn-epub` uses the package memory of the device that `BN_DEVICE` names, in two blocks as the importer provides it, or a default when `BN_DEVICE` is not set ([Import memory budgets](memory-budgets.md)).
`names` reads the title, the author, and the cover alone, and prints those three lines and the cost.
For a file that it cannot read as a book, `bn-epub` prints the reason and exits with 1.

The unit tests state what `Package` should return for books written for them, in either version of EPUB and with their files in any order in the ZIP file, and for a package file with any one of its bits flipped or cut to any length.
They read a book with its memory divided into two blocks at every place between two files, each block exactly as large as its records: the reading must be the same as in one block, and must fail with four bytes less in either.
They also check that `BookPaths`, over a table at any alignment, gives each path the chapter and the picture that `Package` gave it, once `Package` has forgotten the files and its block is overwritten; that `Package` keeps everything else when it forgets them; and that it reads the next book in the memory that `UseMemory()` gives it.
An end-to-end test (`tests/e2e/epub_tool.py`) builds books and compares `bn-epub` with a reading of them by Python's own XML parser and ZIP reader (`tests/e2e/reference/package.py`): the title, author, cover, tables of contents, and every document of the spine must agree, and so must the title, the author, and the cover read alone.
