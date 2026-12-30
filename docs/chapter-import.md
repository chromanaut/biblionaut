# Importing a chapter

The spine of an EPUB lists the book's documents in reading order.
The importer turns each document into a chapter of the book's [bundle](bundle.md).

`ChapterImporter` (`epub/chapter_import.h`) is the importer.
`epub/import_sources.h` declares what the caller passes to it: the document, and the objects that find the book's chapters and pictures.
The importer writes each chapter as one [segment](segment.md) at the end of the bundle:

```
importer.Begin(document, sheets, parser, file, bundle.DataEnd(), language, &pictures, &sizer, &chapters)
while (importer.Step()) {}
bundle.Commit(chapter, importer.Chapter())
```

## The passes over a document

The importer never holds a whole document in memory, so it reads each document in passes:

1. **The head**: `DocumentSheets` finds the [style sheets](document-sheets.md) that the document requests, and reads them into the table of rules.
2. **The names**, only if the table has no room for all of the book's rules ([More rules than the table has room for](#more-rules-than-the-table-has-room-for)).
3. **The content**: the [cascade](css-cascade.md) computes the style of each element, and [`DocumentBlocks`](document-blocks.md) reports where each block of text begins and ends.
   The importer passes the blocks and their text to a `SegmentWriter`.
4. **The content again**, only if the document has a reversed list without a `start` (`<ol reversed>`).
   The first number of such a list is the count of its items, which `DocumentBlocks` knows only at the list's end.

After the content, the importer reads the size of each picture from its file, and the writer writes the segment's directory.

