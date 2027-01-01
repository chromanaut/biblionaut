# Limits

This document lists the limits that a card, a book, or a page can reach in the [book viewer](book-viewer.md), and what the reader sees past each limit.
Each piece's own document gives the reasons for its limits.
This document leaves out the limits on the work of one step, because they do not change what a page shows ([Time budgets](architecture.md#time-budgets)).

- **PSRAM**: the X4 and the X3 have none, and every other device has it.
- **A limit in characters** counts bytes of UTF-8 text, as a bundle does ([Segments](segment.md)), so a Chinese character counts as three.
- **The figures** are the values of the constants that the tables name.
  The desktop tools produced each figure marked "measured", for an X4 unless the text names another device.

## The limits that show most

The most visible come first:

1. **The built-in fonts have no Chinese, Japanese, or Korean characters** ([Text and fonts](#text-and-fonts)).
   The reader sees a placeholder for each such character, unless a font of the book has the character, or the card has the [optional font file](fonts.md#chinese-japanese-and-korean-text).
2. **The viewer draws no SVG that is written in a chapter itself**, and places at most eight picture boxes on a page ([Pictures](#pictures)).
   It draws an SVG file, without its text.
3. **The viewer places a table's cells side by side only if its columns fit** ([Tables, lists, and drop caps](#tables-lists-and-drop-caps)).
   An X4 fits six columns at the Medium text size.
4. **A chapter ends at a mistake in its XML that the parser does not repair** ([A chapter](#a-chapter)).
   A note tells the reader.
5. **Without PSRAM, a chapter can use about 470 style rules** ([Style sheets](#style-sheets)).
   If the chapter uses more, the importer leaves out the last rules, which in CSS override the earlier ones.
6. **Without PSRAM, a book has at most about 2,100 chapters**, or fewer if it has many other files ([A book](#a-book)).
   The device does not open a larger book.

## What the reader is told

Most limits are silent.
The viewer shows a note in these cases only (`books/src/book_notes.cpp`):

| Cause | The note |
|---|---|
| The package reader's memory | "This book is too large for this device to open." |
| The XML parser's memory, in a chapter | "The rest of this chapter is too large for this device to show." |
| A mistake in a chapter's XML | "This chapter is not formatted correctly in the book, so the rest of it cannot be shown." |
| The length of a path on the card | "The name of its file on the memory card is too long. Give the file a shorter name to read this book." |
| The card's free space | "The memory card is full. To open this book, delete files that you no longer need from the card." |

A developer can find some of the silent limits here:

- **The diagnostic stream** has a line for a picture that the viewer does not show, and for pictures past a page's eighth box.
  It also has a line for glyphs that do not fit in a page's list, and for a chapter that is too long for the viewer to count its pages.
- **The chapter's record** counts what the importer left out, such as ids, sizes of pictures, tables, languages, and style rules ([Importing a chapter](chapter-import.md)).
  `bn-bundle import` prints the counts.
- **`bn-css sheets --dropped`** lists the style sheets that the importer leaves out.

## The card and its books

| What | At most | Past it | Set by |
|---|---|---|---|
| Where a book can be | In `/books` itself | The library does not list a book in a folder there | `kBooksFolder` |
| An EPUB's file name | 246 bytes | A note asks for a shorter name | `Storage::kMaxPath` |
| An EPUB | Under 4 GB, with fewer than 65,535 files in it | The book does not open | `epub/zip.h`, which reads no ZIP64 |
| The card's file system | FAT, but not exFAT | The device does not read the card | [Storage](storage.md) |
| Books whose titles the library's index holds | 4,096 | The library shows a book without a record as new, and reads its title each time it shows the page | `LibraryIndex::kMostRecords` |
| Books listed in the order of reading | 512 | The library lists the rest by name | `ReadingOrder::kMostBooks` |

- The library lists every book in `/books`, however many there are, but a page of a long list takes longer to appear ([The library](screens.md#the-library)).
  A folder on a FAT card holds at most 65,536 entries, and a book with a long file name uses one entry and one more for each 13 characters of the name.
- If the index is full, a book that the reader opens replaces one that was never opened, or otherwise the book read longest ago ([The library's index](library-index.md#its-limits)).
- The viewer does not decrypt a book.
  If copy protection has encrypted a chapter, the viewer shows the note about a chapter that is not formatted correctly.
- The viewer keeps one place for each book ([Where a book was left](place-file.md)), and has no bookmarks.

## A book

| What | Without PSRAM | With PSRAM |
|---|---|---|
| The package reader's memory | About 50 KB | About 154 KB |
| Chapters, in a book with no other files | About 2,100 | About 6,500 |
| Other files, in a book of 20 chapters | About 3,100 | About 9,800 |

The device does not open a book that needs more memory.
The memory in the table is the sum of the package reader's budget and the memory that the importer lends the package reader ([Import memory budgets](memory-budgets.md)).
Each chapter uses 24 bytes, and every other file that the manifest lists uses 16 ([The package](package.md)).
A book with a picture for each formula can exceed the limit even if it has only a few chapters.

A book can fail sooner if its spine lists files more than once, which EPUB does not allow, or lists pictures ([Importing a book](book-importer.md)).
The spine has at most 3,072 entries without PSRAM, and 16,384 with it, because it must fit in the package reader's own budget.

| What | At most | Past it | Set by |
|---|---|---|---|
| Chapters, pictures, or contents entries | 65,535 of each | The book does not open, or its contents end there | `kBundleMostOfEach` |
| The title | 256 bytes | The importer shortens it | `Package` |
| A title in the contents | 256 bytes | The importer shortens it | `TocReader::kMaxLabel` |
| The id that a contents entry points to | 128 bytes | The entry leads to the chapter's start | `TocReader::kMaxFragment` |
| A path inside the EPUB | 512 bytes | The importer leaves out the file | `kMaxBookPath` |

## A chapter

A chapter is a document of the book's spine.
Only the maximum size of a bundle, 4 GB, limits a chapter's length.

| What | At most | Past it | Set by |
|---|---|---|---|
| Memory to parse it | 24 KB; 64 KB with PSRAM | The chapter ends there, with a note | `MemoryBudget::xmlBytes` |
| Nested elements that keep their own style | 32 | A deeper element has the style of the 32nd | `ChapterImporter::kLevels` |
| A paragraph laid out whole | 8,192 characters | The importer splits it, at a sentence's end if it can, and a new line begins there | `kSegmentMostBlockCharacters` |
| An attribute's value | 992 bytes; 2,357 with PSRAM | The parser cuts off the end of the value | `XmlTokenLimiter` |
| Pictures whose size the chapter stores | 512 | The viewer does not show the picture | `kSegmentPictures` |
| Languages | 15, of 23 bytes each | The text has the language of the surrounding text | `kSegmentLanguages` |
| Pages of ids | 128, about 23,000 ids of 16 bytes (measured) | A contents entry that points to a later id leads to the chapter's start | `kSegmentAnchorPages` |
| Blocks that the index lists | 65,536 | Reaching a later block is slower, and a saved place there is less exact | `kSegmentIndexPages` |

- **Nested elements** use up the parser's memory at about 100 elements deep without PSRAM, and about 390 with it (measured with `div` elements on the desktop, whose pointers are twice as long as the device's).
- **A mistake that the parser does not repair** ends the chapter, although a browser would continue.
  [Repairs](xml.md#repairs) lists what the parser repairs, and what it does not, such as an attribute written twice or a mistake in the DOCTYPE.
- **A long chapter can be slow to open, even if it is within every limit.**
  For the first page of a chapter, or a page at an id, the reader waits only for the start of the chapter.
  For its last page or a page in the middle, the reader waits for all of it ([The page finder](page-finder.md#the-start-of-a-chapter)).

## Style sheets

The importer keeps the rules of a book's style sheets in one table ([The rules table and the cascade](css-cascade.md)).
If the table cannot hold all of the book's rules, the importer keeps only the rules that each chapter can use ([Importing a chapter](chapter-import.md#more-rules-than-the-table-has-room-for)).
So a book's sheets can be of any size, but a book with more rules than the table holds takes longer to import.

| What | At most | Past it | Set by |
|---|---|---|---|
| Memory for the rules that a chapter can use | 24 KB; 64 KB with PSRAM | The table leaves out each rule that does not fit | `MemoryBudget::rulesBytes`, `CssRules::kMaxBytes` |
| Conditions that those rules test on surrounding elements | 255 | The table leaves out the rule | `CssRules::kMaxNodes` |
| Sheets that a document links | 8 | The importer does not read the later sheets | `DocumentSheets::kMaxLinks` |
| Sheets of a document, with their imports | 64 | The same | `DocumentSheets::kMaxSheets` |
| The sheets' paths, together | 2,048 bytes | The same | `DocumentSheets::kNamesBytes` |
| `@import` | 4 levels deep, 64 in a document's sheets | The same | `DocumentSheets::kMaxDepth`, `kMaxImports` |
| `<style>` text in a document | 4,096 bytes | The importer does not read the `<style>` | `DocumentSheets::kStyleBytes` |
| A selector list | 1,024 bytes | The importer drops the rule | `CssReader::kMaxPrelude` |
| A declaration | 512 bytes | The importer drops it | `CssReader::kMaxDeclaration` |
| A selector | 8 parts, 12 classes, 8 attribute tests | The importer drops it | `CssReader::kMaxCompounds`, `kMaxClasses`, `kMaxAttributes` |
| Classes of one element | 16 | The later ones match no rule | `CssCascade::kMaxClasses` |
| Work of testing one element's attributes | 1,000,000 bytes read or compared | The later tests do not match | `CssCascade::kMostTestWork` |

- **24 KB hold about 470 rules**, if each has one selector, its own class, and six declarations after the importer expands the shorthands (measured).
- **The limit on testing attributes** affects only a book that is written to slow the importer down.
- **The viewer also limits margins and the space between blocks** to a share of the page ([The face setting](face-setting.md#a-books-spacing-on-a-small-page)).

## Tables, lists, and drop caps

| What | At most | Past it | Set by |
|---|---|---|---|
| Columns side by side | As many as fit (below) | The viewer places the cells one below another | `BlockMeasures::narrowestColumn` |
| A row's height | The page's | The same, for that row | [The chapter pager](chapter-pager.md) |
| Columns whose widths the chapter stores | 16 | All the columns are equally wide | `kSegmentTableColumns` |
| Tables whose column widths the chapter stores | 64 in a chapter | The same | `kSegmentTables` |
| Tables inside tables | 4 deep | The inner table's text becomes part of the cell that contains it | `DocumentBlocks::kMostOpenTables` |
| Columns whose `rowspan` counts | 64 | The cells below are too far left | `DocumentBlocks::kMostTableColumns` |
| Markers of nested items on one line | 4: the item's own and three outer ones | The viewer does not show the outermost markers | `kMostOuterMarkers` |
| Reversed lists that the importer counts | 16 in a chapter | A later one without a `start` has the wrong numbers | `DocumentBlocks::kMostCountedLists` |
| A drop cap | 3 characters, 255 pixels each way | The viewer shows it as a large letter in its line of text | `kMostDroppedGlyphs` |

Columns fit if equal columns would each be at least twice as wide as the text size, with half the text size between two of them.
So on an X4 a row has at most 8 columns at the smallest text size, 6 at Medium, and 5 at the largest (measured, with the default margin).
The X3 and the T5 fit one more at most sizes.

The viewer also places a row's cells one below another if one of the cells holds:

- a table;
- a picture wider than the cell, such as an illustration beside its caption, so that the picture can use the page's width;
- a word or a number too wide for the cell, so that the viewer does not have to split it.

## Pictures

The viewer shows a small picture as a bitmap, and a larger picture in a *box*, an area of the page that it fills from the card ([Boxes and bitmaps](page-pictures.md#boxes-and-bitmaps)).
A picture needs a box if it is larger than 255 pixels on a side, or if it does not fit in the memory for small pictures.

The viewer leaves a blank space for a picture that it does not show, unless the table states something else.

| What | At most | Past it | Set by |
|---|---|---|---|
| Pictures in boxes on a page | 8 | The viewer does not show the later ones | `draw::kMostPagePictures` |
| Different small inline pictures on a page | 32, in memory shared with the page's drop caps and markers | The later ones need boxes | `PagePictures::kMostBitmaps` |
| Large inline pictures of a block, each on a separate line | 8 | The later ones stay in their lines of text, no higher than the line | `ChapterPager::kMostLonePictures` |
| An inline picture in its line of text | As high as its line, and as wide as the block's narrowest line | The viewer draws it smaller, in proportion | `FitInline()` |
| A decoded row of a picture | 16 KB, or more on a wider page | The viewer does not show a PNG or a GIF, and reads a JPEG at a smaller size | `PagePictures::RowBytesFor()` |
| A picture's pixels | 16,777,216 (4096 by 4096) | The viewer does not show it | `PictureMaker::kMostPixels` |
| A picture's rows | 65,535 | The same | `PictureMaker::kMostRows` |
| What an SVG file draws, as recorded | 2 MB | The same | `DrawingMaker::kMostRecorded` |
| The lines that an SVG file's curves and strokes become | 4,000,000 | The same | `DrawingMaker::kMostLines` |
| What an SVG file defines for later use | 24 KB | The viewer does not draw the parts that use a later definition | `DrawingMaker::kDefinitionBytes` |
| A progressive JPEG's scans of gray | 16, or as many as fit in the memory for them | The viewer shows the picture less exactly, from the earlier scans | `JpegReader::kMostScans` |
| A progressive JPEG's file | 8 MB | The viewer shows the picture soft, from its first scan | `PagePictures::kMostCopyBytes` |
| A book's pictures cached on the card | 2 GB, more than 20,000 as large as an X4's page | The viewer empties the cache, and makes each picture again when it shows the page | `PictureCache::kMostFileBytes` |
| Sizes of one picture in that cache | 8 | The viewer makes the older ones again when it shows their pages | `PictureCache::kLooks` |

**The viewer does not show these pictures**, whatever their size:

- a drawing written in a chapter as an `svg` element, or a chapter that is an SVG file; the importer keeps only the pictures inside a drawing ([A document's blocks](document-blocks.md));
- a cover that is an SVG file ([Page pictures](page-pictures.md#pictures-that-are-not-shown));
- an interlaced PNG or GIF;
- these kinds of JPEG, which `draw::JpegReader` rejects as `kUnsupported` ([JPEG](pictures.md#jpeg)):
  - lossless pictures, and any with arithmetic coding;
  - samples of 12 or 16 bits;
  - a number of components other than one (gray) or three (YCbCr), such as CMYK;
  - color stored as RGB, as an Adobe marker or components named R, G, and B indicate;
  - a brightness stored at a lower resolution than a color component;
  - a height that the file states only after its first scan (`DNL`).

The viewer shows these files only in part:

- **An SVG file** that an `img` names: without its text, its pictures, and the effects that the renderer leaves out ([A whole file](svg.md#a-whole-file)).
- **An animated GIF**: only its first image.
- **A progressive JPEG**: at an eighth of its size, which looks soft, if the viewer cannot copy the file to the card ([Progressive JPEGs](page-pictures.md#progressive-jpegs)).
  The viewer tries again each time it shows the page.

**The memory for a decoded row limits a PNG's width.**
The PNG reader needs memory for a row at its full width, and 1 KB more.
On an X4, the limit is 15,360 pixels of 8-bit gray, 5,120 of 8-bit RGB, and 3,840 of 8-bit RGB with transparency (calculated).

**This memory does not limit a JPEG's width**, because the JPEG reader can read a picture at a half, a quarter, or an eighth of its size.
The picture maker chooses the smallest of these that is at least as large as the picture on the page.
If the rows do not fit at that size, the maker reads the picture smaller and enlarges it, which looks softer.

**A large picture also takes time.**
An X4 needs about 13 s to prepare a PNG photograph of 4 megapixels when it first shows the page ([Making a picture](pictures.md#making-a-picture)).

## Text and fonts

| What | At most | Past it | Set by |
|---|---|---|---|
| Sizes of body text on a device | Every whole size from 22 to 38 pixels | The menu offers no other size | `fonts::kRuntimeBodySizes` |
| Faces in one paragraph | 8 | The viewer shows the text in the paragraph's own face | `FaceMeasure::kMostStyles` |
| Faces in memory at once | 16 | The same | `FontImage::kMostHeld` |
| The indentation from spaces at the start of a line, in a block that preserves white space | Half of the paragraph's narrowest line, or less if the first word needs the space | The viewer indents the line by less | `ParagraphSetter::kIndentShare` |
| A word that the viewer can hyphenate | 63 letters | The viewer breaks the word without a hyphen | `Hyphenator::kMaxLetters` |

- **Characters**: a device's built-in fonts have Latin, Greek, Cyrillic, punctuation, symbols, and [fifteen other scripts](fonts.md#built-in-font-partition), such as Arabic, Hebrew, and Devanagari.
- **Mixed directions**: the viewer orders the words of one line at a time.
  A line runs from right to left if its block does, or if the line's first letter that has a direction belongs to a right-to-left script.
  The rest of the paragraph does not affect the line's direction.
  The fonts document lists the other differences from a browser ([The order of words on a line](fonts.md#the-order-of-words-on-a-line)).
- **Hyphenation**: the firmware has a table for American English only, and does not hyphenate text in another language.
  Other tables would take more flash ([Hyphenation](hyphenation.md)).
- **Left out**: the importer leaves out mathematics (MathML) and ruby annotations, but keeps the base text that an annotation explains ([Computed element styles](element-styles.md)).

[Fonts](fonts.md) gives the size of a device's fonts partition, and the limits of `bn-font`.

## Pages and the menu

| What | At most | Past it | Set by |
|---|---|---|---|
| Pages in a chapter that have numbers | 15,360, beginning in its first 262,144 blocks | The viewer shows no page numbers in that chapter, or in the rest of a [section](section-pages.md) that contains it | `PageCount::kMostPages` |
| Chapters of one section whose page counts the viewer keeps | 128 | After a jump within the section, the page number can appear one page late | `SectionPages::kMostKept` |
| Glyphs on a page | 3,072; 2,048 or fewer without PSRAM | The viewer does not draw the rest | `GlyphPanel::kMostGlyphs`, `FontBudget::kSmallReaderPlacements` |
| Lines on a page, counting each cell's | 128 | The page ends early, and the next page has the rest | `PageFinder::kMostLines` |
| Memory for a page's drop caps, markers, and small inline pictures | 16 KB; 4 KB without PSRAM | The viewer draws no marker, an inline picture needs a box, and a drop cap needs room in the list of glyphs | `BookViewer::kBitmapBytes` |
| Earlier pages that Up shows exactly as the reader saw them | 32 | Up fills the page from its end, so its top can differ | `BookViewer::kPagesRemembered` |
| Presses that wait | 16 | The viewer drops a further press | `BookViewer::kMostWaiting` |
| A title above or below a page, and the book's title at the end of a book | 160 bytes | The title ends with an ellipsis, as it does if the line is too short | `ScreenText::kMostShortenedBytes` |
| Levels that the contents indent | 5 | The menu indents a deeper entry as the fifth | `MenuDrawer::kMostIndent` |
| Entries that the menu searches under a heading without a chapter, for one with a chapter | 16 | Choosing the heading does nothing | `MenuContents::kMostUnderHeading` |
| Chapters that fail to import ahead | 8 | The viewer imports each chapter when the reader reaches it | `ImportAheadChooser::kMostFailed` |
| References that the menu offers for a page | 32, each shown with 32 bytes of its marker | The menu leaves out the rest | `PageDrawer` |
| Footnotes open at once | 8 | The eighth note offers no references | `FootnoteStack::kMostOpen` |

- **Page numbers**: a chapter of prose is unlikely to reach the limit.
  Counting a long chapter takes time, which the viewer spreads over page turns, and the number stays blank until the viewer finishes ([The lines above and below a page](book-viewer.md#the-lines-above-and-below-a-page)).
- **Glyphs**: a page of prose does not reach the limit, because it has about 840 characters at the smallest text size on an X4.
  Without PSRAM, [shaped words](fonts.md#memory-for-shaped-words) use part of the list's memory, so the viewer can leave blank spaces for some words on a dense page.
- **Footnotes**: the viewer can make mistakes in a book that does not mark its notes.
  The importer recognizes an unmarked reference by its raised text, so it can miss a reference, or mistake another raised link for a reference ([Importing a chapter](chapter-import.md)).
  If the list of notes has no marks either, a note can end too early ([Where a note ends](footnotes.md#where-a-note-ends)).

## Raising a limit

Most limits cost memory: a page's while the viewer is open, and a book's or a chapter's during an import.
Some have another cost:

- **The package reader and the table of rules share one piece of memory**, so raising both budgets by the same amount costs that amount once ([Import memory budgets](memory-budgets.md)).
- **The table of rules** stores positions in 16 bits, so it cannot exceed 65,535 bytes.
- **The sizes of a chapter's pictures** fill one page of the segment writer's memory.
- **The widths of a table's columns, and the length of a block**, are part of the bundle's format.
- **The length of a block** also bounds how much text the pager lays out above a page that begins partway down a paragraph ([Segments](segment.md)).
  `PageCount` stores a position in a block in 14 bits, so a block of more than 16,383 characters needs a change there too.

**A higher limit does not change a book that is already imported**, because the importer applies its limits when it imports a chapter.
If you raise an import limit, also raise `kImportTextRules` or `kImportVersion`, so that the viewer imports every book again ([Importing a chapter](chapter-import.md), The versions).
