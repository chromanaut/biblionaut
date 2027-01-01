# The table of contents

`TocReader` (`epub/toc.h`) reads a book's table of contents.
It passes each entry to a `TocHandler`: the entry's label, its depth, the document that it links to, and the place in that document.
`TocReader` does not store the entries, so the memory that it needs does not depend on the length of the table.
It needs only the object itself, which is about 1 KB, and the memory of the XML parser.

## The nav and the NCX

A table of contents can have two forms, and many books have both:

- the *nav* of EPUB 3, an XHTML page with a list of links;
- the *NCX* of EPUB 2, a separate XML format.

The [package reader](package.md) finds both files.
If a book has both, they often differ.
`TocReader` reads the nav in such a book, unless the caller requests the NCX.

If the nav has no entries, or has an XML error before the first one, `TocReader` reads the NCX instead, and `Kind()` returns `kNcx`.
It does not read the NCX if the caller requested the nav.
It also does not read the NCX if the handler stopped the read, the parser ran out of memory, or the nav is unreadable.
In these three cases, the nav may still have entries.

## Entries

In an NCX, each `navPoint` in the `navMap` is an entry, with the text of its label and the `src` of its `content`.

In a nav, `TocReader` reads the lists in the first `nav` element with the type `toc`.
Each link in those lists is an entry.
A `span` in place of a link is also an entry: a heading without a link.

Entries nest as the `navPoint`s or the lists do, and the handler receives an entry before the entries under it.
`TocReader` skips everything else, such as page lists and landmarks.

`TocReader` resolves a link from the folder of the file that contains it (`ResolveBookPath()`), and looks up the path in the package (`Package::SpineIndexOf()`).
The part of the link after its `#` is the id of an element in the document.
If the link does not lead to a document of the spine, the entry has no document.

A label includes the text of the elements inside the link, such as italics.
`TocReader` collapses its white space.
It truncates a label of more than `kMaxLabel` bytes at the end of a character, and sets `labelCut`.

## Reading in steps

Call `Begin()` and then `Step()` until it returns false.
`Begin()` reads the path for resolving links and opens the file in one pass over the [local ZIP header](zip.md).
`Read()` does both.
A step parses at most 1 KB of the file.

To look up a link, the package compares its path with every file of the manifest.
A kilobyte with many links would therefore need too many comparisons in a book of many files.
So `TocReader` sets a limit on the tags that the [XML parser](xml.md) reports in a step: `Package::kComparesPerStep` divided by the number of files, and at least one.
If a step reaches that limit, the next step continues in the same kilobyte.
The tables of contents in `corpus/` would reach the limit only in books of about 300 files or more.

On an X4, `TocReader` reads a typical table of contents in about 20 ms, and one of several hundred entries in about 0.15 seconds (measured on the device).
The card accounts for less than a fifth of that time.

## Faulty files

A file can contain any bytes, and a read always ends with a status (`TocStatus`).
If the file has an XML error after the first entry, the handler has received the entries before the error, and `CutShort()` returns true.

## On the desktop

`bn-epub` prints a table of contents:

```
./build/host/tools/epub/bn-epub toc book.epub
./build/host/tools/epub/bn-epub toc book.epub --ncx
```

For a small book with an NCX, it prints:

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

The first line names the form that `bn-epub` read.
Each entry then has a line with four fields, separated by tabs:

- the depth, from 0;
- the index of the document in the spine, from 0, or `-` for none;
- the id of the element in the document, or `-` for none;
- the label.

The last lines are the number of entries, a checksum of the entries (`epub/toc_digest.h`), and the counters after the read of the package and the table of contents.
A device's [book check](book-check.md) reports the same checksum for the same book.

`--nav` and `--ncx` request one of the two forms.
If `bn-epub` cannot read the book or the table of contents, it prints the reason and exits with 1.

## Tests

```
./build/host/tests/epub_tests --gtest_filter='Toc*'
```

`tests/unit/epub/toc_test.cpp` has the unit tests.
`tests/e2e/epub_tool.py` builds books with two different tables of contents, and compares `bn-epub toc` with a second implementation in Python (`tests/e2e/reference/package.py`).
The fuzz target is `toc` ([Fuzzing](fuzzing.md)).
