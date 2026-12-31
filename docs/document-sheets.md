# A document's style sheets

`epub/document_sheets.h` finds the style sheets that apply to a document.
A document receives the rules that it requests and no others, in the order CSS specifies.
`DocumentSheets` parses the document's head, reads each style sheet that the head names into the book's rule table once for the whole book, and returns the list of sheets that `CssCascade::Begin()` accepts.

- **The sheets the document links**, in link order.
  A `link` element counts if its `rel` contains the word `stylesheet` and not the word `alternate`, its `type` is `text/css` or absent, and it has an `href`.
  The sheet is the file of the book that the `href` names, resolved from the document's folder, whether or not the book's manifest lists it.
- **The sheets those sheets import**, to at most four levels below a link.
  Each imported sheet comes before the sheet that imports it, as CSS orders them, and its own imports come before it.
  `DocumentSheets` resolves an import from the folder of the sheet that names it.
- **The document's own `<style>` rules**, after all the linked sheets, as one sheet that stays in the table only until the next document begins.
  An element's own `style` attribute takes precedence over all of these, and the cascade reads it.
- **A sheet named twice**, by two links or by two sheets that import it, appears in the list once, at the place where it was named last.
  That is where its rules would apply if it were read again.
  `DocumentSheets` finds that place without going along every chain of imports, because a few sheets that import one another many times over can have a million chains.
  First it goes from each link along the imports, in the order in which they are named, and reads the sheets.
  Then it goes from the last link to the first, and from each sheet's last import to its first, and puts each sheet on the list when it first reaches it.
  Both times it goes through a sheet again only if fewer imports lead to it than before, since imports are followed only so far below a link.
