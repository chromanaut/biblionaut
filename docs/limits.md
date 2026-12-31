# Limits

This document lists the limits that a card, a book, or a page can reach in the [book viewer](book-viewer.md), and what someone reading the book sees past each one.
Each piece's own document explains its limits and the reasons for them; this one shows them side by side, so that it is clear which of them affect reading.

- **It leaves out the limits on one step's work**, such as how many tags the importer reads before it returns.
  They keep the buttons answering ([Architecture](architecture.md)), and no page shows them.
- **A device without PSRAM** is the X4 or the X3, and a device with PSRAM is the T5, the PaperS3, the Metalio E-Ink 4 Plus, the Eegoread A4, or the Metalio E-Ink 4.
- **A character** is a byte of text, as everywhere in a bundle ([Segments](segment.md)), so a Chinese character counts as three.
- **The figures** are the constants in the code, except where the text says that a figure was measured or calculated.
  Figures measured on the desktop come from the tools and the desktop application, with an X4 simulated unless the text names another device.

## The limits that show most

These are the limits that change what a reader sees most, the most visible first.

1. **The built-in fonts have no Chinese, Japanese, or Korean characters** ([Text and fonts](#text-and-fonts)).
   The reader sees the mark for a missing character in place of each one, unless the book has a font with the character that the viewer can use, or the card has [the optional font file](fonts.md#chinese-japanese-and-korean-text).
   Of the 4,380 characters that the Chinese novel in `corpus/` draws, 4,282 are in no face of the default image (measured on the desktop).
2. **The viewer draws no SVG written in a chapter itself, and places at most eight picture boxes on a page** ([Pictures](#pictures)).
   It draws an SVG file, without its text.
   It can also place up to 32 distinct small inline pictures if they fit in the memory that they share with drop caps and markers.
   Pictures that do not fit need a box, and the viewer leaves them blank if all eight boxes are in use.
3. **A table has its cells side by side only while its columns fit** ([Tables, lists, and drop caps](#tables-lists-and-drop-caps)): six columns on an X4 at the Medium size.
4. **A chapter ends at a mistake in its XML that the reader does not repair** ([A chapter](#a-chapter)).
   The reader repairs the mistakes that books commonly make, as a browser reads past them; at another, the chapter ends, with a note.
5. **A chapter can use about 470 style rules without PSRAM** ([Style sheets](#style-sheets)).
   Past that, it loses its last rules, which are the ones that CSS lets win.
6. **Without PSRAM, a book has at most about 2,100 distinct chapters**, or fewer where it has many other files ([A book](#a-book)).
   The device does not open a larger book.

## What the reader is told

Most limits are silent.
The viewer shows a note in these cases only:

| Past the limit | The note |
|---|---|
| The package reader's memory | "This book is too large for this device to open." |
| The XML parser's memory, in a chapter | "The rest of this chapter is too large for this device to show." |
| A chapter that is not well-formed | "This chapter is not formatted correctly in the book, so the rest of it cannot be shown." |
| A path on the card | "The name of its file on the memory card is too long." |
| The card's free space | "The memory card is full." |

The rest leave one of these traces:

- **A line in the diagnostic stream**: a picture that is not shown and why, pictures past a page's eighth box, glyphs past a page's list, and a chapter too long to count its pages.
- **The count of things left out in the chapter's record** ([Importing a chapter](chapter-import.md)), which `bn-bundle import` prints as `left_out`: ids, pictures' sizes, tables, languages, elements nested too deeply, elements whose attributes take too much work to test, and style rules that the chapter can use and that had no room.
- **Nothing in the viewer**: style sheets that had no room.
  `bn-css sheets --dropped` lists them.

## The card and its books

| What | At most | Past it | Set by |
|---|---|---|---|
| Where a book can be | The top of `/books` | A book in a folder there is not listed | `kBooksFolder` |
| An EPUB's file name | 246 bytes | A note asks for a shorter name | `Storage::kMaxPath` |
| An EPUB | Under 4 GB, with fewer than 65,535 files in it | The book does not open | `epub/zip.h` reads no ZIP64 |
| The card's file system | FAT, so no exFAT | The card is not read | [Storage](storage.md) |
| Files open at once | 8 | No book reaches it | `Storage::kMaxOpen` |

- The library lists every book in `/books`, however many there are.
  It keeps the names of a page of them at a time, and reads the whole folder again for each page that it has not kept, so a page of the list takes longer to appear on a card of more books ([The library](screens.md#the-library)).
- The library lists the 512 books read last in the order in which they were read, and every other book by name ([The order of the books](library-index.md#the-order-of-the-books)).
- The library's index holds the title, the author, and the progress of 4,096 books ([The library's index](library-index.md#its-limits)).
  Past that, a book that the reader opens replaces one that was never opened, or else the one read longest ago.
  The library shows a book without a record as new, and reads its title from the EPUB each time it shows the page.
- A folder on a FAT card holds at most 65,536 entries.
  A book takes one, and one more for each 13 characters of its name where the name does not fit the short form of 8 characters and an ending of 3.
- The viewer does not decrypt a book.
  A chapter that copy protection has encrypted is not XML, and its note says that it is not formatted correctly.
- The viewer keeps one place for each book ([Where a book was left](place-file.md)), and has no bookmarks.

## A book

| What | Without PSRAM | With PSRAM | Past it |
|---|---|---|---|
| The package reader's memory | about 50 KB | about 154 KB | The book does not open |
| Distinct chapters, with no other files | about 2,100 | about 6,500 | The same |
| Other files, in a book of 20 chapters | about 3,100 | about 9,800 | The same |

The memory is the package reader's budget and the chapter importer's working memory (`ChapterImporter::kWorkBytes`), which the book importer lends it ([Import memory budgets](memory-budgets.md)).
The package reader uses 8 bytes for each document of the spine and 16 for each file that the manifest lists, and a chapter is both ([The package](package.md)).
Where the spine lists each chapter once, the package needs 24 bytes per chapter and 16 per other file.
Each repeat in the spine costs another 8 bytes.
The spine must fit in the package reader's own block, so it can have at most 3,072 entries without PSRAM or 16,384 with it, even if the manifest leaves some of the lent memory free.
A book whose formulas are each a picture can exceed the limit with a few chapters, at about 3,100 pictures.
Without PSRAM, the importer has room for 18,968 bytes of the book's paths, which take 6 bytes for each entry of the spine and each picture, and a bit more for each entry ([Importing a book](book-importer.md)).
A book whose package fits can need more only if its spine lists files again, which EPUB does not allow, or lists pictures, which the viewer does not show as chapters.
Such a book does not open.
The largest package in `corpus/` needs 3,672 bytes.

| What | At most | Past it | Set by |
|---|---|---|---|
| Chapters, pictures, or contents entries | 65,535 of each | The book does not open, or its contents end there | `kBundleMostOfEach` |
| The title | 256 bytes | It is cut short | `Package` |
| A title in the contents | 256 bytes | It is cut short | `TocReader::kMaxLabel` |
| The id a contents entry points to | 128 bytes | The entry leads to the chapter's start | `TocReader::kMaxFragment` |
| A path inside the EPUB | 512 bytes | The file it names is left out | `kMaxBookPath` |

The package reader's memory stops a book long before 65,535 chapters or pictures.

## A chapter

A chapter is a document of the book's spine.
Its length in itself has no limit short of a bundle's 4 GB.

| What | At most | Past it | Set by |
|---|---|---|---|
| Memory to parse it | 24,576 bytes; 65,536 with PSRAM | The chapter ends there, with a note | `MemoryBudget::xmlBytes` |
| Nested elements that keep their own style | 32 | A deeper element has the 32nd's style | `ChapterImporter::kLevels` |
| A paragraph laid out whole | 8,192 characters | The importer cuts it, at a sentence's end where it can, and a new line begins there | `kSegmentMostBlockCharacters` |
| An attribute's value | 992 bytes; 2,357 with PSRAM | It loses its end | `XmlTokenLimiter` |
| Pictures whose size is kept | 512 | The picture is not shown | `kSegmentPictures` |
| Languages | 15, of 23 bytes each | The text has the language of the text around it | `kSegmentLanguages` |
| Pages of ids | 128 | A contents entry that points to a later id leads to the chapter's start | `kSegmentAnchorPages` |
| Blocks that the index lists | 65,536 | Reaching a later block is slower, and a saved place there is less exact | `kSegmentIndexPages` |

- **Nested elements** exhaust the parser's memory at about 100 elements deep without PSRAM, and at about 390 with it (measured on the desktop, whose pointers are twice as long as the device's, with `div` elements).
  The deepest element in `corpus/` is 24 deep.
- **The pages of ids** hold about 23,000 ids whose names are 16 bytes long (measured on the desktop).
  The most ids in one document of `corpus/` is 501.
- **One chapter in `corpus/` names 15 languages**, the etymology in *Moby-Dick*, so it has no room for another.
- **A mistake in the XML that the parser does not repair** ends the chapter, where a browser would go on: a name that is not a name, an attribute written twice, a mistake in the DOCTYPE, or an encoding that the parser does not read ([XML](xml.md#repairs)).
  The parser repairs the mistakes that books commonly make: a tag closed out of turn, an element never closed, a `<br>` without its slash, a name such as `&nbsp;` in a document that names no DTD, an `&` or a `<` that begins nothing, and others.
  The repairs take 1,696 bytes of the parser's memory.
- **A long chapter is slow before it is wrong.**
  Any press but Down abandons the import ahead of a chapter on a device without PSRAM, so the reader may have to wait for a long one ([The book viewer](book-viewer.md#its-limits)).
  For the first page of a chapter, or a page at an id, the reader waits only for the start of the chapter, and for its last page or a page in the middle, for all of it ([The page finder](page-finder.md#the-start-of-a-chapter)).

## Style sheets

The importer reads the sheets that a chapter names, and keeps the rules of every sheet that it has read for the book in one table ([A document's style sheets](document-sheets.md), [The rules table and the cascade](css-cascade.md)).
Where a book has more rules than the table has room for, the importer keeps, for each chapter, only the rules that the chapter can use ([Importing a chapter](chapter-import.md#more-rules-than-the-table-has-room-for)).
So the size of a book's sheets has no limit of its own.

| What | At most | Past it | Set by |
|---|---|---|---|
| Memory for the rules that a chapter can use | 24,576 bytes; 65,535 with PSRAM | The table leaves out each rule that does not fit | `MemoryBudget::rulesBytes`, `CssRules::kMaxBytes` |
| Conditions that those rules test on the elements around | 255 | The rule is left out | `CssRules::kMaxNodes` |
| Sheets that a document links | 8 | The later sheets are not read | `DocumentSheets::kMaxLinks` |
| Sheets that a document requests, with their imports | 64 | The same | `DocumentSheets::kMaxSheets` |
| The sheets' paths, together | 2,048 bytes | The same | `DocumentSheets::kNamesBytes` |
| `@import` | 4 levels deep, 64 in a document's sheets | The same | `DocumentSheets::kMaxDepth`, `kMaxImports` |
| `<style>` text in a document | 4,096 bytes | The `<style>` is not read | `DocumentSheets::kStyleBytes` |
| A selector list | 1,024 bytes | The rule is dropped | `CssReader::kMaxPrelude` |
| A declaration | 512 bytes | It is dropped | `CssReader::kMaxDeclaration` |
| A selector | 8 parts, 12 classes, 8 attribute tests | It is dropped | `CssReader::kMaxCompounds` and the two after it |
| Classes of one element | 16 | The later ones match no rule | `CssCascade::kMaxClasses` |
| Work of testing one element's attributes | 1,000,000 bytes read or compared | The later tests do not pass | `CssCascade::kMostTestWork` |

- **The table of rules** holds about 470 rules in 24 KB, where each rule has one selector, a class of its own, and six declarations once its shorthands are expanded (measured on the desktop).
  The largest table in `corpus/` is 4,939 bytes, but nearly all of those books are in the public domain, and a publisher's style sheet can be much larger.
  Such a sheet is often a template, of which each chapter uses a few dozen rules.
- **An element whose attributes take too much work to test** keeps all its text, and may look different from what the book's sheets say: a rule that tests an attribute may not apply to it, or to the elements inside it and after it.
  Only a book made to be slow has such an element: no element in `corpus/` needs a thousandth of that work.
- **A book whose rules do not fit takes longer to import**, because the importer reads each chapter twice and its sheets again for each chapter.
- **The viewer also limits what a book's styles may do**: a margin to 15% of the page's width on each side, the space between blocks to a quarter of its height, and others ([The face setting](face-setting.md#a-books-spacing-on-a-small-page)).
  Those limits are choices about small pages, not room that runs out.

## Tables, lists, and drop caps

| What | At most | Past it | Set by |
|---|---|---|---|
| Columns side by side | As many as fit (below) | The cells stand one below another | `BlockMeasures::narrowestColumn` |
| A row's height | The page's | The same, for that row | [The chapter pager](chapter-pager.md) |
| Columns with widths of their own | 16 | All the columns are equally wide | `kSegmentTableColumns` |
| Tables with such columns | 64 in a chapter | The same | `kSegmentTables` |
| Tables inside tables | 4 deep | The inner table's text belongs to the cell around it | `DocumentBlocks::kMostOpenTables` |
| Columns whose `rowspan` counts | 64 | The cells below stand too far left | `DocumentBlocks::kMostTableColumns` |
| Markers of nested items on one line | 4: the item's own and three outer | The outermost are missing | `kMostOuterMarkers` |
| Reversed lists that are counted | 16 in a chapter | A later one without a `start` has the wrong numbers | `DocumentBlocks::kMostCountedLists` |
| A drop cap | 3 characters, 255 pixels each way | It stands in its line as a large letter | `kMostDroppedGlyphs` |

A row with a table inside one of its cells also has its cells one below another.
So does a row with a picture wider than its cell, such as a plate beside its caption, so that the picture has the page's width.
A row with a word or a number too wide for its cell also has its cells one below another, so that the reader does not see the word in two pieces.

The columns, if they were even, would each be at least twice as wide as the text size, with half that size between two columns.
So these are the most columns that a row has side by side (measured on the desktop, in pages with the viewer's margin of 8 pixels):

| Text size | X4 | X3 | T5 |
|---|---|---|---|
| Smallest (22 pixels) | 8 | 9 | 9 |
| Small (26) | 7 | 8 | 8 |
| Medium (30) | 6 | 7 | 7 |
| Large (34) | 5 | 6 | 6 |
| Largest (38) | 5 | 5 | 5 |

The widest table in `corpus/`, in *The Wealth of Nations*, has ten columns, so no size shows its rows side by side.

## Pictures

The viewer leaves a blank space for a picture that it does not show, except where the table says otherwise.
To place a picture, the viewer needs its size in the chapter's directory, which holds up to 512 picture sizes.
If a book's paths leave too little room for the size reader in the [reader workspace](import-memory.md), the importer uses the XML parser's memory after reading the document.

| What | At most | Past it | Set by |
|---|---|---|---|
| Pictures placed as boxes on a page | 8 | The later ones are not shown | `draw::kMostPagePictures` |
| Different small inline pictures on a page | 32, in 16 KB shared with the page's drop caps and markers | The later ones count toward the eight | `PagePictures::kMostBitmaps` |
| Large inline pictures of a block, each on a line of its own | 8 | The later ones stay in their lines of text, no higher than the line | `ChapterPager::kMostLonePictures` |
| An inline picture that stays in its line of text | As high as its line, and as wide as the block's narrowest line | It is drawn smaller, in proportion | `FitInline()` |
| A picture's rows as they are read | 16,384 bytes, or more on a wider page | A PNG or a GIF is not shown, and a JPEG is read smaller | `PagePictures::RowBytesFor()` |
| A picture's pixels | 16,777,216 (4096 by 4096) | It is not shown | `PictureMaker::kMostPixels` |
| A picture's rows | 65,535 | It is not shown | `PictureMaker::kMostRows` |
| A book's pictures kept ready on the card | 2 GB: more than 20,000 as large as an X4's page | The viewer empties the book's file, and makes each picture again when its page is shown | `PictureCache::kMostFileBytes` |
| Sizes of one picture kept ready on the card | 8 | The viewer makes the older ones again when their pages are shown | `PictureCache::kLooks` |
| What an SVG file draws, as recorded | 2 MB; an engraving of 3.5 MB records 0.86 MB | It is not shown | `DrawingMaker::kMostRecorded` |
| The lines that an SVG file's curves and strokes become | 4,000,000; an engraving of 3.5 MB makes fewer than 600,000 | It is not shown | `DrawingMaker::kMostLines` |
| What an SVG file defines for later use | 24,576 bytes | The parts that use the rest are not drawn | `DrawingMaker::kDefinitionBytes` |
| A progressive JPEG's scans of gray | 16, or as many as fit in 32 KB | The viewer shows the picture from the earlier scans, less exact | `JpegReader::kMostScans` |
| A progressive JPEG's file | 8 MB | The viewer shows the picture soft, from its first scan | `PagePictures::kMostCopyBytes` |

The viewer stores a small picture once for each size on the page.
Each occurrence takes one place in the glyph list.
A picture wider or higher than 255 pixels needs a box, as does one whose pixels and record do not fit in the remaining bytes.
Each distinct picture and size also takes space in the book's file of pictures on the card, 95 KB for one as large as an X4's page.

**The viewer does not show these at all**, whatever their size:

- a drawing written in a chapter as an `svg` element, or a chapter that is an SVG file; the importer keeps only the pictures inside a drawing ([A document's blocks](document-blocks.md));
- a cover that is an SVG file, on the sleep screen or in the library ([Page pictures](page-pictures.md));
- an interlaced PNG or GIF;
- a JPEG in CMYK, with 12 bits a sample, or with arithmetic coding ([Pictures](pictures.md)).

It shows an SVG file that an `img` names, but not the text, the pictures, and the effects in it that the renderer leaves out ([A whole file](svg.md#a-whole-file)).
It shows the first image of an animated GIF.
It shows a progressive JPEG as sharp as any other, from a copy of the file that it writes to the card and removes again ([Page pictures](page-pictures.md#progressive-jpegs)).
Where it cannot write the copy, as on a full card, it shows the picture soft, because it then reads the file's first scan alone, at an eighth of the picture's size.
It tries the copy again each time the picture's page is shown.

**The room for rows is a limit on a PNG's width**, because the PNG reader holds a row at its full width, and 1 KB more (calculated from `PngReader::RowBytesFor()`).
These are the widths on an X4, and a wider page has more room: 3% more on an X3, 7% on a T5 ([Page pictures](page-pictures.md#memory)).

| PNG | Widest shown, in pixels |
|---|---|
| Gray or a palette, 8 bits | 15,360 |
| Gray with transparency, 8 bits | 7,680 |
| RGB, 8 bits | 5,120 |
| RGB with transparency, 8 bits | 3,840 |
| RGB, 16 bits | 2,560 |
| RGB with transparency, 16 bits | 1,920 |

**The room for rows does not limit a JPEG's width.**
The JPEG reader can read a picture at a half, a quarter, or an eighth of its size, and the picture maker chooses the smallest of those that is still at least as large as the picture is shown.
The room grows with the page's width so that the rows of a 4:2:0 JPEG always fit at that size.
Where those of another JPEG do not, such as one whose color is sampled once for every four rows, the maker chooses the next smaller size and enlarges the result, which is softer.

**Time is a limit too.**
A photograph of 4 megapixels in a PNG takes 13 s to make on an X4 ([Making a picture](pictures.md#making-a-picture)).
The cache spares the reader that the second time ([The picture cache](picture-cache.md)).

## Text and fonts

| What | At most | Past it | Set by |
|---|---|---|---|
| The fonts image | 14 MB | `fonts-flash` rejects the image | `app/firmware/partitions.csv` |
| A glyph's bitmap | 255 pixels each way | `bn-font` reports an error | `tools/font/build.cpp` |
| Kerning classes in a face | 255 first and 255 second | `bn-font` builds the face without kerning, and warns | `tools/font/kerning.cpp` |
| Ligatures in a face | 255, of 3 characters each | `bn-font` leaves out the rest, and counts them | `tools/font/ligatures.cpp` |
| Sizes of body text on a device | Every whole size from 22 to 38 pixels | The menu offers no other size | `fonts::kRuntimeBodySizes` |
| Sizes of text in the desktop's raster image | 16, from 6 to 96 pixels | The menu does not offer the rest | `FaceSetting::kMostSteps`, `tools/font/preset.cpp` |
| Faces in one paragraph | 8 | The text is in the paragraph's own face | `FaceMeasure::kMostStyles` |
| Faces held at once | 16 | The same | `FontImage::kMostHeld` |
| The indentation from spaces at the start of a line, in a block that preserves white space | Half of the paragraph's narrowest line, or less if the first word needs the room | The line is indented by less | `ParagraphSetter::kIndentShare` |
| A word that can be hyphenated | 63 letters | It breaks with no hyphen | `Hyphenator::kMaxLetters` |

- **Font files take the same room at every size.**
  A device's [fonts partition](fonts.md#built-in-font-partition) holds each TrueType file once, and keeps its last MiB for cached glyphs.
  The desktop's raster image holds every glyph once for each size and style.
- **The characters** that a device can draw from its built-in fonts are Latin, Greek, Cyrillic, punctuation, and symbols, and those of [fifteen other scripts](fonts.md#built-in-font-partition), such as Arabic, Hebrew, and Devanagari.
  The desktop viewer draws only the characters in its raster image.
- **Shaping and direction** ([Embedded fonts in the book viewer](fonts.md#embedded-fonts-in-the-book-viewer)): the viewer shapes each word by itself, and orders the words of one line at a time.
  So letters do not join across a change of style.
  A line runs from right to left if its block does, or if the line's first letter that has a direction belongs to a right-to-left script, whatever the rest of the paragraph holds.
  Where a line has an inline picture, or ends in a hyphen that the viewer adds, its words stay in the order of the book's text.
- **Hyphenation** has a table for American English only, 38 KB of flash, and text in another language is not hyphenated.
  A table for German would take 234 KB ([Hyphenation](hyphenation.md)).
- **Not shown**: mathematics (MathML) and ruby annotations, which the importer leaves out, with the base text of a ruby kept ([Computed element styles](element-styles.md)).

## Pages and the menu

| What | At most | Past it | Set by |
|---|---|---|---|
| Pages in a chapter that have numbers | 15,360, beginning in its first 262,144 blocks | The line below the page has no number in that chapter, nor in the rest of a section that the chapter is part of | `PageCount::kMostPages` |
| Chapters of one section whose pages the viewer keeps | 128 | After a jump within the section, the number can appear a page later | `SectionPages::kMostKept` |
| Glyphs on a page | 3,072, or at most 2,048 without PSRAM | The rest are not drawn | `GlyphPanel::kMostGlyphs`, `FontBudget::kSmallReaderPlacements` |
| Lines on a page, counting each cell's | 128 | The page ends early, and the rest is on the next | `PageFinder::kMostLines` |
| Memory for a page's bitmaps: drop caps, markers, and small inline pictures | 16,384 bytes, or 4,096 without PSRAM | A marker is not drawn, an inline picture takes one of the eight boxes, and a drop cap needs room in the list of glyphs | `BookViewer::kBitmapBytes` |
| Pages that Up shows exactly as they were | 32 | Up fills the page from its end, so its top can differ | `BookViewer::kPagesRemembered` |
| Presses that wait | 16 | The press is lost | `BookViewer::kMostWaiting` |
| A title above or below a page, and the book's title at the end of a book | 160 bytes | It ends with an ellipsis, as it does if the line is too short | `ScreenText::kMostShortenedBytes` |
| Levels that the contents indent | 5 | A deeper entry is indented as the fifth | `MenuDrawer::kMostIndent` |
| Tabs at the top of a page | 4 | The drawer leaves out the rest | `PartSpots::kMostTabs` |
| Entries searched under a heading that leads nowhere | 16 | Choosing the heading does nothing | `MenuContents::kMostUnderHeading` |
| Chapters that fail to import ahead | 8 | The viewer imports each chapter when the reader reaches it | `ImportAheadChooser::kMostFailed` |

- **The page numbers** reach the end of any chapter that a book of prose is likely to have.
  At the Largest size on an X4, 15,360 pages hold about 4.2 million characters (calculated from the pages of *Pride and Prejudice* in `corpus/`, laid out on the desktop in the default image).
  A long chapter takes time to count, though: at the 15 microseconds a character that laying out text takes on an X4 ([The chapter pager](chapter-pager.md)), a document of 3 million characters takes about 45 seconds (calculated), each time the viewer shows it anew.
  The viewer spreads this work over page turns, pausing after two seconds of counting per displayed page.
  Until it finishes, the footer leaves the number blank.
- **The glyphs** are not a limit for prose: a page of it at the Smallest size has about 840 characters on an X4, and 1,140 on a T5.
  Without PSRAM, [shaped words](fonts.md#memory-for-shaped-words) use part of the list's memory, and the glyphs of ordinary text use 12 KB of the memory for bitmaps.
- **The contents** have no limit of their own: the menu reads only the entries that it shows ([The index of the contents](contents-index.md)).
  Up and Down move one entry for each press, and Right and Left one page, so a long list costs presses.
- **Footnotes** open from the [book menu](book-viewer.md#read-a-footnote).
  The viewer offers up to 32 [note references](chapter-import.md#links) on each page, with up to 32 bytes of each marker.
  You can open up to eight levels of notes.
  The viewer omits links to notes already open and offers no more links at the eighth level.
  It starts at the line with the target and follows the text of the marked note up to the end of its container or the start of another note.
  The viewer skips explicit backlinks and recognizes a repeated marker that opens a note and links back to the source chapter.
  In an unmarked collection, it recognizes common target names such as `endnote_text_5` and `footnote_number_1` when another note target in the chapter confirms the pattern.
  In these unmarked collections, an unrelated anchor at the start of a block can cut the note short.
  Without a clear grouping the viewer shows only the linked paragraph.
  The importer can miss an unmarked reference or mistake another raised link for a note.
  Ordinary links and web addresses remain part of the text.

## Raising a limit

What holds a limit where it is decides what raising it costs.

| What holds it | The limits |
|---|---|
| Memory while the viewer is open | Glyphs, lines, and pictures on a page |
| Memory while an import runs | The package, the parser, the table of rules, nested elements, sheets |
| Memory while a picture is made | A picture's rows |
| The bundle's format | Tables' columns, the length of a block |
| A page of the segment writer's memory | Pictures whose size is kept: 512 entries of 8 bytes fill its 4 KB |
| Flash | The fonts image, hyphenation tables |
| Time | The length of a block, a picture's pixels, pages with numbers |

- **Pages with numbers** share 4 KB of page starts.
  For chapters longer than 1,024 pages the viewer keeps up to 960 evenly spaced starts and uses the rest of the array for nearby pages.
  It reuses the ends of pages filled down from known starts and lays out missing pages after jumps ([The book viewer](book-viewer.md#the-lines-above-and-below-a-page)).
- **The three budgets of an import** cost what they add, and the package reader and the table of rules share one piece, so raising both by the same amount costs that amount once ([Import memory budgets](memory-budgets.md)).
  On an X4, at least 31,824 bytes of the heap stayed free at the importer's peak, beside the panel's memory (measured on the device, [The book viewer](book-viewer.md#its-limits)).
  No piece that the importer allocates is larger than 32 KB, the inflater's window, and the heap must have a free block as large as each piece.
- **The table of rules** holds its places in 16 bits, so it cannot exceed 65,535 bytes.
- **A nested element** costs 78 bytes while a chapter is imported, and the cascade's 2,048 bytes hold 32 elements where a book's selectors test 255 conditions.
- **A picture's rows** are allocated with about 90 KB of other memory while the viewer makes a picture ([Page pictures](page-pictures.md#memory)).
- **The length of a block** also bounds how much text the pager lays out above a page that begins partway down a paragraph, about an eighth of a second on an X4 for 8,192 characters ([Segments](segment.md)).
  `PageCount` stores a place in a block in 14 bits, so a block of more than 16,383 characters needs a change there too.

**A book that is already on the card keeps what it lost.**
The importer applies its limits when it imports a chapter, and the viewer remakes a bundle only where its format is another, it is damaged, or its EPUB has changed ([The book shelf](book-shelf.md)).
So a change that raises an import limit reaches the books already imported only if it also raises `kBundleFormat`.
