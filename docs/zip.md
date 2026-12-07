# ZIP files

An EPUB is a ZIP file, and `epub/zip.h` reads one by way of the directory at the end of the file:

- `ZipArchive` finds that directory and then finds entries in it, either by name (`Find`) or one after another (`Next`).
  It is 24 bytes: it keeps no list of the entries, however many there are, and reads the directory from the file as a caller needs it.
  Each search starts where the last one ended, so when a caller asks for entries in the file's own order, `ZipArchive` reads the directory once, not once for each entry.
- `ZipEntry` holds what the directory records about one entry.
  It is 24 bytes, and a caller can keep it, in memory or in a file, to read the entry later without finding it again.
- `ZipDirectorySum` computes the checksum of the directory, over its bytes as they are in the file, one block of the file per step.
  The directory holds every entry's name, size and checksum, so its checksum represents the whole file.
  A book's bundle keeps it, so that the reader can detect later whether the EPUB is still the one the bundle was built from ([The file a book is imported into](bundle.md)).
- `ZipEntryReader` provides an entry's bytes as a `ByteSource`, reading them from the file and inflating them as the caller requests them.
  It returns no more bytes than the directory records for the entry, and at the end it checks that the data stops there and has the checksum that the directory records.
  It is 2.7 KB on the device and needs the inflater's 32 KB window.
- A name is the bytes that the file holds for it, and two names are the same if their bytes are the same.
  A ZIP file has a flag that marks its names as UTF-8, and nothing here reads it.
  The EPUB standard requires a book's names to be UTF-8, and some books' ZIP files leave the flag off anyway (one Japanese book among some 500 tried does).
  A reader that relies on the flag cannot find such a book's chapters.

`ZipArchive`, `ZipDirectorySum` and `ZipEntryReader` all read through a `BlockFile`.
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

The unit tests build their ZIP files with a writer of their own, so that they can corrupt any single field.
A writer and a reader written by the same person could share a mistake.
So an end-to-end test (`tests/e2e/zip_tool.py`) also compares `bn-zip`, entry by entry and byte by byte, with Python's `zipfile`, on files that `zipfile` creates and, where the `zip` command is installed, on files that `zip` creates.
