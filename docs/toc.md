# The table of contents

`epub/toc.h` reads a book's table of contents: the names of its parts, each with the place in the book where that part begins.
The package reader finds the file, and `TocReader` reads it.

- **Two kinds.**
  EPUB 3 has an XHTML page with a list of links in it (the "nav"), and EPUB 2 has an XML file made for the purpose (the "NCX").
  Many books have both, and the two often differ.
  For a book with both, `TocReader` reads the nav unless the caller requests the NCX.
  If the nav gives no entry, because it holds no table of contents, its table has no entries, or it stops being XML before the first one, `TocReader` reads the NCX in its place, unless the caller requested the nav.
  `Kind()` then reports the NCX, and the reading ends as the NCX's reading ends.
  `TocReader` keeps the nav's result, and does not read the NCX, when the handler stops the reading, when the parser has no memory for the nav, or when the nav cannot be read because the ZIP file is damaged there or storage failed, since none of those shows that the nav has no entries.
- **One entry at a time.**
  `TocReader` passes each entry to a `TocHandler` as soon as it finds the entry, and passes an entry before the entries under it.
  It passes the entry's label, its depth, the document it points into, and the place within that document.
  `TocReader` keeps none of this, so a table of contents of any length costs the same memory: the `TocReader` object, which is about 1 KB, and what the XML parser needs.
- **What counts as an entry.**
  In an NCX, each `navPoint` in the `navMap` is an entry, with the text of its label and the `src` of its content, nested as the points are nested.
  In a nav, within the `nav` element whose `epub:type` is `toc`, each link in a list is an entry.
  So is each `span` that stands in place of a link, as a heading with no link.
  Entries nest as the lists nest.
  `TocReader` skips page lists, landmarks, and anything else the two files hold.
- **Where an entry points.**
  `TocReader` resolves an entry's link the same way as any link in a book, relative to the folder that holds the table of contents, and looks it up in the package (`Package::SpineIndexOf`).
  The result is the document's position in the spine, and the part of the link after its `#` is the place within the document.
  An entry that points at nothing, or at something that is not a document of the spine, has no document.
- **Labels.**
  `TocReader` collapses every run of spaces and line ends in a label to one space.
  The text of any element inside a link (italics, a line break) is part of the label.
  `TocReader` truncates a label longer than 256 bytes at a character boundary and marks it as truncated.
- **In pieces.**
  The caller calls `Begin()` and then `Step()`, which reads at most 1 KB of the file each time, so that the caller can read a long table of contents a little in each turn.
  To look a link up, the package compares it with every file that its manifest lists.
  A step makes at most as many of these comparisons as a step of the package reader makes (`Package::kComparesPerStep`, 16,384), in whatever order the table names the files.
  `TocReader` therefore limits the tags that the parser reports in a step to 16,384 divided by the number of files in the manifest, and to one tag where the manifest lists more files than that ([XML](xml.md)).
  A step that reaches the limit ends partway through its kilobyte, and the next step continues there and reads nothing.
  A kilobyte of the tables in `corpus/` holds at most 55 tags, so a table like those reaches the limit only in a book of about 300 files or more.
  Or the caller calls `Read()` to read all of it at once.
  One `TocReader` can read one table after another, and it reads each as if it were the first: it keeps nothing from one reading for the next.
- **Speed**: on an X4, reading the table of contents took 4 to 159 ms a book, with a median of 18 ms, for tables of 1 to 385 entries (measured on the device).
  That is about 0.5 ms an entry over all of them.
  The card accounts for under a fifth of that time, and it delivered most tables in one read or two.
  Inflating and parsing the file and resolving each entry took the rest of the time, at about 450 KB of the file a second.
  The table of contents was ready 36 to 433 ms after the book was opened, with a median of 64 ms, including the time to read its package first.
- **Bad input**: `TocReader` does not trust the file.
  Whatever bytes the file holds, reading ends with a status: `kNoToc` for a book that has none, `kNotToc` for a file with no table of contents in it, `kNoMemory`, or `kUnreadable`.
  If the file stops being XML part way through, `TocReader` still passes on the entries that came before the error, and `CutShort()` reports that the file was cut short.

`bn-epub` prints a table of contents:

```
./build/host/tools/epub/bn-epub toc book.epub
./build/host/tools/epub/bn-epub toc book.epub --ncx
```

For a small book with an NCX, in two parts:

```
toc: ncx
0	0	-	Part 1
1	0	s0	Chapter 0: The Tale & Its Telling
1	1	-	Chapter 1: The Tale & Its Telling
1	2	-	Chapter 2: The Tale & Its Telling
1	3	s3	Chapter 3: The Tale & Its Telling
1	4	-	Chapter 4: The Tale & Its Telling
1	5	-	Chapter 5: The Tale & Its Telling
1	6	s6	Chapter 6: The Tale & Its Telling
1	7	-	Chapter 7: The Tale & Its Telling
1	8	-	Chapter 8: The Tale & Its Telling
1	9	s9	Chapter 9: The Tale & Its Telling
0	10	-	Part 2
1	10	-	Chapter 10: The Tale & Its Telling
1	11	-	Chapter 11: The Tale & Its Telling
entries: 14
checksum: 5d9afae8
cost: packages_read=1 packages_failed=0 xml_documents=3 xml_failures=0 xml_stops=0 zip_finds=0 zip_records=21 sd_reads=2 sd_read_bytes=7338 sd_writes=0 sd_write_bytes=0 sd_syncs=0 sd_seeks=0 xml_memory=10144[8752..10144]
```

The first line names the kind that `bn-epub` read.
Each entry then has its own line, with tabs between the fields:

- the entry's depth, from 0;
- the document it points into, by its position in the spine from 0, or `-` for none;
- the place within the document, or `-` for its start;
- the entry's label.

The last lines show the number of entries, a checksum of them (`epub/toc_digest.h`), and the counters after reading the package and the table of contents.
A device's book check reports the same checksum for the same book.
`--nav` and `--ncx` request that kind.
If the book cannot be opened or its table of contents cannot be read, `bn-epub` prints the reason and exits with 1.

The unit tests check what `TocReader` reports for tables of contents written for them, of both kinds, for one with every bit flipped, and for one truncated at every possible length.
They also hold each step to its bound on comparisons, for a table that is dense with links in a book whose manifest lists 3,000 files.
The end-to-end test (`tests/e2e/epub_tool.py`) builds books whose two tables of contents differ, and compares `bn-epub toc` with a reading of each by Python's own XML parser (`tests/e2e/reference/package.py`): every entry must agree.
