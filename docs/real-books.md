# Real books

Most tests build the books that they read, so that they can state exactly what the code should find.
Such a book contains only what the author of the test thought of.
So `corpus/` also has 28 books that nobody in this project made.
Of these, 16 are from Project Gutenberg, 7 are from Standard Ebooks, and 5 are EPUB 3 samples of the International Digital Publishing Forum.
Together, they have:

- eleven languages in six writing systems (Latin, Greek, Cyrillic, Chinese, Arabic, and Hebrew), of which Arabic and Hebrew run from right to left;
- EPUB 2 and EPUB 3, and both kinds of table of contents;
- verse, plays, and pictures;
- a book with 1,647 notes, and one with 10,281 formulas in MathML;
- books with their own fonts;
- documents outside the reading order;
- a fixed layout whose pages are SVG files.

[`corpus/README.md`](../corpus/README.md) lists the books, with the source and the terms of each.
Those terms are not this project's license, and the repository keeps each file unchanged.

Three end-to-end tests use these books:

- `e2e.Corpus` runs `tools/check-books.py`, which this document describes.
  It compares what the tools report about each book with Python's reading of the book.
- `e2e.CorpusCosts` compares the work that a device does to import the books and lay them out with a baseline ([What the real books cost](costs.md)).
- `e2e.DrawnPages` compares a few of their pages, drawn as a device draws them, with a baseline ([Drawn pages and screens](drawn-pages.md)).

## Running the script

`tools/check-books.py` runs `bn-zip`, `bn-xml`, `bn-epub`, `bn-css`, `bn-png`, `bn-gif`, `bn-jpeg`, `bn-bundle`, and `bn-pages` over every EPUB under a folder:

```
tools/check-books.py corpus
tools/check-books.py --tools build/host ~/books
```

It uses the tools from `build/host-release` if they are there, and otherwise from `build/host`.
`--tools` names another build, and options such as `--zip` each name one tool.
Use the optimized tools for a large folder.

The script prints a line that starts with `DIFFERENT` for each difference, at most four for each kind of check, and then exits with 1.
This is the output for `corpus/`, shortened:

```
28 books: 1228 entries in their ZIP files, 945 XML documents with 1899986 events, 840 documents in their spines, ...
Memory for the rows of a book's widest PNG picture, in bytes: 5824 at the median, 6624 for nine in ten, 6624 at the most; over the 18 books that have one.
Memory for the rows of a book's widest JPEG picture read at its whole size, in bytes: 22528 at the median, 29952 for nine in ten, 40960 at the most; over the 17 books that have one.
...
An X4, which has as little memory as any device, refuses 0 of the books whose bundles were made.
The documents of their spines, imported: 834 whole, 0 cut-short, 0 refused, 6 no-document, by the tool and by Python alike; the chapters have 53662 blocks and 17096154 characters.
...
bn-pages walked 61 of the chapters, in 121 pages of 2204 lines: it reached every page three ways, and all three agree.
...
28 of the 28 books that NOT-COMPARED covers have the counts that it states of what their chapters lack and of what was not compared.
28 files listed in SHA256SUMS: all there and unchanged.
The tools and Python agree about every book.
```

## What the script compares

Except for the pages, the script compares each tool with a second implementation in Python, which has none of the firmware's code.
Most of these implementations are modules in `tests/e2e/reference/`, which the end-to-end tests use too.

