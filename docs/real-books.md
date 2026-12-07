# Real books

The tests make most of the books they read, so that a test can say exactly what should be found in one.
A book made for a test has only what its writer thought of.
`corpus/` holds 28 that nobody here made: 16 from Project Gutenberg, 7 from Standard Ebooks, and 5 of the International Digital Publishing Forum's EPUB 3 samples.
Between them: eleven languages in six kinds of writing (Latin, Greek, Cyrillic, Chinese, Arabic and Hebrew, the last two read from right to left); EPUB 2 and EPUB 3; tables of contents of both kinds; verse, plays and pictures; a book with 1,647 notes and one with 10,281 formulas in MathML; books with their own fonts; documents out of the reading order; and a fixed layout whose pages are SVG files.
`corpus/README.md` lists them, with where each came from and the terms it is passed on under, which are not this project's licence.
They are kept byte for byte as they were fetched.

`tools/check-books.py` runs `bn-zip`, `bn-xml`, `bn-epub`, `bn-css`, `bn-png`, `bn-gif`, `bn-jpeg`, `bn-bundle` and `bn-pages` over every EPUB under a folder, and compares what each says of a book with a reading of the same book by Python:

```
tools/check-books.py corpus
tools/check-books.py --tools build/host ~/books
```

```
28 books: 1228 entries in their ZIP files, 945 XML documents with 1899986 events, 840 documents in their spines, 79 readings of tables of contents with 3914 entries, 77 style sheets with 1406 rules, 1676 sheets asked for by 859 documents, 42384 properties set for 15299 elements of 141 documents, 80 PNG pictures of 62626058 pixels, 45 JPEG pictures of 46766091 pixels, 28 bundles of 2385 records.
Memory for the rows of a book's widest PNG picture, in bytes: 9602 at the median, 11202 for nine in ten, 11202 at the most; over the 18 books that have one.
Memory for the rows of a book's widest JPEG picture read at its whole size (a progressive one at an eighth), in bytes: 22528 at the median, 29952 for nine in ten, 40960 at the most; over the 17 books that have one.
A book's bundle before any chapter is imported, in bytes: 16384 at the median, 36864 for nine in ten, 49152 at the most; its pictures: 1 at the median, 12 for nine in ten, 38 at the most; the entries of its contents: 33 at the median, 145 for nine in ten, 153 at the most.
The documents of their spines, imported: 834 whole, 0 cut-short, 0 refused, 6 no-document, by the tool and by Python alike; the chapters have 53355 blocks and 17096266 characters.
Their pictures: 103, 103 of them the book's and 79 standing by themselves, each in its order among those Python finds in the documents by their addresses; 0 that Python finds are not written, being hidden or in a rule.
The sizes of the pictures their directories list: 103 read, 0 of none, each as a second reading of the file has it; 0 drawings not compared, whose lengths the second reading does not round.
Their tables' cells: 6492 in 65 tables, 153 spanning more than one row or column and 39 in a table inside another, each in its order among those Python finds; 266 that Python finds have no block, are hidden or are made no cell; 0 chapters not compared, where something hidden or made no cell moves the cells after it.
61 of the chapters walked, in 120 pages of 2170 lines: every page come to three ways, and all agree.
Of the 834 documents of their spines, a book's largest paragraph, in bytes: 3824 at the median, 21717 for nine in ten, 141354 at the most; the most paragraphs in one of its documents: 123 at the median, 1050 for nine in ten, 2108 at the most; the most ids in one: 15 at the median, 123 for nine in ten, 501 at the most.
Items of the spines that are not XHTML by their media type, and were not counted: 6 of the kind svg.
28 files listed in SHA256SUMS: all there and unchanged.
The tools and Python agree about every book.
```

