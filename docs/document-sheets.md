# A document's style sheets

`DocumentSheets` (`epub/document_sheets.h`) finds the style sheets that apply to a document of a book.
It parses the document's head, reads each sheet that the head names into the book's [rules table](css-cascade.md), and returns the list of sheets for `CssCascade::Begin()`.

The documents of a book usually link the same few sheets, so `DocumentSheets` reads each sheet only once for the whole book.
For a later document that links only sheets in the table, it opens no file except the document.

## The list of sheets

The list is in the order in which CSS applies the sheets, so a rule in a later sheet wins over a rule of equal importance and specificity in an earlier sheet:

1. **The sheets that the document links**, in the order of the links.
   `DocumentSheets` uses a `link` if its `rel` contains `stylesheet` and not `alternate`, its `type` is `text/css` or absent, and it has an `href`.
   The sheets that a sheet imports come directly before it.
   `DocumentSheets` follows imports to `kMaxDepth` levels below a link.
2. **The document's own `<style>` rules**, as one sheet, which stays in the table only until the next document begins.
   `DocumentSheets` uses a `<style>` if its `type` is `text/css` or absent.

An element's own `style` attribute is not in the list, because the cascade reads it from the element.

`DocumentSheets` resolves a link from the document's folder, and an import from the folder of the sheet that contains it.
The EPUB's manifest does not need to list the sheet.
Two paths that differ only in the case of ASCII letters name the same sheet, as they name the same file of the book ([ZIP files](zip.md)).
`PathOf()` returns the path that named the sheet first.

A document whose root element is not `html` has no head, and receives no sheets.

### Media

`DocumentSheets` applies the rule for `@media` blocks ([Style sheets](css.md)) to the `media` attribute of a link or a `<style>`.
It accepts `all`, `screen`, and `not` with any other type of device, and rejects every condition in parentheses.
The result for a book therefore does not depend on the device that imports it.

Some books link a second sheet for newer reading systems with `(min-device-width: 0px)`.
`DocumentSheets` does not read that sheet, so such a book gets the styles of its first sheet.

### A sheet that is named twice

If two links or imports name the same sheet, the list has the sheet once, at the last place that names it.
The result is the same as if the list had the sheet at each place, because the rules at the last place would win.

Even a few sheets that import one another many times can form a million chains of imports, so `DocumentSheets` cannot follow every chain.
It walks the imports twice instead:

1. It follows the links and imports in the order in which they are written, and reads the sheets that it has not read yet.
2. It follows them in the reverse order, and adds each sheet to the list when it first reaches the sheet.
   It then reverses the list.

Each walk follows the imports of a sheet again only if it reaches the sheet through fewer imports than before.
From there, it may reach sheets that were too deep below a link the first time.

### Differences from CSS

- `DocumentSheets` applies a `<style>` after all linked sheets, even if the `<style>` is before a link.
- It does not see a `<style>` in the body, because it parses only the head.
- It does not follow an `@import` in a `<style>`.
- It does not read `<?xml-stylesheet?>`.

## Omissions

`DocumentSheets` counts everything that it leaves out, by kind (`SheetLeftOut`), and reports each item to a `SheetsListener` if the caller sets one.
The reasons are a `media` for another type of device, a file that the book does not have, a circular import, an `@import` in a `<style>`, damage, and the limits on links, imports, sheets, and memory.

An import that is too deep, circular, or missing from the book counts once for a document, however many chains lead to it.
An import can be too deep along one chain and not along another.
The shortest chain decides, and among equally short chains, the last in the order of the links and imports.