| Part of the book | Compared with |
|---|---|
| ZIP entries | Python's `zipfile`: the directory, every checksum, and the bytes of a few entries |
| XML documents | Python's expat: the number of events, their checksum, and whether the document is XML at all |
| The package | ElementTree: each line of `bn-epub info` |
| Tables of contents, NCX and nav | ElementTree: each entry |
| [Style sheets](css.md) | Their rules, and the [class of each font family](css-families.md) |
| [A document's style sheets](document-sheets.md) | The sheets that each document receives, and one checksum of the sheets of all the documents in the spine |
| [The cascade](css-cascade.md), [computed styles](element-styles.md), and [blocks](document-blocks.md) | The checksum of each, for the first few documents |
| [Pictures](pictures.md) | The header, and the checksum of the gray rows, of each PNG, GIF, and JPEG |
| [The bundle](bundle.md) | Its bytes, read by the offsets of the format |
| [Chapters](chapter-import.md) | How each import ends, and the order of the pictures and the table cells |
| [Pages](pages.md) | `bn-pages walk` itself, which reaches each page in three ways, and the numbers of blocks and characters that the import reported |

Some comparisons have limits:

- **The cascade.**
  The second computation is slow, so it covers at most `MAX_CASCADE_DOCUMENTS` documents of a book, with at most `MAX_CASCADE_ELEMENTS` elements in total.
- **JPEGs.**
  Both readers decode at an eighth of the size, the scale at which both calculate in whole numbers and so get the same pixels.
- **Pages.**
  A walk lays out a chapter several times, so the script walks only the first few chapters of a book that have text but are short (`MAX_WALKED_CHAPTERS`, `MAX_WALKED_CHARACTERS`).
  `--walk-all` walks every chapter.
- **Names.**
  Some books store names in UTF-8 without the ZIP flag for UTF-8, and Python's `zipfile` decodes such a name as CP437.
  The script reads the bytes of every name as UTF-8, as the tools do.

### How an import must end

Python's reading of a document decides how `bn-bundle import` may end:

| Python finds | The chapter must be |
|---|---|
| A document that expat reads to its end | whole |
| A mistake that the parser may repair ([Repairs](xml.md#repairs)) | whole, or cut short or refused as not XML |
| A mistake that the parser does not repair, such as an attribute given twice | cut short or refused as not XML |
| No such file in the book | refused |
| An item whose media type is not XHTML | no document |

The parser may also run out of memory, which Python cannot predict.
The script accepts such a chapter, and counts it.

For each chapter that is whole without repairs, the script also reads the pictures and the table cells from the chapter's [segment](segment.md):

- The document must have the chapter's pictures in the same order, and each picture must have the number of the right file in the manifest.
  Each size in the chapter's directory must equal the size that a second reading of the file finds.
  The script does not compare the size of a drawing whose lengths are not whole numbers of pixels.
- The document must have the chapter's cells in the same order.
  The script places the document's cells by HTML's rules, from `table`, `tr`, `td`, and `th`, and their spans.

### The memory of an X4

`bn-bundle make` normally gives the package reader as much memory as any book needs.
No device has less memory than an X4 ([Import memory budgets](memory-budgets.md)).
The script therefore makes each bundle again with the memory of an X4, and lists the books that the tool then refuses.
An X4 cannot open those books.
That is a limit of the device, so it does not make the script fail.

## What the script cannot compare

A style sheet can hide a picture or a cell, and the importer then leaves it out of the chapter.
Python's reading does not apply style sheets, so the script cannot distinguish hidden content from content that the importer lost.
The importer also writes no block for a cell that has no content, or that has only another table or a formula.
The script counts what the chapters lack, and passes.

To make the script fail for such a loss, put a file named `NOT-COMPARED` in the folder, as `corpus/` does.
The file states the counts of each book in the folder or below it, and the script reports a book with other counts as `DIFFERENT`.
Each line has a count, its name, and the book.
A line that begins with `#` is a comment, and a count without a line is 0:

```
# A cell that holds only another table, whose cells the chapter has.
1  cells-not-written  gutenberg/pg28885-images-3.epub
```

If your change moves a count, find out why.
Change the line in the same change if the new count is right.

These are the names of the counts:

- `cells-not-written` and `pictures-not-written`: the cells and the pictures that Python finds and the chapters do not have.
- `chapters-with-cells-not-compared`: the chapters whose cells do not match the cells that Python finds, because a hidden cell moves the cells after it, or because the importer made a mistake.
- `sizes-not-compared`: the drawings whose size the script does not calculate, and the pictures that it cannot read from the ZIP file.
- `chapters-short-of-memory`: the chapters for which the parser ran out of memory.
- `chapters-repaired`: the chapters that are whole after repairs, whose pictures and cells the script does not compare.
- `book-chapters-not-compared`, `book-contents-not-compared`, `book-sheets-not-compared`, and `book-spine-sheets-not-compared`: 1 for a book whose chapters, table of contents, documents' sheets, or spine's sheets the script did not compare.
- `documents-with-cascade-not-compared` and `documents-with-blocks-not-compared`: the documents that the script skipped because they exceed a limit of the tool.

The script prints a line that starts with `MISSTATED` for each line of the file that it cannot use, and exits with 1.

## Files that changed

If a folder has a file named `SHA256SUMS`, the script checks that each file in that list is there and has the SHA-256 that the list states.
It also checks that the list has every EPUB in the folder or below it.
The script prints a line that starts with `CHANGED` for each problem, and exits with 1.
So `e2e.Corpus` fails if someone changes a book in `corpus/`, or adds one without its line.

## Figures for sizing the firmware

The script also counts the paragraphs and the ids of each XHTML document in the spines.
It does not compare these figures with anything.
Use them to choose a limit or the size of a buffer:

- A **paragraph** is the text between the starts and ends of block elements, by the rules of `tools/layout-text.py`.
  Its size is in bytes of UTF-8, with each run of white space as one space.
- An **id** is the `id` of an element, or the `name` of an `a` element without an `id`.

`--document-report` prints how the figures vary over the documents, and names the documents with the most of each:

```
The documents of the spines: 834 of them, in 27 books:
  bytes of a document: 10769 at the median, 132402 for nine in ten, 2020786 at the most
  paragraphs in a document: 21 at the median, 109 for nine in ten, 2108 at the most
  bytes of a document's largest paragraph: 1195 at the median, 2939 for nine in ten, 141354 at the most
  ...
  documents with a paragraph over 4, 8, 16, 32 and 64 KB: 46, 29, 18, 5, 3
  the books with the largest paragraphs, in bytes:
      141354  pg24264-images-3.epub: OEBPS/2938539401917988555_24264-0-1.txt.xhtml
  ...
```

`--css-report` prints what the CSS reader skips in the books' style sheets, how much memory the rules of a book need, and how many sheets its documents receive.

## Tests

- `e2e.BookChapters` checks the comparison of chapters, with fake versions of `bn-bundle` and `bn-pages` that report something wrong.
- `e2e.BookCounts` checks `NOT-COMPARED` and the report about an X4, with a fake `bn-bundle` that imports a chapter wrongly in one way at a time.
- `e2e.DocumentCount` checks the counts of paragraphs and ids, on two books whose counts the test states.
- `e2e.EpubTool` includes a book with UTF-8 names that lack the flag.
