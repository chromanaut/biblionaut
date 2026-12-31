# ZIP files

An EPUB is a ZIP file, and `epub/zip.h` reads one by way of the directory at the end of the file:

- `ZipArchive` finds that directory and then finds entries in it, either by name (`Find`) or one after another (`Next`).
  It is 24 bytes: it keeps no list of the entries, however many there are, and reads the directory from the file as a caller needs it.
  Each search starts where the last one ended, so when a caller requests entries in the file's own order, `ZipArchive` reads the directory once, not once for each entry.
  A search for a name that is far from that place, or that the file does not have, reads up to the whole directory, and a file can have tens of thousands of entries.
  So code that works in steps searches with `FindStep`, which does the same search a piece at a time.
  One call examines at most 16 records (`kRecordsPerFindStep`), or as many as begin within 4 KB of the directory (`kDirectoryBytesPerFindStep`).
  Where the file is read 4 KB at a time and the name is no longer than 512 bytes, that is at most three reads of storage.
  `Find` calls `FindStep` until the search ends.
- `ZipEntry` holds what the directory records about one entry.
  It is 24 bytes, and a caller can keep it, in memory or in a file, to read the entry later without finding it again.
  Code that has thousands of entries to come back to, as the [package](package.md) reader does, keeps only where each entry's record begins in the directory, 4 bytes (`RecordOffset`), and reads the entry again from there (`ReadEntry`).
  That costs at most two reads of storage, and none where the file's buffer still holds the record.
- `ZipDirectorySum` computes the checksum of the directory, over its bytes as they are in the file, one block of the file per step.
  The directory holds every entry's name, size, and checksum, so its checksum represents the whole file.
  A book's bundle keeps it, so that the firmware can detect later whether the EPUB is still the one the bundle was built from ([The bundle](bundle.md)).
- `ZipEntryReader` provides an entry's bytes as a `ByteSource`.
  For a freshly opened compressed entry, `StageInput()` lets the application read compressed bytes from the file while the [XML worker](book-importer.md#parsing-chapter-text-on-the-second-core) reads from memory.
  The application refills the buffer only after collecting the worker's result.
  It reads them from the file and inflates them as the caller requests them.
  It returns no more bytes than the directory records for the entry, and at the end it checks that the data stops there and has the checksum that the directory records.
  It is 2.7 KB on the device and needs the inflater's 32 KB window.
- A name is the bytes that the file holds for it, and `Find` treats two names as the same if their bytes are the same but for the case of ASCII letters: `Text/Chapter.xhtml` finds `text/chapter.xhtml`.
  A book made on a computer whose file system ignores case can refer to a file in another case than its ZIP file names it, and other readers open such a book.
  The EPUB standard forbids two names in one folder that differ only in case, so in a book that keeps to it, a name finds at most one entry.
  In a ZIP file that has such names, which of them `Find` returns depends on where its search started.
  Letters beyond ASCII must be in the same case, because comparing them would need Unicode's case tables.
  A ZIP file has a flag that marks its names as UTF-8, and `epub/zip.h` does not read it.
  The EPUB standard requires a book's names to be UTF-8, and the ZIP files of some books leave the flag off anyway.
  A ZIP reader that relies on the flag cannot find such a book's chapters.

`ZipArchive`, `ZipDirectorySum`, and `ZipEntryReader` all read through a `BlockFile`.
Finding entries and reading them can share one `BlockFile`, but then each switch from an entry back to the directory reads a block again.
Reading every entry of a 3,000-entry file and looking each one up by name took 6,189 storage reads with one shared `BlockFile`, and 242 with one `BlockFile` for the directory and another for the entries.

The code does not trust the file: whatever the file holds, every call returns an answer.
`ZipArchive` and `ZipEntryReader` report what they cannot read as `kUnsupported`: `ZipArchive` reports ZIP64 and a file split into several parts, and `ZipEntryReader` reports an encrypted entry and any compression other than DEFLATE.

`bn-zip` runs the same code on the desktop:

```
./build/host/tools/zip/bn-zip list book.epub
./build/host/tools/zip/bn-zip check book.epub
./build/host/tools/zip/bn-zip cat book.epub META-INF/container.xml
```

`list` prints a line for each entry.
`check` reads every entry to its end, looks each one up by name, and prints how many reads of the file that took.
`cat` writes one entry out.

The unit tests build their ZIP files with their own writer, so that they can corrupt any single field.
They hold every step of a search to its bound, in a directory of 5,000 entries and in one whose records are over 1 KB each.
A writer and a reader written by the same person could share a mistake.
So an end-to-end test (`tests/e2e/zip_tool.py`) also compares `bn-zip`, entry by entry and byte by byte, with Python's `zipfile`, on files that `zipfile` creates and, where the `zip` command is installed, on files that `zip` creates.