- **The ZIP file**: every entry `bn-zip list` gives is the entry Python's `zipfile` finds; `bn-zip check` inflates every entry and finds its checksum right; and a few entries are read out and compared byte for byte.
- **The XML**: every document `bn-xml book` parses has the events, in number and by checksum, that the expat in Python finds in it, and one that either takes for XML the other must too.
- **The package**: every line of `bn-epub info` is the line a reading of the package file by ElementTree comes to, the checksum among them.
- **The table of contents**: every entry of `bn-epub toc`, for the table the book is read by and for each kind it has, is the entry a reading of that file by ElementTree comes to, and so is their checksum.
- **The style sheets**: every sheet `bn-css book` reads has the checksum, the rules, the declarations and the count of things passed over that a second reading of it comes to ([Style sheets](css.md) has what that reading is); and the book's `font-family` values come to the kinds of face, by keyword, by a known name or by nothing, that a second working-out of them comes to ([Font family classes](css-families.md)).
- **What a document asks for**: every document `bn-css sheets` goes through is given the sheets, in the order, that a second finding in Python gives it, and what was left out is the same kind for kind ([A document's style sheets](document-sheets.md) has what that finding is).
  A book where the tool says it had no room for a sheet, or could not read one to its end, is passed over and counted: the second finding does not work those out.
  The same is done for the documents of the book's spine, in reading order, by the checksum of what they are all given: `bn-css sheets --spine` against that checksum worked out from the second finding; and the tool has to come to it both ways, with each document opened from its place and with each found by its name.
- **What the rules come to**: for the first few documents of a book, up to 1,500 elements between them, what `bn-css document` gives each element is what a second working-out gives it, by checksum: the tool finding the document's sheets itself, the second working-out given those the second finding has.
  The second working-out is slow, which is why it is not every document.
- **What each element comes to**: for the same documents, what `bn-css document --styles` says of each element is what a second working-out of that says, by checksum, with the same count of each kind of thing left out and of the languages named.
- **A document's blocks**: for the same documents, the blocks `bn-css document --blocks` makes of each, with their records and how their text is set, are those a second working-out makes, by checksum, with the same count of each kind of block and of what else is counted of them.
- **The pictures**: every PNG `bn-png book` reads has the header, the ending, the rows and the checksum of their gray that a second reading of it by Python comes to ([Pictures](pictures.md) has what that reading is); so has every GIF `bn-gif book` reads, with the extensions it passed over; and so has every JPEG `bn-jpeg book --reduce 8` reads, at an eighth of its size, where the reader's arithmetic and the second reading's are the same.
- **The bundle**: `bn-bundle make` makes the book's bundle, and a second reading of the bundle's bytes, by the places the format gives things, is set beside the book as `zipfile` and ElementTree read it: what the header page says of the EPUB (its size, the checksum of its ZIP directory, the checksum of its package), the title, author, language and identifier, a record for every document of the spine and every picture with where `zipfile` says the file is, and every entry of the table of contents the book is read by.
  `bn-bundle info` then prints what that reading comes to, line for line ([The file a book is imported into](bundle.md#a-bundle-made-from-a-book)).
- **The chapters**: `bn-bundle import` then imports every document of the spine into that bundle ([Importing a chapter](chapter-import.md)), and how each ended is set beside the book as Python reads it: whole where Python's expat reads the document to its end; cut short, or refused, as no XML where it does not; refused where the book has no such file; and no document where the item is not XHTML by its media type.
  A chapter cut short or refused for want of memory for the parser is not something that reading foresees: it is let by, and counted in a line of its own.
  And each chapter imported whole has its pictures read from its segment by a second reader of the format's bytes (the one `e2e.SegmentTool` has): in their order, they have to be among the pictures Python's expat finds in the document, an `img` by its `src` and an `image` by its `href`, each with the number the manifest gives the file its address is to.
  Those Python finds and the chapter has not are what is hidden or in a rule, which only the cascade knows; they are counted.
  Each picture the chapter's directory lists has the size a second reading of its file gives, or none where that gives none: a PNG's and a JPEG's by the second readings of [Pictures](pictures.md), a GIF's by its two numbers, a drawing's worked out from its first element where its lengths are whole numbers of pixels; a drawing whose lengths are not is counted and not compared.
  The cells its blocks are in, each at its first block, have to be among the cells Python's expat finds in the document, in their order, laid out by HTML's rules from the document's `table`, `tr`, `td` and `th` and their spans ([A document's blocks](document-blocks.md) has them).
  Those Python finds and the chapter has not are cells with no text, what is hidden, and a `td` a sheet makes part of a line; they are counted.
  A chapter where one of those moves the cells after it, which only the cascade knows, is counted and not compared.
- **The pages**: `bn-pages walk` goes through the first three chapters of each book that have text and no more than 12,000 characters of it ([A chapter in pages](pages.md)).
  It has to find that every page going down from the chapter's first line, the page above each, and the page a place in each line is entered at agree, and that the chapter has the blocks and the characters importing it said.
  Only the first few and the short, since a walk sets a chapter several times over and the tools built with sanitizers are slow at it; `--walk-all` walks every chapter of every book, which the optimised tools do in seconds a book.

**What it counts and compares with nothing.**
These are set beside nothing a tool says; they are counted so that what real books hold is at hand when something is sized for it.
Of every XHTML document of each book's spine, read once however often the spine names it, the script counts the paragraphs and the ids:

- **A paragraph** is where `tools/layout-text.py` has one: the text between the starts and ends of block elements (the script takes that list from there).
  Its size is that text in UTF-8, with white space in a row made one space and a `br` made a line end.
  What is in `head`, `script`, `style`, `svg` or `math` is no part of it, and an element with no text, a picture alone, is no paragraph.
- **An id** is the value of any element's `id`, wherever in the document it is, or of an `a`'s `name` where it has no `id`.
  One given twice in a document counts once.

The line that begins `Of the` has, book by book, the largest paragraph and the most paragraphs and ids in one document.
An item of a spine that is not XHTML by its media type is not read: the line after it says how many there are of each kind (the six in `corpus/` are the pages of the book laid out in SVG), and another says how many are files the book does not have, where any are.
`--document-report` says more: the spread of each figure over the documents, how many have a paragraph over each of a few sizes, and the five books with the most of each, by the document that has it:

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

The reading is Python's `html.parser`, which takes what a document has however badly it is formed; one it gives up on is counted and said.
`e2e.DocumentCount` checks the counting on two books it makes, whose paragraphs and ids were counted as they were written: a paragraph inside another's block, a line end, text in the head and in a picture, an id given twice, a document the spine names twice, a picture in the spine and an item that is no file.

Where they differ it prints a line for each difference, starting `DIFFERENT`, and ends with 1.
It takes the tools from `build/host-release` if they are built there, or else from `build/host`; `--tools` names another build, and `--zip`, `--xml`, `--epub`, `--css`, `--png`, `--jpeg` and `--bundle` one tool each.

A folder with a file named `SHA256SUMS` in it is checked against that file as well: every file listed has to be there with that SHA-256, and every EPUB in the folder has to be listed.
That is how a book in `corpus/` that has been changed, or added without its line, is found.

CTest runs it over `corpus/` as `e2e.Corpus`.
It is as useful over any folder of books on the computer at hand: a few hundred take some seconds with the `host-release` tools.

What importing these books and setting them in pages costs a device, as the import check and the pages check count it, is kept in `tests/corpus-costs.txt`, and `e2e.CorpusCosts` holds every change to it ([What the real books cost](costs.md)).
A handful of their pages, drawn as a device draws them, are kept in `tests/drawn-pages/`, and `e2e.DrawnPages` holds every change to them ([Pages as a device draws them](drawn-pages.md)).

Its readings by Python have to be as careful as the tools are.
The first book it met whose names are UTF-8 without the ZIP file saying so was read rightly by the tools and wrongly by Python's `zipfile`, which takes such names for another encoding; the readings now take a name's bytes as UTF-8 whatever the flag says, and `e2e.EpubTool` makes a book of that kind.