The parser repairs the mistakes that books commonly make in XHTML ([XML](xml.md#repairs)).
On a device with two cores, the second core can [parse ahead](book-importer.md#parsing-chapter-text-on-the-second-core) during a pass over the content.

## How the importer handles text

- **White space** collapses into one space, as CSS specifies, even across elements.
  The space has the style of the first character that it replaces.
  The importer writes no space at the start of a block, at its end, or beside a line end.
- **Preserved white space** (a `pre`, or `white-space: pre`, `pre-wrap`, or `break-spaces`) does not change, except before a block's first text.
  Of the white space there, the importer keeps only what follows the last line end, at most `kMostHeld` bytes.
  The line end after `<pre>` therefore does not add an empty line, and the first line keeps its indentation.
- **Preserved line ends** (`white-space: pre-line`) become line feeds, except before a block's first text.
- **A `br`** becomes a line feed.
  As in CSS, a line feed at a block's end ends the last line and does not add another, so a `br` alone in a block makes one empty line.
- **A `wbr`** becomes U+200B (zero width space), at which the [paragraph setter](paragraph-setter.md) may end a line.
  The importer drops a `wbr` before a block's first text.
- **Hidden text and hidden pictures**: the importer leaves them out ([Computed element styles](element-styles.md)).
  It keeps the ids of hidden elements, so that a link to hidden text leads to the text after it.
- **A character written as an HTML name** (`&nbsp;`) becomes that character.
  The importer knows the names of HTML 4.01, and `apos` (`epub/html_entities.h`).
  It drops any other name, and counts it.
- **Combining marks** compose with the letter before them, except across a tag ([Composing combining marks](mark-composer.md)).
- **`text-transform`** changes the case of the text ([Casing text](text-caser.md)), except in a `::first-letter` rule.
- **A list item without content** becomes a block of one empty line, so that its marker shows.

The importer changes nothing else: it keeps soft hyphens, and does not treat a no-break space as white space.

## More rules than the table has room for

The style sheets of a book can have more rules than the table holds.
When the table first has no room for a rule, the importer stops reading the sheets, and reads the whole document for its element names, ids, and classes (`DocumentNames`).
It then reads the sheets again, and the table keeps only the rules whose selectors can match those names ([A document's style sheets](document-sheets.md#more-rules-than-the-table-has-room-for)).
For each later chapter of the book, the importer begins with the names.

- **The chapter is the same as with a large enough table**, because the other rules match nothing in the document.
  The one exception is a chapter in which the rules test an element's attributes more than [the cascade](css-cascade.md) allows.
- **If even the rules that the chapter can use do not fit**, the chapter loses the last of them, and the importer counts them (`RulesLeftOut()`).

## Paragraphs longer than a block

A block has at most `kSegmentMostBlockCharacters` characters.
The limit bounds the time for a page, because the [pager](chapter-pager.md) lays out each block from its start.
The importer divides a longer paragraph into several blocks.

**The later blocks** have the paragraph's kind and style, and record that they continue the previous block (`kBreakCarriesOn`).
The end of the previous block records this too.
Later blocks have no indent, space above, page break before, marker, or drop cap.

**The cut** is near the limit, at a place where the reader is unlikely to notice it:

| Characters left before the limit | The importer may cut |
|---|---|
| at most `kCarryNear` | after a line end, or at the end of a sentence |
| at most `kCarrySoon` | at any space |
| at most `kCarryLast` | between any two characters, but not before a combining mark |

- A sentence ends at a full stop, a question mark, an exclamation mark, or an ellipsis, with any closing quotation marks and brackets after it, and then a space.
  After a Chinese or Japanese full stop, question mark, or exclamation mark, no space is necessary.
- The importer drops the space at which it cuts, because the line breaks there anyway.
  It keeps preserved white space, in the block before the cut.
- Inside a link, the importer cuts only if at most `kCarryLate` characters are left, so that most links stay whole.
  It also waits directly after an id, to keep the id with its text.
- If a letter's marks do not fit in the block, the importer cuts between two of them.
- The importer reserves the last character of a full block for a line end, which would add an empty line at the start of the next block.

The importer does not know how much text follows, so it can also divide a paragraph slightly shorter than the limit.

## How text is styled

The importer writes a style item wherever the style of the text changes ([Segments](segment.md)).
Until the first style item, the text of a block is plain, in the book's own language, and at the block's size.

- **Language**: text is in the book's own language if the element's language tag equals the tag that the caller passed for the book, ignoring case.
  The writer numbers the other languages in the order in which the importer first writes text in them.
- **Bold, italic, and the other bits**: for each bit that is set, the style item records whether a style sheet of the book set it.
  It records nothing for a bit that a sheet clears (`font-weight: normal`), because many sheets declare such a value for every paragraph.

**Ornaments at the start of a block have no letter spacing.**
With letter spacing, a row of asterisks between two scenes can be wider than a line.
The importer therefore leaves the spacing out until the block's first character that is neither a blank nor an ornament (`IsOrnament()`).

## Quotation marks

The importer writes the quotation marks that CSS generates for an element, such as a `q` ([Computed element styles](element-styles.md)).
`<q>go</q>` becomes “go” in the chapter's text, and the marks have the element's style.

- **The marks** depend on the language of the element, or on the book's language if no element names one.
  `QuoteMarksOf()` (`epub/quote_marks.h`) returns them from Unicode's Common Locale Data Repository (CLDR), or the marks of English for a language that is not in its table.
- **Nested quotations** use the language's inner marks at any depth below the first.
  As in CSS, the importer counts the depth across the whole document.
  A quote that shows no mark (`no-open-quote`, or `quotes: none`) still counts.

## Pictures

A picture is an `img`, which names its file in `src`, or an SVG `image`, which names it in `href` or `xlink:href`.
The importer ignores `object`, `embed`, and the `source` elements of a `picture`.

An `svg` in a document is a drawing, and the importer writes only the pictures inside it, such as a cover.
It leaves out everything else in the drawing, and counts the drawing if it has text, a line end, or a rule, or has no picture.

For each picture, the importer records:

- **The picture's number in the book.**
  The importer resolves the address to a path in the book, and the caller's `BookPictures` returns the number ([Resolving a path](#resolving-a-path)).
  A picture outside the book, or one that the package does not list, has the number `kSegmentNoPicture`.
- **The declared size**, from the style sheets or the `style` attribute, and otherwise from the `width` and `height` attributes.
- **The size in pixels**, from the picture's file.
  `BookPictures` opens the file, and a `core::PictureSizer` reads the size ([Pictures](pictures.md#a-pictures-size)).
  The importer does this after the end of the document, so that it has only one file of the book open at a time.
- **The alternative text** (`alt`), at most `kSegmentMostName` bytes.
- **The placement**: inline, or alone in a separate block of the picture kind.

### Pictures that stand alone

A picture stands alone if it is all that a paragraph or a heading has, such as a `div` around an `img`.
White space and ids around it make no difference.
If the block has the kind of a list item or a table cell, the picture is inline, because the picture kind would replace that kind.
The picture is also inline if the block has a `::first-letter` rule or begins with floated text, because such a block may begin with a [drop cap](#drop-caps).

A picture also stands alone if it is alone on a line of a paragraph or a heading that is not in a table cell.
An example is `<h2><img/><br/>CHAPTER IV.</h2>`.
The importer writes the text before the picture, the picture, and the text after it as separate blocks of the same element:

- It drops the line end after the picture, but not another `br` after that.
- Only the first block has the element's indent, its space before, and its page break before.
  All of the blocks have its side margins and its alignment.
- If the book does not allow a page break inside the element, the importer keeps each later block with the previous one.

A picture stays inline if it shares its line with text or with another picture.
A picture in a link also stays inline, unless it begins its block.
The [pager](chapter-pager.md) puts a large inline picture on a separate line.

## Ids

The `id` of an element, or the `name` of an `a` without an `id`, becomes an anchor at the place where the element opens.
Between two blocks, the place is the start of the next block.

If the importer reads an id while it [holds back](#deferred-content) the first characters or the first picture of a block, the anchor is at the start of that block.
If a picture is alone on a later line of its block, an id on the picture is at the end of the text before it, because the importer reads the id before it knows that the picture is alone.

## Links

A link is an `a` with an `href` or an `xlink:href` that is not empty.

- **The start and the end.**
  A link begins at the first text or picture in its element, after any white space.
  It ends with its element, or with the paragraph in which it began, so a link around two paragraphs is a link only in the first.
  If the importer [cuts the paragraph](#paragraphs-longer-than-a-block) inside a link, it ends the link there, and begins it again in the next block.
- **The target.**
  The importer resolves the `href` to a path in the book, and the caller's `BookChapters` returns the chapter ([Resolving a path](#resolving-a-path)).
  The fragment after the `#` names the place in the chapter.
  If the fragment is longer than `kSegmentMostName` bytes, the importer counts it as left out, and the link leads to the chapter's start.
  An `href` that names no file (`#n1`) leads to the document itself.
  If the `href` leads to anything that is not a chapter, the link leads out of the book, and the segment does not record the target.
- **Note references and backlinks.**
  A link is a note reference if its `epub:type` contains `noteref` or its `role` contains `doc-noteref`.
  Many books do not declare their note references.
  The importer therefore also infers one if the link's first text is raised, as in a `sup`, or if the spine marks the target chapter as not linear (`linear="no"`).
  A link whose `epub:type` contains `backlink` or whose `role` contains `doc-backlink` is a backlink instead.

The importer also marks each block of a note's text (`kBreakNote`), and the first block of each note (`kBreakNoteStart`) ([Footnotes](footnotes.md)).
The note's text stays where the book puts it.

## Resolving a path

`BookPaths` (`epub/import_sources.h`) finds the chapter or the picture at a path, and returns the same number as the book's [package](package.md).
It reads a table in the [bundle](bundle.md#making-a-bundle-from-a-book), so an import needs neither the package nor its memory.

The table has a 48-bit hash of the path of each chapter, in the order of the spine, and of each picture, in the order of the manifest.
It also marks each chapter that is not linear.
A lookup returns the position of a hash in its list.

A link to a document whose name in the ZIP file begins with `/` leads out of the book, because the importer resolves every reference to a path without that `/`.

## Drop caps

A drop cap is a large first letter that the following lines of text wrap around.
Books mark one in three ways:

- **A `::first-letter` rule.**
  The importer writes the letter, at most two quotation marks before it, and the combining marks after it in the rule's style.
  The letter is a drop cap only if the rule floats it.
- **Floated text at the start of a block** (`<span class="dropcap">`).
  It is a drop cap if it is one letter, with quotation marks and combining marks as above, or one picture whose `alt` has at most `kMostFirst` bytes.
  If the block also has a `::first-letter` rule, the importer ignores the rule.
- **A picture alone in a floated block before the paragraph** (`<div class="figleft"><img alt="A"/></div><p>LICE was beginning...</p>`).
  The picture becomes the first character of the next block if that block is a paragraph that begins with text.
  The `alt` must be one letter, with quotation marks and combining marks as above.
  An illustration has a longer `alt`, and becomes a separate block.

In the third way, the picture stays a separate block if it is in a link, if either block is in a table cell, or if the paragraph is floated, begins with floated text, or has a `::first-letter` rule.

The block records how many of its first characters are the drop cap (`kBreakDropped`), including each mark that did not compose.
If they are more than `kMostDropped`, the block has no drop cap, because the letter without its marks would be a different letter.
A letter here is Latin, Greek, or Cyrillic (`IsLetter()`), or a digit if a `::first-letter` rule applies.

## Deferred content

To decide how to write a block's first characters or a picture, the importer sometimes needs the text that follows.
It holds them until then, and records what it waits for (`Waiting`):

| State | Position | Holds | Waits for |
|---|---|---|---|
| `kLetter` | In a block with a `::first-letter` rule | The quotation marks, the letter, and its combining marks | Any other character, or a tag |
| `kFloated` | In a block that begins with floated text | The characters or the picture of that text | The end of the floated text |
| `kAlone` | In a paragraph or a heading | Nothing, or the picture that begins it | Anything else in the block |
| `kNextBlock` | Between two blocks | The picture that was all of a floated block | The next block |
| `kRestOfLine` | In a paragraph or a heading, on a line after its first | The picture that begins the line | The next content on the line |

## The place of a block

Each block records its place in the document: the offset of the last tag before its first text.
The book viewer uses this offset to find the [saved place](place-file.md) after a change to the importer.

For a block that an `hr`, a `br`, a picture, or a generated quotation mark begins, the place is that element's tag.
For an empty list item, it is the last tag before the item's end tag.

## Blocks in tables

Each block in a table cell records how many blocks back its row and its table begin, so that the [pager](chapter-pager.md) can find them through the chapter's index.
A block after the table's first row also records how many columns that row reaches, counting spans.
The blocks of the first row record 0, because the importer writes them before the row ends.
All of these refer to the outermost table.

## The start of a chapter

An X4 takes several seconds to import a long chapter, and a reader who opens it needs only one page at first.
With `StopAfter()`, the caller requests only a number of characters, from the chapter's beginning or from an id.
The importer then stops at the end of the block that completes that number.

The segment holds the first blocks of the whole chapter, and the record's state is `kStarted`.
The caller imports the whole chapter later, from its beginning.

The importer imports the whole chapter in these cases:

- The document does not have the id, or has too little text after the place.
- Less than `kStartLeavesBytes` of the document is left, or less than the importer has already read.
- A reversed list without a `start` comes before the block at which the importer would stop, so the importer has to read the document twice.
- The importer could not read all of the document's names, so a rule that hides text may be missing.

If the block at which the importer would stop is in a table, the importer stops after the table, because the pager needs the whole table to lay out any of it.

## Failures

- If the importer cannot read or parse the document to its end, it keeps what came before the failure, and the chapter is **cut short** (`kCutShort`).
- If the importer cannot open the document, or the failure comes before the first block, the chapter is **refused** (`kRefused`), and has no segment.
- If a read of the document fails in the pass for the names, the importer refuses the chapter, unless the pass over the content fails at the same place.
  Without all of the names, the table could lack a rule that hides text.

The chapter importer cannot distinguish a damaged file from a failed read of the card.
The [book importer](book-importer.md) therefore imports a chapter once more after a failed read, and commits nothing if a read fails again.

The chapter's record holds the reason (`ImportReason`, `epub/import_reason.h`):

| Reason | Meaning |
|---|---|
| no file | The book has no such file, or the importer could not open it |
| unreadable | The importer could not read the file to its end |
| not XML | The document has a mistake that the parser does not repair, or an unsupported encoding |
| no memory | The parser had too little memory for the document |

The caller does not import a spine item whose file is missing, or that is not a text document: `ChapterWithoutDocument()` fills in its record.

The import itself fails only if storage fails, or if the segment would not fit in a file.
Nothing that the importer writes is part of the bundle until the caller commits the chapter.

**Omitted content.**
The chapter's record has a single count of the content that the importer leaves out: everything that exceeds a [limit](limits.md#a-chapter), unknown character names, and drawings.

### The versions

A bundle's header page records the import rules that built it, as two numbers.
When you change what the importer writes but not the format of the bytes, raise one of them (`epub/chapter_import.h`):

- **`kImportTextRules`**, if the change can move text within a paragraph or change which paragraphs exist.
  A [saved place](place-file.md) records this number too.
  If the place and the bundle have different numbers, the book viewer finds the place by its offset in the document instead of by its block.
- **`kImportVersion`**, for any other improvement to importing.

When the reader next opens a book whose bundle has another value of either number, the book viewer builds the bundle again from the EPUB ([The book shelf](book-shelf.md)).

## Cost

**Memory.**
The caller provides `ChapterImporter::kWorkBytes`, about 26 KB, most of it for the segment writer.
The parser and the table of rules have their own memory ([Import memory budgets](memory-budgets.md)).

**Time.**
An X4 needs 1 to 2 ms for each element, and about 4 ms to parse a piece of the document (`XmlParser::kChunkBytes`), measured on the device.
One piece can start hundreds of elements, so a step ends after `kMostTagsPerStep` tags.
Such a step takes an X4 at most about 35 ms (calculated).

In a book made to be slow, hundreds of rules can each search long attributes of every element.
A step therefore also ends after the tag with which the cascade's work reaches `kCascadeWorkPerStep`.
Such a step can take an X4 about 0.13 seconds (calculated).
The importer writes the same chapter wherever its steps end.

**Reads and writes.**
One `Step()` opens a file, reads at most one piece of the document or of a style sheet, or runs one step of the picture sizer.
It writes at most `kMostPagesPerStep` pages.
The build fails if the segment's records grow past this limit.

## The tool

`bn-bundle import` imports one chapter or all chapters of a book into the bundle that `bn-bundle make` built:

```
./build/host/tools/bundle/bn-bundle make book.epub book.bundle
./build/host/tools/bundle/bn-bundle import book.epub book.bundle all
./build/host/tools/bundle/bn-bundle chapter book.bundle 0
```

`import` prints a line for each chapter, and then a line with the memory that the import had and used:

```
chapter 0 whole reason=none blocks=5 characters=74 bytes=672 left_out=0 dropped=1 entities_left_out=0 held_left_out=0 too_deep=0 cascade_too_deep=0 languages=2 pictures=2 pictures_unknown=0 pictures_alone=1 pictures_sized=2 links=1 links_to_notes=1 links_outside=0 rules_chosen=0 rules_left_out=0 steps=38 path=OEBPS/chapter.xhtml
...
```

- `left_out` is the count in the chapter's record, and `entities_left_out`, `held_left_out`, `too_deep`, `cascade_too_deep`, and `rules_left_out` are parts of it.
- `dropped` is the number of blocks that begin with a drop cap, and `rules_chosen` is 1 if the table held only the rules that the chapter can use.

`--rules BYTES` sets the size of the table of rules.
`chapter` prints the imported chapter ([Segments](segment.md#the-tool)).

## Tests

```
./build/host/tests/epub_tests --gtest_filter='ChapterImport.*:Import*'
ctest --preset host -R 'e2e.(ImportTool|CarryTool)'
```

- The fixture of `tests/unit/epub/chapter_import_test.cpp` checks every step of every import against the limits above.
- `e2e.ImportTool` compares chapters with a second implementation in Python (`tests/e2e/reference/chapter.py`).
- `e2e.CarryTool` checks how the importer divides long paragraphs.
- The [fuzz target](fuzzing.md) `chapter_import` imports any document and any sheets, with failing storage and failing reads, and compares the start of each document with the whole chapter.