- **Only the head is parsed.**
  `DocumentSheets` stops the parser when the document's `<body>` opens, so a chapter of several megabytes costs only what its head costs.
  The parser repairs the head's mistakes as it repairs the chapter's for the importer ([XML](xml.md#repairs)), so a `<link>` or a `<meta>` without its slash does not end the head before the sheets that follow it.
  A document whose root element is not `html` has no head, and receives no sheets.
- **Each sheet is read once per book**, unless the table has no room for all of the book's rules ([below](#more-rules-than-the-table-has-room-for)).
  `DocumentSheets` identifies a book's sheets by their paths, and for a second document that links a sheet already read, it opens no file except the document itself.
  Two paths that differ only in the case of ASCII letters name one sheet, as they name one file of the book ([ZIP files](zip.md)), and `DocumentSheets` reports the path that named it first.
  It reaches the files through `epub/book_files.h`, which provides access to a book's files by their paths, one open at a time.
  Opening a file takes steps (`BeginOpen()`, then `StepOpen()` until it returns false), because a book decides how many files it has, and finding one among tens of thousands takes a long time.
  `ZipBookFiles` implements the interface for a ZIP file, and a test implements it in memory.
  A step of `ZipBookFiles` is one step of the search of the ZIP file's directory ([ZIP files](zip.md)), and the step that finds the entry opens it: at most five reads of storage.
- **The caller can pass the document in already open.**
  `Begin()` accepts either a path, or a path and a document that the caller has already opened, and reads nothing until the first step.
  When the caller passes only a path, `DocumentSheets` finds the document in the book by that path.
  When the caller passes the open document, `DocumentSheets` opens only the document's sheets, each once per book.
  A caller that has the book's package knows where each spine document is in the ZIP file, and does not need to find it by name.
  `DocumentSheets` still resolves the document's links from the path's folder.
  `DocumentSheets` reads the open document only as far as the end of its head, and never after it has opened a sheet, so the caller can pass a document that is open on the same `ByteSource` through which the book's files are read.
- **The work is done in steps.**
  A step does one step of opening a file of the book, or has the XML parser read 1 KB of the document, or has the CSS reader read 1 KB of a sheet, or moves from one sheet to another, or computes the list, and never two of these.
  Computing the list looks at each remembered import at most five times.
  However the sheets import one another, at most 849 steps of one document move from sheet to sheet (`DocumentSheets::kMostMoves`).
  Finding a sheet that lies far from the document in the ZIP file's directory, or one that the book does not have, takes a number of steps that grows with the directory.
  Each of those steps still reads at most five blocks from storage.
  The tests and the fuzz target check every step against that bound.

A link's `media` attribute, and a `<style>` element's, follow the rule for `@media` blocks ([Style sheets](css.md)).
`DocumentSheets` accepts `all`, `screen`, or "not" some other device type, and never accepts a condition in parentheses, so that the result for a book does not depend on the device that produces it.
So it does not read a sheet linked for `amzn-mobi`.
It does not read one linked for `(min-device-width: 0px)` either, which some books use to mean "any newer reader" for a second sheet.
`DocumentSheets` reads such a book's first sheet.

**Everything left out is counted.**
`DocumentSheets` counts each thing it skips by kind, and reports it, with its name, to the listener if there is one:

| What is left out | The kind it is counted as |
|---|---|
| A link or a `<style>` for another device type | `link for another medium`, `style for another medium` |
| A link or an import of something that is not a file of the book (`https://...`), or of a file the book does not have | `link to a file not in the book`, `import of a file not in the book` |
| A link after the first 8 in a document | `link over the limit` |
| An import more than 4 levels below a link | `import too deep` |
| An import of a sheet that is already on the chain of imports leading to it | `circular import` |
| An import after the first 64 in a book | `import over the limit` |
| A sheet with no room: the book already has 64 known sheets, or the memory for their names is full, or the table already holds its 64 sheets | `sheet over the limit` |
| A sheet whose file could not be read to the end; the rules read before the failure are kept | `sheet read only in part` |
| A `<style>` whose text does not fit in the remaining memory for it | `style too long` |
| An `@import` inside a `<style>`, which is not followed | `import in a style` |
| A head that could not be parsed to the end, because the document has a mistake that the parser does not repair or its file failed; the sheets named before the failure are still returned | `head read only in part` |

For each document, `DocumentSheets` counts an import that is too deep, circular, or not of a file in the book once, however many chains of imports lead to the sheet that names it.
The shortest of those chains decides whether the import is too deep or circular, and, of several of the same length, the last named.

`DocumentSheets` does not count a file that fails in a step after the one that reads its `<body>` tag as `head read only in part`, because the parser reports a tag in the same step that reads the tag's last byte.

**Where this differs from CSS.**
There are three differences, each deliberate:

- `DocumentSheets` applies a `<style>` that appears before a link after the linked sheets, where CSS would apply it before them.
- `DocumentSheets` does not see a `<style>` in the body, because it parses only the head.
- `DocumentSheets` does not read `<?xml-stylesheet?>`.

Text inside a comment is not a `<style>` element to XML, to a browser, or to `DocumentSheets`, so ignoring a `<style>` in a comment is not a difference.
Books made from Word can have `<!--[if gte mso 9]><style>...` in their documents.

**Memory.**
The object is about 2 KB.
Its caller provides two buffers.
The first holds the paths of the book's sheets, and 2 KB is recommended: in each book of `corpus/`, the documents request at most 4 sheets between them, and the names of the book's sheets occupy at most 50 bytes ("On real books", below).
The second holds one document's `<style>` text, plus one byte after each `<style>` element's text to terminate it, and 4 KB is recommended.
Between two searches `DocumentSheets` keeps nothing in the second buffer, and `SpareMemory()` returns it for the caller to use: the importer has the parser keep its batches there ([XML](xml.md)).
`DocumentSheets` reads through the XML parser, the CSS reader, and the rule table, all of which its caller already has.

`bn-css sheets` runs `DocumentSheets` over every document of a book (every file whose name ends in `.xhtml`, `.html`, or `.htm`), in the order of the ZIP file:

```
./build/host/tools/css/bn-css sheets book.epub --dropped
```

Take a book of two documents, where the first has this head,

```
<link rel="stylesheet" href="../css/book.css"/>
<link rel="stylesheet" href="../css/kindle.css" media="amzn-mobi"/>
<link rel="stylesheet" href="gone.css"/>
<style>p.first { text-indent: 0 }</style>
```

and the second has this one,

```
<link rel="alternate stylesheet" href="../css/night.css"/>
<link rel="stylesheet" href="../css/poems.css"/>
```

and where `book.css` imports `fonts.css`, and `poems.css` imports `book.css`.
For each document, the tool prints the document (`D`), the sheets it gets in the order their rules apply (`S`), and, with `--dropped`, what was left out for it (`X`).
Then it prints the totals, the checksum of what each document received, the file reads it made to find the sheets, and the count of each kind of thing left out.
Last it prints the memory that the book's rule table uses, with its counts of names, nodes, rules, and selectors and of the rules it left out:

```
D OEBPS/text/one.xhtml
S OEBPS/css/fonts.css
S OEBPS/css/book.css
S <style>
X link for another medium: ../css/kindle.css
X link to a file not in the book: OEBPS/text/gone.css
D OEBPS/text/two.xhtml
S OEBPS/css/fonts.css
S OEBPS/css/book.css
S OEBPS/css/poems.css
sheets_documents=2 sheets_unopened=0 sheets_given=6 sheets_read=3 sheets_names_bytes=75 sheets_left_out=2 sheets_own=1 sheets_absent=0 sheets_checksum=0b6cdfdb
sheets_reads=1 sheets_read_bytes=2478
left_out link_for_another_medium=1 link_to_a_file_not_in_the_book=1
css_table_bytes=100 css_table_names=3 css_table_nodes=0 css_table_rules=3 css_table_selectors=3 css_table_left_out=0
```

The tool read three sheets for the six it listed, and one document has its own `<style>` rules.
The night sheet is an alternate style sheet, which the document does not request, so it is not among the things left out.

**The spine.**
With `--spine`, the tool walks the documents of the book's spine, in reading order.
The tool opens each one from the position that the book's package records for it, and passes it in already open.
A reading application reads a book this way, and so does the book check on a device ([Reading the books on a card](book-check.md)).
The tool reads the package and the table of contents first, as the check does, so that its file reads are the check's file reads.
For the same book, whose spine lists the second document first:

```
./build/host/tools/css/bn-css sheets book.epub --spine --dropped
```

```
D OEBPS/text/two.xhtml
S OEBPS/css/fonts.css
S OEBPS/css/book.css
S OEBPS/css/poems.css
D OEBPS/text/one.xhtml
S OEBPS/css/fonts.css
S OEBPS/css/book.css
S <style>
X link for another medium: ../css/kindle.css
X link to a file not in the book: OEBPS/text/gone.css
sheets_documents=2 sheets_unopened=0 sheets_given=6 sheets_read=3 sheets_names_bytes=75 sheets_left_out=2 sheets_own=1 sheets_absent=0 sheets_checksum=624a09bd
sheets_reads=0 sheets_read_bytes=0
left_out link_for_another_medium=1 link_to_a_file_not_in_the_book=1
css_table_bytes=100 css_table_names=3 css_table_nodes=0 css_table_rules=3 css_table_selectors=3 css_table_left_out=0
```

Each document receives the same sheets as in the first run, and `DocumentSheets` leaves out the same things for it.
Only the order of the documents is the spine's, so the checksum is different.
`sheets_absent` counts the documents that the spine names and the book does not contain.
(The file is so small that the tool made no reads to find the sheets: the whole file was in the two blocks that remained in memory after the tool read the package.)
With `--by-name` as well, the tool instead finds each spine document in the ZIP file by its name, which produces the same lists and costs more reads.
"On real books", below, reports the numbers.

**The checksum** (`epub/sheets_digest.h`) summarizes in one number what the documents of a book received, so that a result from a device can be compared with the desktop's, or with any other result.
It is the CRC-32 of the following lines, each with its line ending.
For each document in turn, the lines are:

- `D` and its path;
- `S` and a path for each sheet in its list, or `S <style>` for its own rules;
- and `X`, a kind and a count for each kind of thing left out for it, in the order of `SheetLeftOut` (`epub/document_sheets.h`), such as `X link for another medium 1`.

A document that could not be opened contributes its `D` line and a line `N`.
Two results with the same checksum covered the same documents in the same order, returned the same sheets in the same order for each, and left out the same number of things of each kind for each document.

`bn-css document` finds one document's sheets in the same way, then runs through the document with them, as `bn-css cascade` does with the sheets passed to it:

```
./build/host/tools/css/bn-css document --sum book.epub OEBPS/text/one.xhtml
```

```
document d3517ed8 elements=8 lines=22 sheets=3 own_style=1 sheets_left_out=2 table_bytes=97 nodes=0 level_bytes=0 left_out=0 too_deep=0 too_many_classes=0 too_many_tests=0 most_work=18
```

**How it is tested.**
The unit tests pass it books held in memory (`tests/support/book_fakes.h`), which count every file opened and every byte read.
With them, a test verifies that `DocumentSheets` read a sheet once, read none of a body of 200 KB, and did no more work in any step than a step may.
A book in memory can take several steps to open a file, and a test abandons a search in such a book after each possible number of steps, including every step of finding the document and each sheet.
Tests with a table too small for a sheet check that a document's names leave only its own rules in the table, that the list of sheets is the same, that the next document's sheets are read again, and that the ninth document of a book gets its eight sheets where the first eight documents used up the 64.
`tests/unit/epub/document_names_test.cpp` checks what `DocumentNames` says of selectors, and that it misses none of 2,000 names and mistakes few others for them.
A test with a ZIP file of 3,000 entries checks that no step of finding a document and its sheets makes more than five reads of storage.
The tests compare `DocumentSheets` with a simple reference implementation of the same thing (`tests/support/sheets_reference.h`), which reads a whole head into lists, and calls itself for each import along every chain.
The reference gives its XML parser as much memory as the parser that `DocumentSheets` uses, because a parser's memory sets the length to which it shortens a long attribute's value ([XML](xml.md)), and has it repair the head as `DocumentSheets` does.
For documents picked at random from each of 300 randomly generated books, the two must return the same list, leave out the same things, and find the same number of rules in the document's own `<style>` elements.
The test passes every other document in already open.
In 1,500 more books, the sheets import one another again and again, in rings and far down, and `DocumentSheets` must return the list that going along every chain returns.
Another test counts the steps for a document whose links and imports make half a million chains.
The books name some of their sheets in another case than the files have.
`e2e.SheetsTool` compares `bn-css sheets` with a third implementation, in Python (`tests/e2e/reference/sheets.py`), on books that the test generates.
That implementation parses the head with Python's expat, and reads a sheet's imports with the Python CSS reader of `tests/e2e/reference/css.py`.
The test also compares `bn-css document` with the Python cascade of `tests/e2e/reference/css_cascade.py`, given the sheets that the Python implementation found, so that the path from a document's bytes to an element's style is checked end to end.
It also writes into each of its books a package whose spine lists the documents in another order, leaves some out, and names one that does not exist, and it checks that `bn-css sheets --spine` follows that order both ways, by place and by name.
The checksum is computed three separate ways: by the unit tests from lines written out by hand, by the fuzz target from the reference implementation's result, and by that end-to-end test from the Python implementation's result, never from anything the tool printed.
`tools/check-books.py` runs these comparisons on real books ([Real books](real-books.md)).

**On real books.**
`tools/check-books.py --css-report` reports what the documents of a folder of books request.
Over `corpus/`:

```
What documents ask for: 859 documents receive 1676 sheets, and 0 of the documents have rules of their own:
  sheets a book's documents ask for between them: 3 at the median, 4 for nine in ten, 4 at the most
  the most sheets that one document receives: 3 at the median, 4 for nine in ten, 4 at the most
  bytes for the names of a book's sheets: 38 at the median, 50 for nine in ten, 50 at the most
  nothing was left out

The spines, in reading order: 840 documents, and the reads of the file needed to find their sheets:
  each document opened from the place that the package records: 938 in all; for a book, 16 at the median, 102 for nine in ten, 154 at the most
  each document found in the ZIP file by its name: 1080 in all; for a book, 17 at the median, 115 for nine in ten, 185 at the most
```

The last two lines of the report show what it costs to find the sheets: a document found in the ZIP file by its name costs more reads than one opened from the position that the package records.
A search of a ZIP file's directory starts from where the last search ended, so it costs next to nothing while names are requested in the directory's own order.
A spine is often in another order, and a sheet read between two documents also moves the search.
So code that has the package opens each document from its place.

## More rules than the table has room for

The table can have no room for all the rules of a book's sheets.
It then leaves out the rules that come last, and those are the ones that CSS lets win: a document's own `<style>` rules come after every sheet's.
Most of a large sheet is of no use to any one document, because it names classes that the document does not have.
So a caller that finds the table too small can have `DocumentSheets` keep only the rules that the document can use:

1. `Overflowed()` returns true from the step in which something first had no room, and for the rest of the book.
   The caller need not finish the search.
2. The caller reads the whole document with a `DocumentNames` (`epub/document_names.h`) as the parser's handler, which records the name of each element, its id, and its classes.
3. The caller begins the document again, open and with those names.
   `DocumentSheets` forgets every sheet of the book, reads the ones that this document requests, and passes the table only the selectors whose every element, id, and class the document has (`MayMatch()`).

- **What the table leaves out this way changes nothing.**
  A selector that names something that the document does not have matches none of its elements.
  `MayMatch()` tests neither a selector's attributes nor where the elements stand, so the table also keeps rules that match nothing.
- **The names are a Bloom filter**, 8 KB of bits (`DocumentNames::kBytes`), of which each name sets three.
  It needs the same memory for any document, and never misses a name that the document has.
  It can take another name for one of the document's, and the table then keeps a rule of no use: for one name in about 11,000 where the document has 1,000 different names, and for one in 20 where it has 10,000 (calculated).
- **`RulesLeftOut()`** returns how many rules had no room even so.
- **The other limits on a book's sheets** become limits on one document's: 64 sheets, 64 imports, and the memory for their paths.
  `Overflowed()` is also true where one of those was reached, and beginning again forgets the sheets of the book's other documents.
- **Each document costs a reading of its names and of its sheets**, since the table holds nothing for the next one: any `Begin()` after one with names reads the sheets again.

The [chapter importer](chapter-import.md#more-rules-than-the-table-has-room-for) works this way.
The book check and `bn-css` do not: they give the table more room than a device's import does, and report what did not fit.