If the head is damaged, or a file fails while `DocumentSheets` reads it, `DocumentSheets` keeps the links or the rules that it read before the failure.
The XML parser repairs the usual mistakes in a head, as it does for the importer ([XML](xml.md#repairs)).
So a `<link>` without its slash does not hide the sheets after it.

## Opening files

`DocumentSheets` opens files through `BookFiles` (`epub/book_files.h`), which opens one file of the book at a time.
`ZipBookFiles` implements it for an EPUB, and the tests implement it for files in memory.

A caller can pass `Begin()` a document that it has already opened.
The book's package records where each document is in the ZIP file, so the caller can open the document there without a search by name.
A search by name costs more reads, because the spine is often not in the order of the ZIP directory.
`DocumentSheets` finishes reading the document before it opens the first sheet, so the caller can open the document through the same `ByteSource` that the sheets use.

`ZipBookFiles::StepOpen()` searches part of the [ZIP directory](zip.md) and saves a match for the next step.
The caller can check for input and elapsed time before reading the local header.
With 4 KB blocks and paths up to `kMaxBookPath` bytes, each step reads at most two blocks.
When the caller already has the entry, `OpenAt()` reads the path and opens the file in one pass over the local header, also with at most two reads.
Starting another file by name or position discards the match.

## Steps and memory

`DocumentSheets` works in steps, so that the firmware's loop keeps running.
A step does only one of these things:

- one step of opening a file, which reads the card at most twice with `ZipBookFiles`;
- parsing one piece of the document or of a sheet, at most `kMostBytesPerStep` bytes;
- one move from a sheet to another along the imports, of which a document needs at most `kMostMoves`;
- computing the list, for which it examines each import at most `kMaxDepth + 1` times.

`DocumentSheets` stops the parser when the `<body>` opens, so a long chapter costs no more than a short one.

The object is about 2 KB, and the caller provides two buffers:

- `kNamesBytes` for the paths of the book's sheets;
- `kStyleBytes` for the text of one document's `<style>` elements.
  Between two searches, `SpareMemory()` returns this buffer for other use.
  The importer lends it to the XML parser for its [batches](xml.md).

## More rules than the table has room for

The table may be too small for all the rules of a book's sheets.
It then leaves out the rules that come last, although those should win: a document's own `<style>` rules come after the rules of every sheet.
But one document uses only a small part of a large sheet, because it does not have most of the classes that the sheet names.
So the caller can make `DocumentSheets` keep only the rules that the document can use:

1. `Overflowed()` returns true from the step in which something first does not fit, and for the rest of the book.
   The caller can stop the search there.
2. The caller reads the whole document with a `DocumentNames` (`epub/document_names.h`) as the parser's handler.
   The `DocumentNames` records the name of each element, its id, and its classes.
3. The caller begins the document again, and passes `Begin()` the open document and the names.
   `DocumentSheets` clears the table, reads the sheets that this document requests, and stores only the selectors whose elements, ids, and classes are all in the document (`MayMatch()`).

The selectors that `DocumentSheets` does not store match nothing in the document, so they would not change its styles.
`RulesLeftOut()` returns how many of the other rules still do not fit.

`DocumentNames` is a Bloom filter of `DocumentNames::kBytes`, in which each name sets three bits.
It needs the same memory for any document, and never misses a name that the document has.
It may report a name that the document does not have, and the table then stores a rule that matches nothing.
This happens for about one name in 11,000 if the document has 1,000 different names, and for one in 20 if it has 10,000 (calculated).

The limits on the sheets, the imports, and the paths of a book then apply to each document separately, because `DocumentSheets` forgets the sheets of the other documents.
`Overflowed()` therefore also returns true if the book reaches one of those limits.

The cost is time: for each later document, the caller reads the document once more for its names, and `DocumentSheets` reads the sheets again.

The [chapter importer](chapter-import.md#more-rules-than-the-table-has-room-for) works this way.
The book check and `bn-css` do not begin a document again, and only report the rules that do not fit.

Tests with 3,000 ZIP entries check the read limits, failed header reads, and replacement of a pending match.

## Running the search

`bn-css sheets` finds the sheets of every document in a book (every file whose name ends in `.xhtml`, `.html`, or `.htm`):

```
./build/host/tools/css/bn-css sheets book.epub --dropped
```

This example has a document with the following head, in which `book.css` imports `fonts.css`:

```
<link rel="stylesheet" href="../css/book.css"/>
<link rel="stylesheet" href="../css/kindle.css" media="amzn-mobi"/>
<link rel="stylesheet" href="gone.css"/>
<style>p.first { text-indent: 0 }</style>
```

The tool prints the document (`D`), its sheets in the order of the list (`S`), and, with `--dropped`, the items that were left out (`X`).
After the last document it prints totals, the file reads that the search needed, and the size of the rules table:

```
D OEBPS/text/one.xhtml
S OEBPS/css/fonts.css
S OEBPS/css/book.css
S <style>
X link for another medium: ../css/kindle.css
X link to a file not in the book: OEBPS/text/gone.css
...
sheets_documents=2 sheets_unopened=0 sheets_given=6 sheets_read=3 sheets_names_bytes=75 sheets_left_out=2 sheets_own=1 sheets_absent=0 sheets_checksum=0b6cdfdb
sheets_reads=1 sheets_read_bytes=2478
left_out link_for_another_medium=1 link_to_a_file_not_in_the_book=1
css_table_bytes=100 css_table_names=3 css_table_nodes=0 css_table_rules=3 css_table_selectors=3 css_table_left_out=0
```

With `--spine`, the tool walks the documents of the spine in reading order, and opens each at the position that the package records.
The [book check](book-check.md) reads a book this way.
The importer also opens each document at its recorded position.
`sheets_absent` is the number of documents that the spine names and the book does not contain.
With `--by-name` as well, the tool finds each document by its name, to compare the number of reads.

`sheets_checksum` summarizes the sheets of every document, so that a device's result can be compared with the desktop's.
`epub/sheets_digest.h` defines the lines that it covers.

`bn-css document` finds the sheets of one document, and then runs the [cascade](css-cascade.md#running-the-cascade) on the document with them:

```
./build/host/tools/css/bn-css document --sum book.epub OEBPS/text/one.xhtml
```

```
document d3517ed8 elements=8 lines=22 sheets=3 own_style=1 sheets_left_out=2 table_bytes=97 nodes=0 level_bytes=0 left_out=0 too_deep=0 too_many_classes=0 too_many_tests=0 most_work=18
```

`tools/check-books.py --css-report` summarizes what the documents of a folder of books request.

## Tests

```
./build/host/tests/epub_tests --gtest_filter='DocumentSheets.*:DocumentNames.*:SheetsDigest.*'
ctest --preset host -R e2e.SheetsTool
```

Two other implementations check the list and the counts:

- `tests/support/sheets_reference.h` follows every chain of imports.
  The unit tests and the fuzz target compare it with `DocumentSheets` on random books.
- `tests/e2e/reference/sheets.py` is written in Python, and uses Python's expat and a second CSS parser.
  `e2e.SheetsTool` compares it with `bn-css sheets`, and `tools/check-books.py` does the same on [real books](real-books.md).
