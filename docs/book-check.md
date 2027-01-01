# Reading the books on a card

The book check reads every book on the SD card from end to end.
It shows whether a device reads books correctly, and how fast.
The [desktop tools](#the-desktop-tools-that-match-it) run the same code on the same books, but only a device shows:

- how long the card takes to open a file, to read it, and to move between distant places in it;
- how fast the device's processor inflates, checksums, and parses;
- whether each call into this code is short enough for a loop that also serves a panel and buttons.

The check writes nothing to the card.

## Running the check

```
tools/idf --device x4 -DBN_BOOK_CHECK=ON build flash
./build/host/tools/trace/bn-trace | tee books.log
tools/idf --device x4 -DBN_BOOK_CHECK=OFF build flash     # back to the normal firmware
```

The check runs at start, and again at each press of the Power button after a run has ended.
It reads the books in `/books`, or in the top directory if `/books` has none ([Finding books on a card](book-walk.md)).
On the desktop, set `BN_BOOK_CHECK`, and set `BN_STORAGE` to a folder that stands in for the card.

The build rejects the book check together with the storage, layout, pages, or import check ([Firmwares that check one thing](building.md#firmwares-that-check-one-thing)).
Two of these checks would compete for the card and distort each other's times.

### A brief run

Add `-DBN_BOOK_CHECK_BRIEF=ON` to make the check read only each book's package, its table of contents, and a byte at each of several places in its file.
A brief run takes seconds instead of minutes, because it reads no book to its end.
It also does not find style sheets, because the check would have to read the head of every document.
On the desktop, set `BN_BOOK_CHECK_BRIEF` as well as `BN_BOOK_CHECK`.

## Procedure

The check first times a checksum of 256 KB in memory, so that you can work out how much of the other times is checksumming.
Then it reads each book in two parts.

In the first part, the check opens the book as a reading application does:

1. It finds the ZIP directory, and reads the book's [package](package.md).
   It then computes a checksum of what the package reader found.
2. It reads the [table of contents](toc.md).
3. It reads the head of each document of the spine, the book's list of documents in reading order, and finds the [style sheets](document-sheets.md) that the document uses.
4. It reads a byte at each of sixteen places in the file, in an order that puts each place far from the previous place.
   This measures how long the card takes to reach a place.
   In a large file, that time depends on the file's size only if storage has no map of the file's fragments ([Storage](storage.md)).

In the second part, the check opens the book again and reads every entry to its end, which checks the entry's size and checksum.
It looks up each entry by name.
If the entry's name ends in `.xhtml`, `.html`, `.htm`, `.xml`, `.opf`, or `.ncx`, the check also parses the entry as XML while it reads it.

The check works in steps, and each step is one call into the code under test.
It runs steps for about 20 ms in each turn of the loop, and then returns, so the panel and the buttons keep working.
A turn can exceed that time by the length of its last step.
The times in the log count only the check's own work, so a run takes longer than the sum of these times.

## Reading the output

This run is from a desktop, and the names of the books are made up:

```
book check: checksumming 262144 bytes in memory took 798 us (320802 KB/s).
book 1: 1832425 bytes, /books/core/The First Book.epub
book 1: package: title "The First Book", author "A. Writer", language "en".
book 1: package: 374 files, 368 documents, cover jpeg, nav, ncx; memory 14816; checksum 7b162ac4.
book 1: package: 1 ms: card 0 ms for 24 reads of 90555 bytes.
book 1: contents: nav, 385 entries, 1 level; checksum 2eeff666; 0 ms: card 0 ms for 2 reads of 8192 bytes.
book 1: styles: 368 documents, 1102 sheets given, 3 read, 0 with rules of their own; checksum c31e8f44.
book 1: styles: table 2272 bytes, 46 rules, names 38 bytes; 9 ms: card 1 ms for 374 reads of 1531904 bytes.
book 1: places: 16 far apart, 16 reads in 17 us, the slowest place 3 us.
book 1: ok. 377 entries, 4353104 bytes read from 1769871 in the file. Finding the directory took 1 read, 0 ms.
book 1: card 0 ms for 468 reads of 1909179 bytes (1996180 KB/s); inflating 35 ms: 1661195 bytes in (46199 KB/s), 4244428 out (118042 KB/s); total 68 ms.
book 1: opened 4 times in 188 us, the longest 99 us; position 1 in the listing of its folder.
book 1: XML: 372 documents, 4240089 bytes, 93155 events, checksum a7e0cc8f; parsing 31 ms (131118 KB/s); most memory 11632.
...
book check: passed. 34 books, 5152 entries, 63899132 bytes read from 39526769 in the files.
book check: card 22 ms for 10091 reads of 41148789 bytes (1748666 KB/s); inflating 371 ms: 24130522 bytes in (63399 KB/s), 48502885 out (127435 KB/s); total 689 ms.
book check: XML: 2072 documents, 31585733 bytes, 1059050 events; parsing 241 ms (127717 KB/s); 32821373 bytes of events checksummed.
book check: XML memory: the most a document used 18952 bytes; documents over 8 KB: 2072, over 12 KB: 24, over 16 KB: 5.
book check: packages: 33 read; 28 ms: card 18 ms for 258 reads of 901750 bytes; the slowest book 2 ms; the most memory for one book 20944. Not read: 1.
book check: contents: 33 read (25 nav), 2666 entries; 7 ms: card 0 ms for 49 reads of 195690 bytes; the slowest book 0 ms.
book check: styles: 1916 documents of 33 books, 3582 sheets given, 76 read, 4 with rules of their own.
book check: styles: 68 ms: card 23 ms for 1808 reads of 7368383 bytes; the slowest book 9 ms; the most memory for one book: table 19821 bytes, names 117 bytes.
book check: files opened 136 times in 6 ms; the longest 262 us.
book check: places: 544 reads in 19 ms; the slowest place 681 us.
book check: the longest step: 1132 us, opening the directory.
```

A KB is 1024 bytes.
The lines that begin with `book check:` at the end add up the figures of all the books, including a book that failed.

The `package`, `contents`, `styles`, and `places` lines report the first part, each with its own time and reads.
The line that begins with `card` reports only the second part:

- `card` is the time inside storage.
- `inflating` is the time spent reading compressed entries, without storage's share.
  The processor spends this time on inflating and checksumming.
- `total` is all the time that the second part took.

On the `XML` line, `parsing` is the time in the parser, without the time spent reading and inflating its input.
It includes the check's own work of counting and checksumming the parser's events.

Some figures need an explanation:

- **`sheets given`** counts a sheet once for each document that uses it, and **`read`** counts it once for the book.
- **`opened`** is the number of times that the check opened the book's file: twice for each part, because it reads the ZIP directory through one open file and the entries through another.
  To open a file, the card's driver reads past the names listed before the file in its folder, so the line also reports the file's position in that listing.
- **`places`** can have fewer reads than places, because two places of a small file can be in the same block.
- **`the longest step`** shows whether the calls are short enough for an application.

### Problems in a book

A book fails only if the check cannot open its ZIP file, cannot read the whole ZIP directory, cannot read an entry or find it by name, or finds that an entry's size or checksum is wrong.
The check logs `FAILED` with the reason and continues with the next book or entry.
The run fails if a book failed, if the card has no book, or if the check could not list the card.

The check logs the problems in this table, but does not fail the book for them.
If the parser stops in an entry, the check still reads the entry to its end.

| Log | Meaning |
|---|---|
| `package: NOT READ: no container.` | The check could not read the package, so it skips the table of contents and the styles. |
| `contents: none.`, `contents: NOT READ: ...` | The book has no table of contents, or the check could not read it. |
| `Not in the book: 2.`, `Not in the manifest: 1.` | The spine names documents that are missing. |
| `Entries with no document: 3.` | Entries of the table of contents point to no document. |
| `Cut short.` | The package file or the table of contents has an XML error. The check uses the part before the error. |
| `Not opened: 1.` | The check could not open a document to find its style sheets. |
| `Rules that did not fit in the table: 5.` | The table of style rules was full. |
| `styles: left out 12: import of a file not in the book.` | The check could not use a style sheet, or part of one. There is a line for each reason. |
| `styles: NOT READ: no memory for them.` | The check could not allocate the memory for finding style sheets. |
| `Not XML: 2.` | The parser stopped because the file is not XML, or has an encoding that the parser does not know. |
| `Out of memory: 1.` | The file needed more memory than the check gives the parser. |
| `XML: 1 token shortened to the 2976 bytes ...` | The parser shortened a tag or a comment to fit its memory ([XML](xml.md)). |

## The desktop tools that match it

Run these tools on the same book, and compare their output with the device's log.
The checksums, the counts, and the reads must match; the times do not.

| Lines of the check | Tool | Compare |
|---|---|---|
| `package` | `bn-epub info FILE` | the checksum and the reads |
| `contents` | `bn-epub toc FILE` | the kind, the entries, and the checksum. Its reads include the package's |
| `styles` | `bn-css sheets --spine FILE` | `sheets_checksum`, the counts, `css_table_bytes`, and `sheets_reads` |
| `ok` and `card` | `bn-zip check FILE` | the entries, the bytes, `sd_reads`, and `sd_read_bytes` |
| `XML` | `bn-xml book --memory 32768 FILE` | the documents, the bytes, the events, and the checksum |

`--memory 32768` gives the parser the same memory as the check does.
`bn-xml` reports a file that it cannot open as `not opened: 1`, and the check counts that file as a failed entry.

## Metrics and trace

The run sets these metrics:

- `book_check` is 1 if the run passed, and 0 if it failed.
- `book_check_books` is the number of books.
- `inflate_kb_per_s`, `checksum_kb_per_s`, and `xml_kb_per_s` are the speeds of the processor, without the card's time.
- `css_table_bytes` is the most memory that one book's table of style rules used.

The XML parser sets `xml_memory`, the most memory that it used.

The trace has a span for the run (`reader/book_check`) and for each book (`reader/book_check_book`).
It also has the spans of the code under test, such as each read of the card (`hw/sd_read`), each package (`epub/package_read`), and the style sheets of each document (`epub/document_sheets`).

## Tests

```
./build/host/tests/checks_tests --gtest_filter='BookCheck.*'
```
