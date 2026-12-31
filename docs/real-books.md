# Real books

The tests build most of the books they read, so that a test can state exactly what the tool should find in each one.
A book built for a test contains only what the test's author thought of.
`corpus/` holds 28 books that nobody in this project built: 16 from Project Gutenberg, 7 from Standard Ebooks, and 5 of the International Digital Publishing Forum's EPUB 3 samples.
Between them, they include:

- eleven languages in six writing systems (Latin, Greek, Cyrillic, Chinese, Arabic, and Hebrew, the last two written from right to left);
- EPUB 2 and EPUB 3;
- tables of contents of both kinds;
- verse, plays, and pictures;
- a book with 1,647 notes, and one with 10,281 formulas in MathML;
- books with their own fonts;
- documents outside the reading order;
- a fixed layout whose pages are SVG files.

`corpus/README.md` lists them, with the source of each and the terms under which it is distributed, which are not this project's license.
The repository keeps them byte for byte as they were downloaded.

`tools/check-books.py` runs `bn-zip`, `bn-xml`, `bn-epub`, `bn-css`, `bn-png`, `bn-gif`, `bn-jpeg`, `bn-bundle`, and `bn-pages` over every EPUB under a folder, and compares what each tool reports about a book with Python's reading of the same book:

```
tools/check-books.py corpus
tools/check-books.py --tools build/host ~/books
```

```
28 books: 1228 entries in their ZIP files, 945 XML documents with 1899986 events, 840 documents in their spines, 79 readings of tables of contents with 3914 entries, 77 style sheets with 1430 rules, 1676 sheets asked for by 859 documents, 44969 properties set for 15299 elements of 141 documents, 80 PNG pictures of 62626058 pixels, 0 GIF pictures of 0 pixels, 45 JPEG pictures of 46766091 pixels, 28 bundles of 2385 records.
Memory for the rows of a book's widest PNG picture, in bytes: 5824 at the median, 6624 for nine in ten, 6624 at the most; over the 18 books that have one.
Memory for the rows of a book's widest JPEG picture read at its whole size, in bytes: 22528 at the median, 29952 for nine in ten, 40960 at the most; over the 17 books that have one.
A book's bundle before any chapter is imported, in bytes: 16384 at the median, 36864 for nine in ten, 49152 at the most; its pictures: 1 at the median, 12 for nine in ten, 38 at the most; the entries of its contents: 33 at the median, 145 for nine in ten, 153 at the most.
An X4, which has as little memory as any device, refuses 0 of the books whose bundles were made.
The documents of their spines, imported: 834 whole, 0 cut-short, 0 refused, 6 no-document, by the tool and by Python alike; the chapters have 53662 blocks and 17096154 characters.
Their pictures: 103, of which 103 are the book's and 76 stand alone, each in its order among those that Python finds in the documents by their addresses; 0 that Python finds are not written, because they are hidden.
The sizes of the pictures that their directories list: 103 read, 0 with no size, each as a second reading of the file finds it; 0 drawings not compared, because the second reading does not round their lengths.
Their tables' cells: 6492 in 65 tables, of which 153 span more than one row or column and 39 are in a table inside another, each in its order among those that Python finds; 771 that Python finds have no block, are hidden or are not cells by their style; 0 chapters not compared, because something hidden or not a cell shifts the cells after it.
bn-pages walked 61 of the chapters, in 121 pages of 2204 lines: it reached every page three ways, and all three agree.
Of the 834 documents of their spines, a book's largest paragraph, in bytes: 3824 at the median, 21717 for nine in ten, 141354 at the most; the most paragraphs in one of its documents: 123 at the median, 1050 for nine in ten, 2108 at the most; the most ids in one: 15 at the median, 123 for nine in ten, 501 at the most.
Items of the spines that are not XHTML by their media type, and were not counted: 6 of the kind svg.
28 of the 28 books that NOT-COMPARED covers have the counts that it states of what their chapters lack and of what was not compared.
28 files listed in SHA256SUMS: all there and unchanged.
The tools and Python agree about every book.
```

