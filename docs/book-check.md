# Reading the books on a card

A firmware built with `-DBN_BOOK_CHECK=ON` reads every book on the SD card from end to end, once at start and again at each press of the Power button after a run has ended.
(On the desktop, set `BN_BOOK_CHECK`, and set `BN_STORAGE` to the folder that stands for the card.)
It shows whether a device reads books correctly, and how fast.
It writes nothing to the card.

It reads every book that [the walk over the books](book-walk.md) finds, in `/books` or, where that has none, in the top directory (`checks/book_check.h`).
The check does two things with each book.
First it opens the book as a reading application would:

1. It finds the ZIP directory and reads the book's package, which states the book's title and the locations of its documents (see [The package](package.md)).
2. With the book still open, it reads the table of contents ([The table of contents](toc.md)).
3. It finds the style sheets that each document of the spine names, in reading order ([A document's style sheets](document-sheets.md)).
   It opens each document at the location that the package records for it and reads the document's head.
4. Before it closes the book, it reads a byte at each of sixteen places far apart in the file, jumping back and forth: the start, the end, the middle, and so on by halves.
   This measures the cost of seeking to a place in a file, which on a card depends on the file's size (see [Storage](storage.md)).

Then it closes the book, opens it again, reads every entry to its end, which checks the entry's size and checksum, and looks up each entry by name.
As it reads each entry with an XML file's name (one ending in `.xhtml`, `.html`, `.htm`, `.xml`, `.opf`, or `.ncx`), it also passes the entry to the XML parser.

The check works for about 20 ms per turn, so the panel and the buttons keep responding while it runs.
As a result, a run takes longer in wall-clock time than the times it reports.
It does all of its work in steps, and each step is one call into the code under test.
A step reads from an entry, parses a piece of a document, reads a piece of a package or a table of contents, adds a document to the package's checksum, opens a document, or does one piece of the work of finding a document's sheets.
A turn overruns its 20 ms by however long its last step takes.
So the last line of a run reports which step took longest, and how long it took.
On a device, that line shows whether those calls are as short as an application needs them to be when it also has a panel and buttons to serve.

The check logs what it finds as lines of text:

- one line when it begins a book;
- three lines for the book's package;
- one line for its table of contents;
- two lines for the sheets its documents name, plus one line for each kind of thing that finding those sheets left out;
- one line for the places;
- four lines when the book ends, plus one if the parser shortened anything in it;
- eleven lines at the end of the run for all the books together, plus the same line about what the parser shortened and a line for each kind of thing left out, again.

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

(Those figures come from a desktop, and the book names are made up.)
The check opens a book's file four times: twice to read its package and twice to read the book through.
The line about opening reports how long those opens took, and the book's position in the listing of its folder, since opening a file means reading past the names listed before it.
The line about the places reports how many reads of storage the sixteen places needed, how long it took to reach all sixteen, and the longest it took to reach one place.
A file so small that one place falls in the same block as the place before it needs fewer reads than places.
The book's other figures include none of the places' figures.

The check reports four other times:

- `card` is the time spent inside storage.
- `inflating` is the time spent reading out the compressed entries, minus storage's share: the time the processor spends inflating and checksumming.
  The line reports it beside the number of bytes that the inflater consumed and the number it produced.
- `parsing` is the time the XML parser spent on its input, minus the time spent reading and inflating that input.
  It includes the check's own counting and checksumming of what the parser found, and the run's `XML:` line reports how many bytes that was.
- `total` is all the time spent reading the book through.

None of the four times includes the package, the table of contents, the styles, or the places.

A KB is 1024 bytes.
The check first times the checksum by itself, over 256 KB held in memory, so that the checksum's share of `inflating` and of `parsing` can be worked out.
When a book or an entry cannot be read, the check reports it with `FAILED` and the reason, and continues with the next one.
The run's last lines add up the figures of every book, including those of a book that the check could not read through.
The check counts a file that turns out not to be XML (`Not XML: 2.`), and a file that needed more than the 32 KB of memory that the check provides for the parser (`Out of memory: 1.`).
Neither makes the book fail: the check reads out and checks the file anyway.
The bytes on the `XML:` line are those that the parser was given, which end where it stopped.
If the parser shortened a tag or a comment to fit its memory, one more line reports how many (`XML: 1 token shortened to the 2976 bytes that the parser's memory has room for.`), for the book and for the run.
An entry that the check cannot open is a failed entry, and is not counted among the documents.

The package's three lines are separate from the rest:

1. The first line reports the book's title, author, and language as the book states them, each shortened with `...` if it is long.
2. The second line reports how many files the manifest lists and how many documents the spine lists, whether the book has a cover and each kind of table of contents, how many bytes the package reader used of the 24 KB that the check provides for it, and a checksum of everything the package reader found in the package (`epub/package_digest.h`).
   For the checksum, the check reads the entry of each document of the spine from the ZIP directory again, one at a step, and the cost on the third line leaves those reads out.
   If there are any, it then reports how many documents are missing from the book or from the manifest, and whether the package file was cut short.
3. The third line reports the cost of opening the book and reading the package: the time, the card's share of it, and the reads, including those that found the ZIP directory.

The book's other figures include none of those figures.
When a book's package cannot be read, the check logs one line with the reason (`package: NOT READ: no container.`), and that does not make the book fail either.

The line for the table of contents reports the kind that the check read (the nav if the book has one and it has entries, otherwise the NCX), how many entries it has, how many levels deep they go, a checksum of the entries (`epub/toc_digest.h`), and the cost of reading it.
The check counts that cost separately, as it does the package's.
It reads the table of contents a piece at a time, in the same way as it reads the entries.
After those figures the line reports how many entries point to no document, if any do, and whether the file was cut short.
For a book with no table of contents the line is `contents: none.`, and for a book whose table of contents file could not be read the line states the reason (`contents: NOT READ: not a table of contents.`).
Neither makes the book fail.

The two lines for the styles report the result of finding the sheets of the spine's documents.
The first line reports:

- how many documents of the spine the check visited;
- how many sheets those documents were given in total, counting a sheet once for each document that has it;
- how many sheets `DocumentSheets` read, counting each once per book;
- how many documents have their own `<style>` rules;
- a checksum of the sheets every document was given (`epub/sheets_digest.h`).

After that, if there are any, it reports how many documents could not be opened, how many documents the spine names that the book does not contain, and how many rules did not fit in the table.
The second line reports how many bytes the table of the book's rules uses of the 32 KB that the check provides for it, and how many rules the table holds, after the last document's own rules have been removed from it.
It also reports how much space the names of the book's sheets occupy, and the cost of finding the sheets.
The check counts that cost separately, as it does the package's.
Then the check logs one line for each kind of thing that was left out, with a count (`styles: left out 12: import of a file not in the book.`).
When a book's package could not be read, the book has no spine to walk, and the check logs nothing about its styles.
Finding the sheets needs a second block of memory, of about 42 KB, which the check allocates when it is constructed, unless it is constructed for brief runs.
If that allocation fails, the run logs it (`styles: NOT READ: no memory for them.`) and finds no sheets.

## The desktop tools that match it

`bn-zip check` reads a file in the same way, read for read.
So the same book should produce the same entries, the same bytes, and the same reads (`sd_reads` and `sd_read_bytes`, in the last line that `bn-zip check` prints) on the desktop as on the device.
`bn-xml book` parses the same documents when it is given the check's memory for the parser (`--memory 32768`).
Its last line reports the documents, the bytes that the parser was given, and the count and the checksum of everything it found, which should match the book's figures on the device.
With that memory the parser shortens a tag or a comment longer than 2,976 bytes ([XML](xml.md)), and the last line then also reports how many (`tokens shortened: 1`).
The last line reports apart from the documents how many XML files the tool could not open (`not opened: 1`), which are among the device's failed entries.
`bn-epub info` opens the book and reads its package in the same way, and prints the checksum, the memory, and the reads that the package's lines should report.
`bn-epub toc` then reads the table of contents, and prints its kind, its entries, and their checksum; the reads it reports are the package's and the table's together.
`bn-css sheets --spine` opens the book, reads its package, computes the package's checksum, reads its table of contents, and then finds the sheets of the spine's documents in the same way.
The lines for the styles should report the `sheets_checksum`, the counts, the `css_table_bytes`, and the `sheets_reads` that it prints.

## Metrics, trace, and commands

The run's result also appears in the metrics:

- `book_check=1` if every book was sound;
- `book_check_books`;
- `inflate_kb_per_s`, `checksum_kb_per_s`, and `xml_kb_per_s`;
- `xml_memory`, which the XML parser sets to the most memory it has used;
- `css_table_bytes`, the most memory that the table of one book's rules occupied.

The trace shows the run, and the work that other parts do for it:

- `reader/book_check` for the run, and `reader/book_check_book` for each book, which the check records;
- every read of the card (`hw/sd_read`), which the storage driver records;
- the reading of each package (`epub/package_read`) and its four parts (`epub/package_container`, `package_file`, `package_resolve`, and `package_find_files`), which `Package` records;
- the finding of each document's sheets (`epub/document_sheets`), with how many sheets the document was given, which `DocumentSheets` records.

```
tools/idf --device x4 -DBN_BOOK_CHECK=ON build flash
./build/host/tools/trace/bn-trace | tee books.log
tools/idf --device x4 -DBN_BOOK_CHECK=OFF build flash     # back to the normal firmware
```

The build rejects the book check together with the storage, layout, pages, or import check, because each would interfere with the other on the card or in its timings ([Firmwares that check one thing](building.md#firmwares-that-check-one-thing)).
A firmware built without a check contains none of that check's code.

## A brief run

With `-DBN_BOOK_CHECK_BRIEF=ON` as well (on the desktop, with `BN_BOOK_CHECK_BRIEF` set as well), the check makes a brief run.
It opens each book, reads its package and its table of contents, and reads its sixteen places.
It reads no book through and finds no document's sheets, since finding them means reading every document's head.
A brief run takes seconds where a full run takes minutes.
It still reports whether each book opens, what each book contains, and the cost of opening the book and moving around in it.
In a brief run the check opens a book's file twice.
For each book, the check logs the line `book 1: ok. Not read through.` in place of its lines about entries, times, and XML, followed by its line about opening.
The run logs `book check: passed. 34 books opened, none read through.` in place of its lines about entries, times, and XML.
Its lines about packages, contents, opening, places, and the longest step follow, as in a full run.

```
tools/idf --device x4 -DBN_BOOK_CHECK=ON -DBN_BOOK_CHECK_BRIEF=ON build flash
```
