# ZIP files

An EPUB is a ZIP file.
At its end, a ZIP file has a *directory* with one record for each entry: the entry's name, sizes, checksum, and position in the file.
`epub/zip.h` finds entries through this directory, not through the copy of these facts in front of each entry's data.

A book can have tens of thousands of entries, and a device without PSRAM has too little memory for a list of them.
So `ZipArchive` keeps only the position of the directory, and reads the records from the file when a caller needs them.

## Opening an archive

`OpenStep()` searches backward for the last end record whose comment fits.
A comment can place the record up to 65,557 bytes from the end of the file.
Each step checks up to 256 starting positions and reads 21 extra bytes for a record that crosses the boundary.
With a 4 KB buffer, a step makes at most two storage reads and the full search makes at most 19.
A file without a comment takes one step.
On `kMore`, call `OpenStep()` with the same file or call `Close()` to abandon the search.
`Open()` runs the steps to completion.

## Finding an entry

`ZipArchive::Find()` finds an entry by its name.
Each search starts at the record after the last one found, and wraps around at the end of the directory.
A caller that requests entries in the directory's order therefore reads the directory once in total.
A request out of that order, or for a name that the file does not have, can read the whole directory.
These alternatives divide that cost into steps, or avoid it:

- **`FindStep()`** does the same search in steps, for code that must return to the loop.
  A step examines up to `kRecordsPerFindStep` records.
  It always checks the first record, even if it spans two blocks.
  It yields before another record if the 46-byte header and a name of the requested length would cross the current 4 KB block.
  With a 4 KB buffer and a name of at most 512 bytes, a step makes at most two storage reads.
- **`Next()`** walks all the entries in the directory's order.
  `CanReadInStep()` enforces the same record limit.
  The first record can require two reads with a 4 KB buffer and up to 512 bytes of name data.
  For later records, `CanReadInStep()` checks the name length in the buffered header and stops before another read.
  This lets the caller process several short names near the end of a block.
- **`ReadEntry()`** reads the entry whose record is at a known position, with at most two reads of storage.
  `EntryIsBuffered()` checks whether the file buffer holds the fixed header that `ReadEntry()` needs.
  The [package](package.md) reader keeps only this position (`RecordOffset()`, 4 bytes) for each of a book's files.
- **A `ZipEntry`** holds all that `ZipEntryReader` needs, without pointers, so a caller can keep it in memory or in a file.
  `OpenWithName()` copies the name and locates the data in one pass over the local header.
  With a 4 KB buffer and up to 512 bytes of space for the name, it needs at most two storage reads.

All of the classes read through a `BlockFile`, which holds one block of the file.
Code that alternates between the directory and the entries opens the file twice, with a `BlockFile` for each.
With a single `BlockFile`, every switch between the two would read a block again: for a file with 3,000 entries, that takes about 25 times as many reads.

## Names

Two names match if their bytes are equal, except for the case of ASCII letters: `Text/Chapter.xhtml` finds `text/chapter.xhtml`.
A book made on a computer whose file system ignores case can refer to a file in a different case than the ZIP file does.
Other reading systems open such a book.
The EPUB standard forbids two names in a folder that differ only in case.
If a ZIP file has such names anyway, the entry that `Find()` returns depends on where the search started.
Letters beyond ASCII must match exactly, because comparing them without case would need Unicode's case tables.

A flag in each record marks the name as UTF-8.
`epub/zip.h` ignores the flag: the EPUB standard requires UTF-8, and some books omit the flag.

## Reading an entry

`ZipEntryReader` is a `ByteSource` that reads an entry's data and inflates it as the caller requests bytes ([Decompression](inflater.md)).
It never returns more bytes than the directory records for the entry.
At the end, it checks that the data ends there too, and that the bytes have the recorded checksum.
So a caller knows that an entry is sound only after it has read the entry to its end.

`StageInput()` separates the reads of storage from the inflating.
The application copies compressed bytes into memory, and the [second core](book-importer.md#parsing-chapter-text-on-the-second-core) inflates and parses them from there.

## Detecting a changed EPUB

`ZipDirectorySum` computes a checksum of the directory, one block of the file per step.
Because the directory holds the name, size, and checksum of every entry, this checksum identifies the content of the whole file.
A book's [bundle](bundle.md) records it, so that the firmware can detect a change to the EPUB since the importer read it.

## Limits

Any file, however damaged, ends in a status.
The classes return `kUnsupported` for these:

- ZIP64, which a file needs if it has 65,535 entries or more, or a size or an offset of 4 GB or more.
  The EPUB standard allows ZIP64.
- A ZIP file split into several parts, an encrypted entry, and an entry with a compression method other than DEFLATE.
  The EPUB standard forbids these.

## The tool and the tests

`bn-zip` runs the same code on the desktop:

```
./build/host/tools/zip/bn-zip list book.epub
./build/host/tools/zip/bn-zip check book.epub
./build/host/tools/zip/bn-zip cat book.epub META-INF/container.xml
```

`list` prints a line for each entry.
`check` reads every entry to its end, finds each one by name, and prints the number of reads that this took.
`cat` writes one entry to standard output.

The unit tests (`tests/unit/epub/zip_test.cpp`) write their own ZIP files, so that they can corrupt any field.
They place block boundaries before a record, inside its header or name, and just after its name to check where the search yields and resumes.
`tests/e2e/zip_tool.py` compares `bn-zip` with Python's `zipfile`, which shares no code with it.