- **The ZIP file**: `bn-zip list` lists the same entries as Python's `zipfile`, in the same order and with the same details.
  `bn-zip check` inflates every entry and finds its checksum correct.
  `bn-zip cat` also reads out a few entries, and the script compares each one byte for byte with Python's reading.
- **The XML**: for every document that `bn-xml book` parses, the number of events and their checksum match what Python's expat finds in it.
  Each parser must accept as XML every document that the other accepts.
- **The package**: every line of `bn-epub info` matches the line that ElementTree's reading of the package file produces, the checksum included.
- **The table of contents**: for the table of contents that the firmware uses, and for each kind the book has, every entry of `bn-epub toc` matches the entry that ElementTree's reading of that file produces, and so does their checksum.
- **The style sheets**: for every sheet that `bn-css book` reads, the checksum, the rules, the declarations, and the count of skipped items match a second reading of the sheet ([Style sheets](css.md) describes that reading).
  The family class of each of the book's `font-family` values matches a second computation ([Font family classes](css-families.md)), and so does what decided the class: a keyword, a known name, or neither.
- **A document's style sheets**: every document that `bn-css sheets` processes receives the same sheets, in the same order, as a second implementation in Python finds for it, with the same items skipped, kind for kind ([A document's style sheets](document-sheets.md) describes that implementation).
  The script skips and counts a book for which the tool reports that it had no room for a sheet, or could not read a sheet to its end, because the second implementation does not compute those cases.
  The script makes the same comparison for the documents of the book's spine, in reading order, by the checksum of the sheets that they all receive: it compares the checksum that `bn-css sheets --spine` prints with the one that it computes from the second implementation.
  The tool must reach that checksum both ways: with each document opened from its place, and with each document found by its name.
- **What the rules produce**: for the first few documents of a book, up to 1,500 elements in total, the checksum of what `bn-css document` assigns each element matches the checksum of what a second computation assigns it.
  The tool finds the document's sheets itself; the script passes the second computation the sheets that the second implementation found.
  The second computation is slow, which is why it does not cover every document.
- **Computed element styles**: for the same documents, what `bn-css document --styles` reports for each element matches a second computation, by checksum, with the same count of each kind of skipped item and of the languages named.
- **A document's blocks**: for the same documents, the blocks that `bn-css document --blocks` produces from each document, with their records and how their text is laid out, match by checksum the blocks a second computation produces, with the same count of each kind of block and of the other things counted about them.
- **The pictures**: every PNG that `bn-png book` reads has the header, the ending, the rows, and the checksum of their gray levels that a second reading by Python produces ([Pictures](pictures.md) describes that reading).
  So does every GIF that `bn-gif book` reads, along with the extensions it skipped.
  So does every JPEG that `bn-jpeg book --reduce 8` reads at an eighth of its size, the scale at which the arithmetic of `JpegReader` and that of the second reading are the same.
  Both read a progressive JPEG by every scan that holds Y, which at an eighth is every scan of its DC coefficients, and must decode and leave out the same number of scans.
