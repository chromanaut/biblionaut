# Importing a chapter

A document of a book is made into a chapter of its bundle once, and read from the bundle ever after ([The file a book is imported into](bundle.md)).
`epub/chapter_import.h` does the making.
A `ChapterImporter` reads the document twice from its start: its head first, for the style sheets it asks for ([What a document asks for](document-sheets.md)); then all of it, with a cascade over those sheets ([A book's rules, and what they come to](css-cascade.md)) and a `DocumentBlocks`, which says where each block of text begins and ends and with what record ([A document's blocks](document-blocks.md)).
What they say goes to a `SegmentWriter` with the text ([A chapter's bytes](segment.md)), and what comes out is the chapter's record, to be committed.

```
importer.Begin(document, sheets, parser, file, bundle.DataEnd(), language, &pictures, &sizer)
while (importer.Step()) {}
bundle.Commit(chapter, importer.Chapter())
```

Blocks, their text, how the text is set, ids, languages, pictures and links are imported: which of the book's pictures each picture is, the size it declares, whether it stands by itself, and how large its file says it is; where each link leads, and whether it is a note's reference; and of a block in a table's cell, where the cell is in its table, as [A document's blocks](document-blocks.md) says.

## What becomes of the text

- **White space** (a space, a tab, a line end, a return) is combined as CSS has it.
  Any run of it in a block is one space, across the elements it is written in, and none is kept at a block's start, at its end, or to either side of a line's end.
  A space is written only when something is written after it in its line, and is set as the first of the white space it stands for was.
- **Where white space is as written** (`pre`) text is kept as it is, but for the white space before a block's first text: of that, only what follows the last line end is kept, 64 bytes of it at the most, and it is set as the text is.
  So the line end after `<pre>` is no empty line, and the first line keeps its indent.
  Everything after the first text stays, white space at the block's end with it.
- **`br`** is a line feed in the text.
  A line feed that ends a block's text ends its last line and adds none, as CSS has it; so a `br` alone in a block is one empty line.
- **A character written by a name** HTML gives it (`&nbsp;`, `&mdash;`) is that character, where the parser reports the name ([XML](xml.md)).
  The 253 names are those of HTML 4.01 and `apos` (`epub/html_entities.h`).
  A name that is none of them is left out, and counted.
- **A letter and the marks written after it** are made the one character they compose to, where Unicode composes them: `e` and a combining acute become `é`, and marks after a letter are put in Unicode's order ([A letter and its marks](mark-composer.md)).
  Nothing is decomposed first, so a character that is one already stays as it is, and nothing is composed across a tag.
- **Nothing else is changed.**
  A soft hyphen stays, and a no-break space is no white space.
- **A rule** (`hr`) has nothing in it: what a document writes inside one is left out.

## A paragraph longer than a block may be

A block has 8,192 characters at the most ([A chapter's bytes](segment.md)), since a page that begins part of the way down a block has the block set from its start, and the block's length is what bounds that work ([A chapter in pages, on a device](chapter-pager.md)).
A longer paragraph is carried on in another block, and that in another, for as long as it goes on.

- **What a block that carries on another is.**
  It says so (`kBreakCarriesOn`, in the low byte of its bits for breaking, so that the index has it), and the end of the block before says that the next carries it on.
  Its record is the paragraph's, but for what only a paragraph's first block has: its indent is nothing, and not the book's; it has no space above it, no page break before it, no marker and no capital dropped.
  It is of the paragraph's kind, a heading's or an item's of a list among them; in a cell of a table, of the same cell, its row and its table beginning as far back as the cell's blocks do; and it begins in the style its text is in.
  It began where the last tag before its first text began, as any block did.
- **Where a paragraph is cut** is as near the most as the text lets a reader see it least: after a line end (a `br`, or a line feed as written), or a sentence's end, once the block is 512 characters short of the most (`kCarryNear`); at any space once it is 256 short (`kCarrySoon`); and in text with no such place, between two characters, never inside one.
  So a paragraph is cut only if it is longer than 7,680 characters, a few sentences short of the most, which leaves whole all but the longest paragraphs: those that are no more than the most may be cut as well, since what comes after a place is not known when the text there is written.
  A sentence's end is a full stop, a question or an exclamation mark or an ellipsis, with the closing quotation marks and brackets after it, and then a space; or the full stop, question or exclamation mark of Chinese and Japanese, with what closes after it, which no space follows.
  At a space the space is left out, the line breaking there in any case; where no space is, nothing is, and the next block goes on with the next character.
  Text as written (`pre`) is cut at a line end or at a space, which it keeps.
- **What it is never cut at**, but where nothing else will do: inside a link, which would end with the block as a link does; and where an id has been put since the last text, which would leave the id at the end of the block before and not before the text it is of.
  A word is never cut in text that has spaces, so a soft hyphen is never at the place a paragraph is cut.
- **A block leaves room for a line end**: text and pictures take a block to one character short of the most, and only a line end takes the last.
  So a line end after the text where a block is cut ends the block's last line, and is never at the start of the next, where it would make a line more.

A step of importing carries a paragraph on once at the most, since the text a step writes is far less than a block has before it is carried on.

## How text is set

A style item is written where the setting of text changes, and none for text set as a block begins: plain, in the book's own language, at the block's size.
A run's size is so much of its block's, in thousandths.
Its language is the book's own where its tag is the one the caller gives as the book's, in letters of either case; any other is one of the chapter's languages, which are numbered in the order text in them is first written.

A style item says of each bit that is set whether a sheet of the book set it, and of a bit that is not set it says nothing.
So what a sheet says text is not (`font-weight: normal`, `font-style: normal`) is not kept.
Where a sheet says that of every paragraph, which changes nothing, each block would otherwise begin with a style item that set its text as it was set already.
What it costs: text that an element made bold and the book made plain, a heading's among it, is plain text in the chapter, and nothing says that it was the book that made it so.

## Pictures

A picture is an `img`, by its `src`, or an `image` of SVG, by its `href` with or without a prefix (`xlink:href`); in letters of either case, and an `image` with any prefix (`svg:image`).
These are all the ways the 548 books looked at show one: an `object`, an `embed` or a `picture` shows none of their pictures.

- **Which of the book's.**
  The address is made a path within the book from the document's folder, as the package's own paths are (`ResolveBookPath()`, [What a book says of itself](package.md)): `..` and `.` followed, `%20` and the like turned back into bytes, what follows a `#` or a `?` dropped.
  The caller's `BookPictures` says which of the book's pictures the file is: `PackagePictures` says it as the package does (`Package::PictureOf()`), the picture's place among the manifest's pictures, which is the number the bundle has for it ([The file a book is imported into](bundle.md)).
  An address to somewhere else (`https:`, `data:`), one that is no file the package lists as a picture, or none at all, is a picture the book does not have (65,535).
  So is every picture where the caller gives no `BookPictures`.
- **Its size, as declared.**
  The width and the height the book's sheets or the element's `style` give it, where they do, as a length of the style stack's kind ([What each element comes to](element-styles.md)); and otherwise as its `width` and `height` say: a number, with a fraction or not, of CSS pixels with `px` after it or not, or of a percentage.
  Anything else says nothing (`auto`, `1e3`).
- **Its size in pixels**, as its file says: once the document is done, each of the book's pictures the chapter shows, as many as the chapter's directory has room for (512), has its file opened by the `BookPictures` and its size read by the `core::PictureSizer` the caller gives (`BundlePictures` opens it where the bundle's table of pictures says, and `draw::PictureSizes` reads it: [Pictures](pictures.md#a-pictures-size)), and the directory says it.
  A picture whose file cannot be opened, whose size cannot be read, or which is wider or taller than 65,535 pixels, has none there.
  It is read for a chapter cut short as for one whole; for every chapter that shows it, since a chapter is imported by itself.
- **The text that stands for it**, its `alt`: 255 bytes at the most, ending where a character does.
- **Standing by itself.**
  A block that is a paragraph and has nothing in it but one picture is a block of the picture kind, and its picture is not in a line: `<div><img/></div>`, a figure's picture above its caption, a picture with white space and ids about it.
  Text, a line end or a second picture in the block make it a paragraph with its pictures in its lines.
  A heading, an item of a list or a cell of a table that holds nothing but a picture stays what it is, since what it is says something a picture's block would lose: its picture is in a line.
  So does a block whose first letter has a style of its own, or that begins with floated text, which a dropped capital may be.

To know a paragraph is nothing but its picture, the importer holds the picture back until what comes after it says so, as it holds a block's first characters for a dropped capital (below).

## Ids

An `id` of any element, and the `name` of an `a` that has no `id`, is an anchor where the element opens: in the block that is open, so many characters into it; between two blocks, at the start of the next; and in what is not shown, the same.
An id stands before white space that has not yet become a space, at the start of a block whose first characters may yet be a capital that is dropped, and at the start of a paragraph whose first picture may yet be all it holds.

## Links

A link is an `a` with an `href`, or with an `href` that has a prefix (`xlink:href`); one whose `href` is nothing, or white space, is none.
Its text is written between the start of a link and its end ([A chapter's bytes](segment.md)).

- **Where it begins and ends.**
  It begins with the first text or picture in its element, so that white space before that, and a line end, are outside it; and it ends with its element, or with the block it began in if that ends first.
  So a link around two paragraphs is a link in the first.
  That way what a link writes is had once from the bytes of the document that say it, and no step writes more for links than those bytes bound.
  A link inside another is none.
  A link whose first text is a capital that is dropped, or whose picture stands by itself, is written about it as about any other.
- **Where it leads.**
  The `href` is made a path within the book as a picture's is, and one that names no file (`#n1`, `?q`) is to the document itself.
  Where the ZIP file names the document as no reference comes to, with a `/` in front, the chapter it is cannot be known, and such a link is out of the book.
  The caller's `BookChapters` says which chapter that file is: `PackageChapters` says it as the package does (`Package::SpineIndexOf()`), the file's first place in the spine, which is the number the bundle has for the chapter.
  The place is what follows the `#`, with `%XX` turned back into the byte it stands for, 255 bytes at the most; a name longer than that is left out and counted, and the link is to the chapter's start.
  A link to somewhere else (`https:`, `mailto:`), to a file that is no chapter of the book, or with no `BookChapters` given, is one out of the book, and nothing is kept of where.
- **A note's reference.**
  A link is one if its `type` with a prefix (`epub:type`) has the word `noteref`, or its `role` the word `doc-noteref`; if the first of its text is raised, as in a `sup` or by a sheet's `vertical-align`; or if the chapter it leads to is one the spine sets aside (`linear="no"`).
  Raised text is there for the many books that mark a reference in no other way than by setting it in a `sup`.

## A capital that is dropped

A book writes one in two ways, and `DocumentBlocks` says which blocks may have one.
The importer looks at the block's first characters, which it holds back until it knows:

- **A first letter with a style of its own** (`p::first-letter`).
  The block's first letter, and the one or two quotation marks before it if they are set as it is, are written as a run in that style.
  If the rule floats the letter, the block says how many characters that is.
- **Floated text at a block's start** (`<span class="dropcap">`).
  The block says so if the floated text is no more than one letter with one or two quotation marks before it, all set alike, or one picture whose `alt` is 64 bytes at the most.
  A block that has both is taken this way, and its letter is set as the floated element is.

The count is two bits of the block's "breaking and the rest" (`kBreakDropped`): none to three characters, which are in the block's text like any others; a picture is one.
A letter is one of the Latin, Greek or Cyrillic alphabets (U+0041 to U+024F, U+0370 to U+052F and U+1E00 to U+1FFF, but for the signs among them), and for a first letter's style a digit as well.
A mark is a quotation mark of either kind, a guillemet, or the mark Spanish opens a question or an exclamation with.

## Where a block began

A block's place in the document is where the last tag before its first text began, an element's opening or its closing: for a block that an `hr`, a `br` or a picture begins, the tag of that element itself.
It is the same whatever pieces the document is read in and whatever it is encoded in.

## What goes wrong

A document that goes wrong part way is a chapter **cut short**: what came before is kept, and the block that was open ends there.
One of which nothing was read is **refused**, and has no segment.
Just how much of the text before the place is kept is the parser's to say, which looks at a document a piece at a time: a few characters more or less with pieces of another size.
A device's are always 1,024 bytes, so a book comes to the same chapter every time.
The chapter's record gives the reason as a number:

| Reason | | |
|---|---|---|
| 1 | no file | The book has no such file, or it could not be opened |
| 2 | unreadable | The file could not be read to its end: it is damaged in the book |
| 3 | not XML | It is not XML, from where the chapter ends |
| 4 | no memory | The parser was given too little memory for it |

A document of the spine that is not imported at all has a record too (`ChapterWithoutDocument()`): one whose file the book does not have is refused, and one that is not a document of text, such as a picture standing in the spine, is said to be no document.

Importing itself ends badly only if storage fails or the segment would not fit in a file.
Nothing written is part of the bundle until the chapter is committed.

**What is left out and counted.**
The chapter's record has one count of what was left out for a limit: what the writer could not keep (an id of more than 255 bytes, an id past the last page of ids), a name that is no character's, white space before a `pre`'s first text that there was no room to hold, and what was too deep or one language too many for the `StyleStack` and the cascade ([What each element comes to](element-styles.md)).

**The versions.**
A bundle's header page says which rules it was made under (`kImportTextRules`, `kImportVersion`): the first is raised by a change that can move text within a paragraph or change which paragraphs there are, the second by one that makes importing better without moving any.
The first is 3 since a letter and the marks after it are composed, and was 2 when a paragraph longer than a block may be was carried on in blocks after it.
The second is 9: it was 2 when pictures were imported with their numbers and their declared sizes, and a paragraph of one picture as the picture standing by itself, 3 when a picture's size was read from its file, 4 when a block in a table's cell said where the cell is in its table, 5 when a rule said whether the book shows it as a line, 6 when a block in a cell said how many blocks back its row and its table begin, 7 when links were written, 8 when a block in a cell said how many columns its table's first row reaches, and is 9 since a table's columns are measured for the pager ([A chapter's bytes](segment.md)).

**Where a cell's row and table begin.**
Each block in a cell says how many blocks back its row of the outermost table begins, and that table, so that the pager can go to them by the chapter's index ([A chapter in pages, on a device](chapter-pager.md)).
A row is the blocks one after another in the cells of one row of the outermost table with a cell open, those in tables inside its cells among them, and a table is its rows one after another; a block in no cell ends both.
Each is counted from 0 and held at 65,535.
A block after its table's first row says as well how far the cells of the outermost table in that row reach, spans counted, held at 255; the first row's blocks say 0, as the row is not over when they are written.

## What it costs

**Memory.**
The importer takes 25,936 bytes from its caller, none of which grows with the chapter or with a paragraph: 20,072 for the segment's writer, 2,048 for the cascade, 2,792 for the blocks (32 open elements), 512 for the document's path and 512 for a picture's.
And 4,336 more, given apart, for the writer to keep the characters the text uses in ([A chapter's bytes](segment.md)): `bn-bundle import` and the [book importer](book-importer.md) give it, and an importer given none writes chapters whose characters were not kept.
Beside it stand what reading any file of a book takes: the parser's memory, the table of the book's rules, the inflater's 32 KB window, a 4 KB buffer for each of the book's two files and for the bundle, the finder of sheets' 6 KB and the bundle's page.
`bn-bundle import` gives the parser and the table 24 KB each, 134,464 bytes in all, or what the budget of the device `BN_DEVICE` names gives them ([What a device gives an import](memory-budgets.md)), and says how much of those two the book used.
It reads the book's package too, for its pictures, as a device would, and reads their sizes with `draw::PictureSizes`.

**Processor time.**
A step's processor time depends mostly on the number of elements the parser reports, and much less on the amount of text.
A least-squares fit over the steps that imported a book of 51 chapters on an X4 gives about 1.1 ms for each element that starts, about 0.7 ms more for each block the importer writes, and about 4 ms to read and parse a piece (measured on the device, one build).
The importer therefore limits each step to 16 tags (`kMostTagsPerStep`), counting each start tag and each end tag, and the parser resumes the rest of the piece at the next step ([XML](xml.md)).
A step reports one tag more than the limit when it pauses at an empty-element tag such as `<br/>`.
With the limit, a step that reads a piece takes at most about 35 ms on an X4: 4 ms for the piece, and 17 elements that each start a block.
Without it, one piece could start 342 elements in a single step, which would take about 0.6 s (both worked out from those rates).
The bound of twelve pages a step, below, is worked out from what a piece can hold, so it still holds with the limit, which only makes each step write less.

**A step.**
One `Step()` opens the document, or has the finder of sheets do a step, or has the parser read one piece of the document, and never two of those: so it reads 1,024 bytes of the book at the most.
Once the document is done, a step opens one picture's file, or has the sizer do one step, which reads what its `MostBytesPerStep()` says at the most: 1,540 bytes for `draw::PictureSizes`.
And a step writes twelve pages of the bundle at the most.
The parser tells a step of its own piece of the document and of the one tag an earlier piece began and it finishes ([XML](xml.md)), and those can begin a block with every three bytes (`<hr/>a` is two blocks): about 170 rules and blocks of one character, about 210 bytes of the segment a pair with the longest records a block may have.
Their records in the index go into the segment a page at a time, when a page has 256, and the step can finish two such pages, of 4 KB; an id in it can finish a page of ids that earlier steps filled, 4 KB more; and a paragraph carried on in another block is an end, a link's end, a head and a style item more.
A table that was open when the step began can end in it, with a page of its columns ([A chapter's bytes](segment.md)), 68 bytes at the most; any other table it ends began in it, and its block and page write less than a rule and a character, from more of the document: its block and the end of its cell are eight bytes at the least, where `<hr/>a` is six.
That is under 48 KB, and a page is written when it is full: with what the step before left of one, twelve pages.
`epub/src/chapter_import.cpp` works the figures out from the sizes of the segment's records, and the build fails if they come to more than twelve pages or to 48 KB.
A chapter of ordinary prose writes a page for about every four pieces it reads.

**In the trace.**
Each step is a span in the trace, named for what it did: `epub/import_sheets` for opening the document for its sheets or a step of finding them, `epub/import_open` for opening it to read it, `epub/import_piece` for a piece of it read, with how many blocks the step wrote, `epub/import_end_blocks` and `epub/import_finish` for the steps of the segment's writer, and `epub/import_sizes` for a picture's file opened or a step of reading its size.
The import of a chapter, from `Begin()` to its last step, is `epub/import_chapter`, with how many blocks the chapter has.
With the card's own spans inside them ([Storage](storage.md)), a trace says what of each step was the card's and what was the processor's.

## The tool

`bn-bundle import` imports the chapters of a book into the bundle `make` made of it, one by its number or all of them, and commits each:

```
./build/host/tools/bundle/bn-bundle make book.epub book.bundle
./build/host/tools/bundle/bn-bundle import book.epub book.bundle all
./build/host/tools/bundle/bn-bundle chapter book.bundle 0
```

For a book whose spine has a chapter, a picture, and a document the book has not got, `import` prints:

```
chapter 0 whole reason=none blocks=5 characters=74 bytes=672 left_out=0 dropped=1 entities_left_out=0 held_left_out=0 too_deep=0 cascade_too_deep=0 languages=2 pictures=2 pictures_unknown=0 pictures_alone=1 pictures_sized=2 links=1 links_to_notes=1 links_outside=0 steps=38 path=OEBPS/chapter.xhtml
chapter 1 no-document reason=none blocks=0 characters=0 bytes=0 left_out=0 dropped=0 entities_left_out=0 held_left_out=0 too_deep=0 cascade_too_deep=0 languages=0 pictures=0 pictures_unknown=0 pictures_alone=0 pictures_sized=0 links=0 links_to_notes=0 links_outside=0 steps=0 path=-
chapter 2 refused reason=no-file blocks=0 characters=0 bytes=0 left_out=0 dropped=0 entities_left_out=0 held_left_out=0 too_deep=0 cascade_too_deep=0 languages=0 pictures=0 pictures_unknown=0 pictures_alone=0 pictures_sized=0 links=0 links_to_notes=0 links_outside=0 steps=0 path=-
memory work=25168 parser=24576 parser_used=11040 rules=24576 rules_used=307 window=32768 buffers=12288 sheets=6144 page=4096 all=129616
```

A line for each chapter: what became of it and why, its blocks and characters, the bytes of its segment, what was left out (in all, and of that the names that are no character's, the white space not held, and the elements too deep for the `StyleStack` and for the cascade), how many blocks begin with a dropped capital, how many languages the document names, its pictures (all of them, those that are none of the book's, those standing by themselves, and those whose size was read), its links (all of them, those that are notes' references, and those out of the book), how many steps it took, and the document's path in the book.
Then the memory importing was given, and how much of the parser's and of the table's was used at the most.

The chapter is this document, with the sheet in [Style sheets](css.md), and the book's manifest lists three pictures: `images/plate.png` (the one in the spine, which is no picture), `images/harbour.png`, a PNG of 1,200 by 800 pixels, and `images/lamp.gif`, a GIF of 32 by 48:

```
<body>
<section epub:type="dedication"><p>For A.</p></section>
<h2 id="one">One</h2>
<p>It   began,
   as these things do, in a <span xml:lang="fr">caf&eacute;</span>.<sup><a href="#one">1</a></sup></p>
<div><img src="images/harbour.png" alt="The harbour" width="600" height="400"/></div>
<p class="first" style="margin-top: 1em">And went <i>on</i> <img src="images/lamp.gif" alt="a lamp"/>,<br/> and on.</p>
</body>
```

and `chapter` prints what was made of it ([A chapter's bytes](segment.md#the-tool) has what each line is):

```
chapter whole 0 747
language fr
size 1 1200 800
size 2 32 48
block paragraph 0 363 align=2* indent=96,0,0* left=0,0,0* right=0,0,0* before=0,0,0*
style 2 2 1* 0 1000
text For A.
end
id one
block heading 2 387 align=2* size=1500 left=0,0,0* right=0,0,0* before=192,0,0* breaking=3
style 1 0 1* 0 1000
text One
end
block paragraph 0 409 indent=0,0,0* left=0,0,0* right=0,0,0* before=96,0,0*
style 0 0 1* 0 1000
text It began, as these things do, in a 
style 0 0 1* 1 1000
text café
style 0 0 1* 0 1000
text .
link note 0 one
style 32 0 1* 0 833
text 1
endlink
end
block picture 0 532 before=0,0,0*
picture 1 0 0 4800 0 0 3200 0 The harbour
end
block paragraph 0 613 indent=0,0,0* left=0,0,0* right=0,0,0* before=64,0,0* breaking=256*
style 0 0 1* 0 3000
text A
style 0 0 1* 0 1000
text nd went 
style 2 0 1* 0 1000
text on
style 0 0 1* 0 1000
text  
picture 2 1 0 0 0 0 0 0 a lamp
text ,\x0Aand on.
end
# 5 blocks, 74 characters, 0 left out, 1 index pages, 1 anchor pages, 1 ids, 0 items of no kind known
# text by class: 0 69 0 0 0 0
# rows of characters: 00
# characters: 25 in 1 row: U+000A U+0020 U+002C U+002E U+0031 U+0041 U+0046 U+0049 U+004F U+0061-U+0069 U+006E-U+006F U+0072-U+0074 U+0077 U+00E9
```

The white space of the third block is one space at each place, and its name a character; the French is the chapter's first language, and the book's own English has no number.
Its last character is a link to the heading's id in the same chapter, 0, and a note's reference since its text is raised (32), as a `sup` sets it, and smaller (833 thousandths); the link begins before the style its text is set in.
The harbour stands by itself in its `div`: a block of the picture kind, its picture 1 (the book's second) not in a line (`0`), 600 by 400 pixels as declared (4,800 and 3,200 eighths of a pixel); its file says 1,200 by 800, which the `size` lines before the blocks give, as they give the lamp's.
The last block's first letter is set three times the size, as its rule says, and the block says that one character is dropped (256 is one, in the two bits above the low byte); the lamp is in its line (`1`), after a space; its `br` is a line feed, with no space after it.
Every run is of a serif face, which the book's sheet named for the whole body.

## Checked

- `tests/unit/epub/chapter_import_test.cpp` imports documents written for each rule above into a bundle on storage the test holds, and reads the chapter back with the segment's reader: white space of every kind, text as written, names, how text is set, languages, ids, pictures (which of the book's by every kind of address, their sizes as declared, and each way a block of a picture stands by itself or does not, and their sizes read once the document is done, from no file, an unreadable one, one too large, in a chapter cut short, and with no sizer), each thing of a block's record, where a block began, and every way a capital is and is not dropped.
  Links: to other chapters, to places in their own document, out of the book and to files that are no chapter, with no chapters given; each way a link is a note's reference and some that are not; white space at a link's edges, a link around blocks, inside another, with nothing shown in it, around a picture standing by itself or in a line, and around or inside a capital that is dropped; and a place's name too long to keep.
  A paragraph longer than a block may be: carried on after a sentence's end, at a space where no sentence ends, after a full stop of Chinese and what closes after it, between two characters where there is no other place, and after a line end, in text that is combined and as written; in the style its text is in; neither inside a link nor after an id, but where nothing else will do; with its record but for what only its first block has, in a list's item; in a cell of a table, in its cell and row; and before a picture, or the second of two line ends, that would take the block past the most.
  And what goes wrong: a document that is not XML from somewhere on, one that cannot be read to its end, one of which nothing is read, a parser with too little memory, storage failing at each of a chapter's first writes.
  The fixture holds every step of every import to the most a step may read and write, and one document is built so that a step writes as much as importing can.
  A document read a byte at a time comes to the chapter it does read whole.
- `e2e.ImportTool` (`tests/e2e/import_tool.py`) works each chapter of a book out a second time in Python, another way round.
  Where the firmware's code goes through a document once, holding back only a space, a few bytes of white space, a block's first characters and a letter with the marks after it, the test keeps the whole document, gathers everything that lies in a block into one list, and answers from the list.
  It composes each run of text between two tags as UAX #15's sample code does, with Python's own Unicode data, and its documents have letters with marks written after them, in and out of Unicode's order and on both sides of a tag.
  `bn-bundle chapter` has to print what that comes to, line for line, and `bn-bundle import` to count what it counts: for a document written to bring up every rule, the one the test of blocks was written for, 60 documents and their sheets made at random, documents cut short part way, and the documents that are refused.
  The book's manifest lists pictures of each kind, some twice, one the book has not got and a file that is no picture, and the test works out each picture's number from the manifest by itself, and each size from the picture's file: a PNG's and a JPEG's by the second readings of [Pictures](pictures.md), a GIF's and a drawing's by hand.
- `e2e.CarryTool` (`tests/e2e/carry_tool.py`) has `bn-bundle` import a chapter of paragraphs past the most a block may have, of every kind the rules speak of (prose with sentences and with none, Chinese with stops and with none, text as written with line ends and without, lines ended by `br`, a link and an id where a paragraph would be cut, a link longer than the room near the most, and a paragraph in a cell), and reads the bundle with the reader of the format in `tests/e2e/segment_tool.py`.
  From the document's own text, and with nothing of the importer's, it holds each paragraph to what the rules promise: no block past the most, nor at it but for a line end; the blocks of a cut paragraph saying they carry it on, their ends saying so, and their text, with the spaces left out put back, the paragraph's; each cut at the first place the rules allow, or between two characters where there is none; an id where its element is and at no block's end; and a link whole in a block, but where nothing but cutting inside it would do.
- The fuzz target `chapter_import` imports whatever document and sheets it is given, with storage and the book failing where the input says, and reads the chapter back ([Fuzzing](fuzzing.md)): a block that carries on another follows one whose end says so, and has none of what only a paragraph's first block has.
- `tools/check-books.py` imports every document of the spine of each real book it is given, and sets how each ended (whole, cut short, refused, no document) beside what Python's reading of the book says it should; and each chapter's pictures, read from its segment a second way, have to be in their order among those Python finds in the document, each with the number the manifest gives the file its address is to, and each the size a second reading of its file gives it ([Real books](real-books.md)).