- **The bundle**: `bn-bundle make` builds the book's bundle.
  The script reads the bundle's bytes a second way, looks for each thing at the offset that the format defines for it, and compares what it finds with the book as `zipfile` and ElementTree read it.
  The comparison covers what the header page records about the EPUB (its size, the checksum of its ZIP directory, the checksum of its package); the title, author, language, and identifier; a record for every document of the spine and every picture, with the location that `zipfile` reports for the file; and every entry of the table of contents that the firmware uses.
  `bn-bundle info` must then print what that second reading produces, line for line ([The bundle](bundle.md#a-bundle-made-from-a-book)).

  The script runs `bn-bundle` without `BN_DEVICE`, so the tool provides the package reader with as much memory as any book needs.
  The script then has `bn-bundle make` build each bundle again with the memory that an X4 provides, which is as little as any device does ([Import memory budgets](memory-budgets.md)), and lists the books that it refuses.
  An X4 cannot open those books, which is a limit and not a difference: they do not make the script fail.
  Any other failure of that second `make` is a difference.
- **The chapters**: `bn-bundle import` then imports every document of the spine into that bundle ([Importing a chapter](chapter-import.md)), and the script compares how each import ended with the book as Python reads it.
  How each import must end depends on what Python finds:

  - whole, where Python's expat reads the document to its end;
  - where expat does not, whole if the importer's parser repaired the document's mistakes ([XML](xml.md#repairs)), or else cut short or refused, with the reason not-XML; or only cut short or refused, where expat's first error is one that the parser does not repair (an attribute given twice, an encoding that the parser does not read);
  - refused, where the book has no such file;
  - as no document, where the item's media type is not XHTML.

  Python's reading cannot predict that the parser runs out of memory, which cuts a chapter short or refuses it; the script lets such a chapter pass and counts it on a separate line.
  It counts the chapters that are whole after repairs on a line of their own too.
  For each chapter that the import leaves whole, and that Python's expat reads to its end, a second reader of the segment format (the one `e2e.SegmentTool` uses) reads the chapter's pictures from its segment.
  They must appear, in order, among the pictures that Python's expat finds in the document, an `img` by its `src` and an `image` by its `href`, each with the number that the manifest assigns to the file its address points to.
  Pictures that Python finds and the chapter does not have are hidden (`display: none`, [Computed element styles](element-styles.md)), which only the cascade knows; the script counts them.
  Each picture that the chapter's directory lists must have the size that a second reading of its file finds, or no size where that reading finds none.
  A PNG's and a JPEG's size come from the second readings described in [Pictures](pictures.md), a GIF's from its two numbers, and a drawing's from its first element where its lengths are whole numbers of pixels.
  The script counts a drawing whose lengths are not whole numbers of pixels, and does not compare it.
  The script records each cell that contains the chapter's blocks once, at the cell's first block.
  Those cells must appear in order among the cells that Python's expat finds in the document, which the script lays out by HTML's rules from the document's `table`, `tr`, `td`, and `th` elements and their spans ([A document's blocks](document-blocks.md) describes them).
  Cells that Python finds and the chapter does not have are cells that hold nothing, a cell that holds only another table or a formula, hidden cells, and a `td` that a style sheet makes part of a line; the script counts them.
  The script counts a chapter in which one of those shifts the cells after it, which only the cascade knows, and does not compare it.
- **The pages**: `bn-pages walk` walks the first three chapters of each book that have text and no more than 12,000 characters of it ([A chapter in pages](pages.md)).
  The walk must find that three ways of reaching each page agree: going down from the chapter's first line, going up to the page above each page, and entering at a place in each line.
  It must also find that the chapter has the blocks and characters that the import reported.
  The script walks only these first few short chapters because a walk lays out a chapter several times over, and the tools built with sanitizers are slow at it.
  `--walk-all` walks every chapter of every book, which the optimized tools do in seconds per book.

**What it counts without comparing.**
The script compares these figures with nothing that a tool reports.
It counts them so that anyone who sizes a piece of the firmware for real books has the figures at hand.
For every XHTML document of each book's spine, the script counts the paragraphs and the ids, and reads each document once, however often the spine names it:

- **A paragraph** is a stretch of text that `tools/layout-text.py` treats as one paragraph: the text between the starts and ends of block elements (the script reads that list of elements from there).
  Its size is the size of that text in UTF-8, after the script collapses each run of white space to one space and turns each `br` into a line end.
  Text inside `head`, `script`, `style`, `svg`, or `math` is not part of a paragraph, and an element with no text, such as a picture alone, is not a paragraph.
- **An id** is the value of any element's `id`, wherever it is in the document, or of an `a` element's `name` where that element has no `id`.
  An id that appears twice in a document counts once.

The line that begins `Of the` reports, book by book, the largest paragraph and the most paragraphs and ids in one document.
The script does not read a spine item whose media type is not XHTML.
The line after `Of the` reports how many such items there are of each kind (the six in `corpus/` are the pages of the book laid out in SVG), and another line reports how many spine items are files the book does not have, if there are any.
`--document-report` prints more: the spread of each figure over the documents, how many documents have a paragraph over each of a few sizes, and the five books with the most of each, by the document that has it:

```
tools/check-books.py --document-report corpus
```

```
The documents of the spines: 834 of them, in 27 books:
  bytes of a document: 10769 at the median, 132402 for nine in ten, 2020786 at the most
  paragraphs in a document: 21 at the median, 109 for nine in ten, 2108 at the most
  bytes of a document's largest paragraph: 1195 at the median, 2939 for nine in ten, 141354 at the most
  ids in a document: 1 at the median, 16 for nine in ten, 501 at the most
  bytes of the names of a document's ids: 10 at the median, 162 for nine in ten, 4508 at the most
  bytes of the longest name of an id in a document: 10 at the median, 22 for nine in ten, 47 at the most
  documents with a paragraph over 4, 8, 16, 32 and 64 KB: 46, 29, 18, 5, 3
  the books with the largest paragraphs, in bytes:
      141354  pg24264-images-3.epub: OEBPS/2938539401917988555_24264-0-1.txt.xhtml
       26241  pg14741-images-3.epub: OEBPS/6968912479258425706_14741-h-0.htm.xhtml
       21717  pg7000-images-3.epub: OEBPS/6692091177720485162_7000-h-2.htm.xhtml
       21383  pg4300-images-3.epub: OEBPS/1471490836921852263_4300-h-18.htm.xhtml
       16499  adam-smith_the-wealth-of-nations.epub: epub/text/chapter-5-1.xhtml
  the books with the most paragraphs in one document:
        2108  adam-smith_the-wealth-of-nations.epub: epub/text/chapter-1-11.xhtml
        1438  pg4300-images-3.epub: OEBPS/1471490836921852263_4300-h-15.htm.xhtml
        1050  pg1012-images-3.epub: OEBPS/7872976103240418525_1012-h-2.htm.xhtml
         750  pg17489-images-3.epub: OEBPS/8334475935261823288_17489-h-3.htm.xhtml
         537  william-shakespeare_hamlet.epub: epub/text/act-3.xhtml
  the books with the most ids in one document:
         501  adam-smith_the-wealth-of-nations.epub: epub/text/endnotes-1.xhtml
         142  moby-dick.epub: OPS/toc.xhtml
         123  pg24264-images-3.epub: OEBPS/2938539401917988555_24264-0-5.txt.xhtml
          82  pg22367-images-3.epub: OEBPS/380337140494991823_22367-h-0.htm.xhtml
          67  pg17489-images-3.epub: OEBPS/8334475935261823288_17489-h-0.htm.xhtml
  the books with the largest documents, in bytes:
     2020786  linear-algebra.epub: EPUB/xhtml/fcla-xml-2.30li58.xhtml
      358772  adam-smith_the-wealth-of-nations.epub: epub/text/chapter-1-11.xhtml
      258985  pg24264-images-3.epub: OEBPS/2938539401917988555_24264-0-7.txt.xhtml
      255032  pg4300-images-3.epub: OEBPS/1471490836921852263_4300-h-15.htm.xhtml
      210832  pg26731-images-3.epub: OEBPS/408209634455667199_26731-h-0.htm.xhtml
```

The script reads the documents with Python's `html.parser`, which accepts whatever a document contains however badly it is formed; the script counts and reports any document on which the parser fails.
`e2e.DocumentCount` checks the counting on two books that it builds, whose paragraphs and ids the test's author counted by hand while writing the books.
The books contain a paragraph inside another paragraph's block, a line end, text in the head and in a picture, an id that appears twice, a document that the spine names twice, a picture in the spine, and a spine item whose file the book does not have.

Where the tools and Python differ about a book, the script prints a line starting `DIFFERENT` for each difference, at most four for each kind of check, and exits with 1.
It uses the tools in `build/host-release` if they are built there, and otherwise those in `build/host`.
`--tools` names another build, and `--zip`, `--xml`, `--epub`, `--css`, `--png`, `--gif`, `--jpeg`, `--bundle`, and `--pages` each name one tool.

**What the script does not compare.**
Some of what a tool gets wrong looks to the script like content that a style sheet hides: a lost picture, a lost cell, or a wrong cell, which makes the cells of its chapter differ from Python's.
So the script only counts them, and in most folders it reports the counts and passes.
A folder may hold a file named `NOT-COMPARED`, which states the counts of each book in the folder or below it, and there a book whose counts differ from the stated ones is reported as `DIFFERENT`.
`corpus/` has one, so a cell or a picture that the importer loses or gets wrong in those books fails `e2e.Corpus`.
Each line is a count, its name, and the book, a line that begins with `#` is a comment, and a count that has no line is 0:

```
# A cell that holds only another table, whose cells the chapter has.
1  cells-not-written  gutenberg/pg28885-images-3.epub
```

The names are these:

- `cells-not-written` and `pictures-not-written`: the cells and the pictures that Python finds and the chapters do not have;
- `chapters-with-cells-not-compared`: the chapters whose cells are not, in order, among those that Python finds;
- `sizes-not-compared`: the drawings whose size the script does not work out;
- `chapters-short-of-memory`: the chapters that the parser's memory cut short or refused;
- `chapters-repaired`: the chapters that are whole after repairs, whose pictures and cells the script does not compare;
- `book-chapters-not-compared`, `book-contents-not-compared`, `book-sheets-not-compared`, and `book-spine-sheets-not-compared`: 1 for a book whose chapters, table of contents, documents' sheets, or spine's sheets the script did not compare;
- `documents-with-cascade-not-compared` and `documents-with-blocks-not-compared`: the documents that the script skipped because the tool left something out of them.

When a change moves a count, find out why, and change the line in the same change if the new count is right.
The script prints a line starting `MISSTATED` for each line of the file that it cannot use, and exits with 1.
CTest's `e2e.BookCounts` checks all of this on a book that it builds, with a `bn-bundle` that imports the book's chapter wrongly in one way at a time.

The script also checks a folder that contains a file named `SHA256SUMS` against that file: every file listed must be present with that SHA-256, and every EPUB in the folder or below it must be listed.
That check catches a book in `corpus/` that someone changed, or added without its line.
The script prints a line starting `CHANGED` for each file that is not as listed, and exits with 1.

CTest runs the script over `corpus/` as `e2e.Corpus`.
It is just as useful over any folder of books on the computer at hand, with the `host-release` tools.

`tests/corpus-costs.txt` records what it costs a device to import these books and lay them out in pages, as the import check and the pages check count it, and `e2e.CorpusCosts` catches every change to those costs in an optimized build, and in other builds over eight of the books ([What the real books cost](costs.md)).
`tests/drawn-pages/` records a handful of their pages, drawn as a device draws them, and `e2e.DrawnPages` catches every change to them ([Drawn pages and screens](drawn-pages.md)).

The script's readings by Python have to be as careful as the tools are.
Some books store entry names in UTF-8 without the ZIP file's flag that marks them so, and Python's `zipfile` decodes such a name as CP437.
So the script reads a name's bytes as UTF-8 whether or not the flag is set, as the tools do, and `e2e.EpubTool` builds a book of that kind.
