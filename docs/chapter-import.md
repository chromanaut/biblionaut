# Importing a chapter

The importer turns each document of a book's spine into a chapter of the book's bundle once, and from then on everything that reads the chapter reads it from the bundle ([The bundle](bundle.md)).
`epub/chapter_import.h` holds the importer.
`epub/import_sources.h` holds what a caller passes the importer for a book: the document to import, which chapter of the book a file is, and which of the book's pictures a file is.
Each is an interface, with what implements it for a book that is a ZIP file with a package and a bundle.
A `ChapterImporter` normally reads the document twice from the start.
The first pass reads only the document's head, to find the style sheets the document references ([A document's style sheets](document-sheets.md)).
The second pass reads the whole document with a cascade over those sheets ([The rules table and the cascade](css-cascade.md)) and a `DocumentBlocks`, which reports where each block of text begins and ends and what record it has ([A document's blocks](document-blocks.md)).
With [read-ahead](book-importer.md#parsing-chapter-text-on-the-second-core) the application receives batches from the worker during this pass.
The importer uses the offset recorded with each event, since the parser can already be working on another batch.
A request to pause or stop applies to delivery on the application task.
The importer passes what they report, together with the text, to a `SegmentWriter` ([Segments](segment.md)).
Each pass has the parser repair the mistakes that books commonly make in XHTML, such as a tag closed out of turn or a `<br>` without its slash, so that a chapter with one reads on where a browser would ([XML](xml.md#repairs)).
A document with a reversed list that has no `start` (`<ol reversed>`) needs another pass over the content, because the list's first number is the count of its items, which `DocumentBlocks` learns only at the list's end.
Once the importer has counted the items, it reads the document again from the start, and the writer overwrites the segment with the numbered items in place.
Writing the segment twice takes about twice the steps and writes of one reading, and `ReadAgain()` reports that the importer did so.
The importer makes at most two passes with `DocumentBlocks`.
No book in `corpus/` has a reversed list.
Where a book has more style rules than the table has room for, the importer also reads the document once for the names that it uses, before its sheets ([below](#more-rules-than-the-table-has-room-for)).
The result is the chapter's record, which the caller commits to the bundle.

```
importer.Begin(document, sheets, parser, file, bundle.DataEnd(), language, &pictures, &sizer)
while (importer.Step()) {}
bundle.Commit(chapter, importer.Chapter())
```

The importer imports blocks, their text, the styles of the text, ids, languages, pictures, and links.
For each picture, it records which of the book's pictures it is, the size it declares, whether it stands alone, and the size its file records.
For each link, it records where the link leads and whether it is a note reference.
For a block in a table cell, it records where the cell is in its table, as [A document's blocks](document-blocks.md) describes.
The importer sets `kBreakNote` on each block of a marked note and `kBreakNoteStart` on its first block.
The viewer can then separate adjacent notes even when they lack IDs and keep paragraphs with their own IDs together.
The pager does not read that bit yet, so a note's text appears on the pages where the book puts it, whether among the chapter's paragraphs or in a chapter of notes.

## How the importer handles text

- **White space** (a space, a tab, a line feed, a carriage return) collapses as CSS specifies.
  Any run of white space in a block becomes one space, even across the elements it is written in.
  The importer keeps none at the start of a block, at its end, or on either side of a line end.
  It writes the space only when something follows it on its line, and assigns the space the style of the first white-space character in the run it stands for.
- **Where white space is preserved** (a `pre`, or `white-space: pre`, `pre-wrap`, or `break-spaces`), the importer keeps the text as it is, except for the white space before a block's first text.
  It keeps only the part of that white space that follows the last line end, at most 64 bytes, and assigns it the style of the text.
  So the line end after `<pre>` does not make an empty line, and the first line keeps its indent.
  The importer keeps everything after the first text, including white space at the end of the block.
- **Where only line ends are preserved** (`white-space: pre-line`), each line feed becomes a line end, as a `br` does, and the rest of the white space collapses as it does elsewhere.
  The importer drops the line ends before a block's first text, as it drops the white space before the first text of a `pre`.
  So an `address` that a book sets to `pre-line` keeps the lines it is written in, and the line feed after `<address>` does not make an empty line.
  Which white space the importer keeps follows the element's computed `white-space` ([Computed element styles](element-styles.md)).
- **The importer leaves out the text and the pictures that the book hides** with `display: none`, `visibility: hidden`, `visibility: collapse`, or `opacity: 0` ([Computed element styles](element-styles.md)).
  It also leaves out text with a font size of zero.
  It keeps the ids of hidden elements, each at its place in the remaining text, so that a link or a table-of-contents entry to hidden text leads to the text after it.
- **`br`** becomes a line feed in the text.
  As in CSS, a line feed that ends a block's text ends the block's last line and does not add another.
  So a `br` alone in a block makes one empty line.
  Where line ends are preserved, a line feed written after a `br` is a second line end, so the two make an empty line, as they do in a browser.
- **`wbr`** becomes a zero width space (U+200B), where the paragraph setter may end a line, and which no line shows ([The paragraph setter](paragraph-setter.md)).
  The importer writes none at a block's start, where no line can end, nor in a rule.
- **An empty item of a list** is a block of one line end, whose record has the item's marker, so that the marker shows ([A document's blocks](document-blocks.md)).
- **A character written as an HTML named reference** (`&nbsp;`, `&mdash;`) becomes that character, where the parser reports the name ([XML](xml.md)).
  The importer knows 253 names: those of HTML 4.01, and `apos` (`epub/html_entities.h`).
  It drops any other name, and counts it.
- **A letter and the combining marks written after it** become the single character they compose to, where Unicode composes them: `e` followed by a combining acute becomes `é`.
  The importer also puts the marks after a letter into canonical order ([Composing combining marks](mark-composer.md)).
  It decomposes nothing first, so a character that is already precomposed stays as it is, and it never composes across a tag.
- **Letters in the case that the book's `text-transform` asks for.**
  The importer writes the text of an element whose `text-transform` is `uppercase`, `lowercase`, or `capitalize` in that case, and composes the text after it cases it ([Casing text](text-caser.md)).
  For `capitalize`, a word goes on across the elements of a block and through the text that is not shown, and ends where a block element begins or ends, and at a line end.
  A quotation mark that the book generates counts as the character it is: `“` ends a word, and `’` between two letters does not.
  A `::first-letter` rule's own `text-transform` changes nothing: the importer cases a first letter as the text of its element.
- **Nothing else changes.**
  A soft hyphen stays, and a no-break space is not white space.
- **A rule** (`hr`) has no content: the importer drops anything a document writes inside one.

## More rules than the table has room for

A book's sheets can have more rules than the table holds.
When the table first leaves out a rule, the importer stops reading the sheets and reads the whole document for the names of its elements, its ids, and its classes (`DocumentNames`).
It then finds the document's sheets again, and the table receives only the rules whose selectors those names can match ([A document's style sheets](document-sheets.md#more-rules-than-the-table-has-room-for)).

- **The chapter is the one that a table with room for every rule gives**, byte for byte, because a rule left out this way matches nothing in the document.
  So the order in which a caller imports the chapters makes no difference either.
  The exception is a chapter with an element that has more tests of its attributes than the cascade makes, because the other rules in the table decide which tests it makes ([The rules table and the cascade](css-cascade.md)).
- **A chapter that can use more rules than fit** loses the last of them, and counts them among what was left out of it (`RulesLeftOut()`).
- **Each later chapter of the book** begins with its names, since the table has no room for the book's rules whichever chapter asks.
- **It takes no more memory.**
  The names occupy 8 KB of the segment writer's memory, which the writer does not use until the sheets are found.
- **It takes more time.**
  The importer normally opens a document twice, once for its head and once for its content.
  It opens the first document that overflows the table four times, for the head, the names, the head again, and the content.
  For each later chapter it opens the document three times, for the names, the head, and the content, and reads the sheets anew.
  A reversed list whose items the importer must count adds one more opening in any of these cases.
  In a made-up book whose one sheet has 2,000 rules in 275 KB, where each chapter uses 5 of them, importing a chapter of 22,000 characters took 15 reads of the card, against 6 where the sheet has 100 rules (counted on the desktop).

## Paragraphs longer than a block

A block holds at most 8,192 characters ([Segments](segment.md)).
The limit exists because the pager lays out a page that begins partway down a block by laying out the block from its start, so the block's length bounds that work ([The chapter pager](chapter-pager.md)).
The importer continues a longer paragraph in another block, and that block in another, for as long as the paragraph lasts.

- **What a block that continues another holds.**
  Its record has the `kBreakCarriesOn` bit set, in both the block and its index record.
  The end of the block before it records that the next block continues it.
  Its record is the paragraph's record, except for what only a paragraph's first block has.
  Its indent is zero, not the book's indent, and it has no space above it, no page break before it, no marker, and no drop cap, and does not record that it is kept with the block before.
  It has the paragraph's kind, including a heading's kind or a list item's kind.
  In a table cell, it belongs to the same cell, and its row and its table begin as far back as those of the cell's other blocks do.
  It begins in the style of the text it holds.
  As for any other block, its place in the document is where the last tag before its first text began.
- **Where the importer cuts a paragraph.**
  It cuts as near the limit as the text allows, at the place where someone reading the book is least likely to notice the cut:
  - after a line end (a `br`, or a line feed in text that keeps its line ends) or the end of a sentence, once the block is within 512 characters of the limit (`kCarryNear`);
  - at any space, once the block is within 256 characters of the limit (`kCarrySoon`);
  - in text with no such place, between two characters, never inside one.

  So the importer cuts only a paragraph longer than 7,680 characters, a few sentences short of the limit, and leaves all but the longest paragraphs whole.
  The importer may also cut a paragraph that does not exceed the limit, because when it writes the text at a possible cut, it does not yet know what comes after.
  A sentence ends at a period, a question mark, an exclamation mark, or an ellipsis, followed by any closing quotation marks and brackets, and then a space.
  A sentence also ends at a Chinese or Japanese full stop, question mark, or exclamation mark, followed by any closing marks; such a stop needs no space after it.
  When the importer cuts at a space, it drops the space, because the line breaks there in any case.
  Where there is no space, it drops nothing, and the next block continues with the next character.
  The importer cuts text whose white space is kept as written at a line end or at a space, and keeps the line end or the space.
  If the importer cuts such text between two spaces, the next block begins with the remaining spaces, and the page shows them as the indentation of the block's first line.
- **Where the importer cuts only when nothing else will do.**
  It avoids cutting inside a link, because the link would end with the block, as every link does.
  It also avoids cutting where an id has been placed since the last text, because the cut would leave the id at the end of the block before, and not before the text it marks.
  The importer never cuts a word in text that has spaces, so a cut never falls at a soft hyphen.
- **A block leaves room for a line end.**
  Text and pictures fill a block to one character short of the limit, and only a line end may be the last character.
  So a line end that follows the text at a cut ends the block's last line, and is never at the start of the next block, where it would add a line.

One step continues a paragraph in a new block at most once, because a step writes far less text than a block holds before the importer cuts it.

## How text is styled

The importer writes a style item wherever the style of the text changes.
It writes none for text that has the style a block starts with: plain, in the book's own language, at the block's size.
A run's size is a fraction of its block's size, in thousandths.
A run's language is the book's own when its tag matches the tag the caller passes for the book, ignoring case.
Any other language is one of the chapter's languages, which the segment writer numbers in the order in which the importer first writes text in each.
A run's letter spacing is an amount of the reader's text size, as the `StyleStack` computes it, and the face setting decides what a page shows of it ([The face setting](face-setting.md#letter-spacing)).

For each bit that is set, a style item records whether one of the book's style sheets set it.
For a bit that is not set, it records nothing.
So when a sheet states what text is not (`font-weight: normal`, `font-style: normal`), the importer does not record it.
Such a statement changes nothing, and if a sheet makes it for every paragraph, keeping it would make each block begin with a style item that leaves the text's style as it already was.
As a result, the chapter holds text that an element made bold and the book made plain, including a heading's text, as plain text, and nothing records that the book made it plain.

**Ornaments have no letter spacing.**
Some books give letter spacing to a row of asterisks between two scenes.
With that spacing, a row that would fit a line can be wider than the line and break into two.
So the importer writes a block's text with no letter spacing until the block's first character that is neither a blank nor an ornament, and from that character on with the spacing that the book declares.

- The ornaments are `*`, `+`, `-`, `=`, `_`, `~`, the middle dot, dashes, daggers, bullets, the ellipsis, asterisms, and the signs from U+2190 to U+2BFF: arrows, operators, shapes, and dingbats.
- A quotation mark, a bracket, a number sign, or a full stop is not an ornament, because titles begin with them (`#1`), and such a title has its spacing from the start.
- An ornament after the first word has the spacing of its text.
  A title with a dash on each side, `— I —`, therefore has slightly less space after the first dash than before the second.
- The rule covers a whole paragraph: where a long one continues in another block, that block has the spacing if a block before it had a word.
- The importer applies the rule, and not the layout, because a style item comes before the text it applies to: the layout reads the spacing of a row before it can tell that the row has no words.

`epub/import_characters.h` defines the ornaments, and the other kinds of character that the importer tells apart: the quotation marks that may stand before a drop cap's letter, the letters, and the stops and closing marks after which it may cut a long paragraph.

## Quotation marks

The importer writes the quotation marks that CSS generates for an element, which the `StyleStack` reports ([Computed element styles](element-styles.md)).
It writes the mark before the element's content as the element's first text, and the mark after it as the element's last, both in the style of the element's text.
So `<q>go</q>` becomes “go” in the chapter's text.

- **Which marks.**
  The marks are those of the element's language, or of the book's language where no element around it names one.
  `epub/quote_marks.h` holds the marks of the 103 languages whose marks in Unicode's Common Locale Data Repository (CLDR 49) differ from English's “ ” and ‘ ’.
  The first subtag of a language's tag selects them, ignoring case, so `de-CH` has German's „ “ and ‚ ‘.
  CLDR gives some scripts and regions marks of their own, and the importer uses four of them.
  Chinese in its traditional script has 「 」 and 『 』, whether the tag names the script (`zh-Hant`) or a region where CLDR's likely script for Chinese is that one (`zh-TW`, `zh-HK`, and 13 more).
  Portuguese in Portugal (`pt-PT`), and in the 11 regions for which CLDR names Portugal's Portuguese as the parent, such as Angola (`pt-AO`), has « » and “ ”.
  French in Canada (`fr-CA`) has ” “ inside « », and French in Switzerland (`fr-CH`) has ‹ › inside « ».
  The others, such as Azerbaijani in Cyrillic, have their language's marks.
  A language that is not among them has English's marks.
- **How deeply quotations are nested** counts across the whole document, as in CSS, and decides between the two pairs.
  An open quote shows the outer pair's mark when no quotation is open, and the inner pair's otherwise, and then adds one to the depth.
  A close quote takes one from the depth, and shows the outer pair's mark when that closes the last open quotation, and the inner pair's otherwise.
  A close quote when no quotation is open does nothing.
  A quote that shows no mark (`no-open-quote`, `no-close-quote`, or any quote where `quotes` is `none`) still counts.
  As in CSS, a quotation nested three deep has the inner pair's marks, like one nested two deep.
- **What generates nothing.**
  A picture and a `br` generate nothing, as in a browser.
- **A mark is text like any other.**
  It counts toward the block's length, and a mark before a block's first letter can be part of the block's drop cap (below).
  The importer never composes a mark with combining marks written after it, because it never composes across a tag.

## Pictures

A picture is an `img`, which names its file in `src`, or an SVG `image`, which names it in `href` with or without a prefix (`xlink:href`).
Element names match in either case, and an `image` may have any prefix (`svg:image`).
The importer reads no other element as a picture, so it shows nothing that an `object`, an `embed`, or a `picture` element's `source` names.

An `svg` written in a document is a drawing, and the importer writes nothing of it but the pictures inside it ([A document's blocks](document-blocks.md)).
A book usually writes one to make a cover fill the screen, as an `svg` around a single `image`, and that picture shows as any other.
The importer leaves out a drawing's shapes, which nothing draws, and with them its text, its line ends, and its rules, which belong to the drawing: a `<text>` label or a `<desc>` never becomes part of a paragraph.
It counts each drawing that had text, a line end, or a rule in it, or no picture, as left out of the chapter (below), so that a book written as drawings, whose chapters come out empty, shows in what importing reports.

- **Which of the book's pictures it is.**
  The importer resolves the address to a path within the book, relative to the document's folder, as the package resolves its own paths (`ResolveBookPath()`, [The package](package.md)).
  It follows `..` and `.`, decodes `%20` and similar escapes back into bytes, and drops whatever follows a `#` or a `?`.
  The caller's `BookPictures` reports which of the book's pictures the file is.
  `BundlePictures` answers with the picture's position among the manifest's pictures, which is the number the bundle uses for it ([The bundle](bundle.md)), from the book's paths ([below](#where-a-path-leads)).
  An address that points outside the book (`https:`, `data:`), an address that names no file the package lists as a picture, and a missing address all stand for a picture the book does not have (65,535).
  When the caller passes no `BookPictures`, every picture is one the book does not have.
- **Its declared size.**
  The importer reads the width and the height from the book's sheets or the element's `style` where they set them, as a length of the kind the style stack uses ([Computed element styles](element-styles.md)).
  Otherwise it reads them from the `width` and `height` attributes: a number, whole or with a fraction, of CSS pixels with or without `px` after it, or a percentage.
  The importer records no size for any other value (`auto`, `1e3`).
- **Its size in pixels**, as its file records it.
  After the importer finishes the document, it reads the size of each of the book's pictures that the chapter shows, up to the 512 that the chapter's directory has room for, and records the size in the directory.
  The caller's `BookPictures` opens each picture's file, and the `core::PictureSizer` that the caller passes reads its size.
  A caller that passes no sizer to `Begin()` can supply one with `UsePictureSizer()` when `NeedsPictureSizer()` first returns true.
  At that point parsing has ended and the next step would skip the sizes without a sizer.
  `BundlePictures` opens the file where the bundle's table of pictures locates it, and `draw::PictureSizes` reads its size ([Pictures](pictures.md#a-pictures-size)).
  A picture whose file cannot be opened, whose size cannot be read, or which is wider or taller than 65,535 pixels, has no size in the directory.
  The importer reads sizes for a chapter that was cut short just as for a whole one.
  It reads a picture's size again for every chapter that shows it, because it imports each chapter on its own.
- **Its alternative text**, from `alt`: at most 255 bytes, ending at a character boundary.
- **Whether it stands alone.**
  A paragraph block that has nothing in it but one picture becomes a block of the picture kind, and its picture is not inline.
  Examples are `<div><img/></div>`, a figure's picture above its caption, and a picture with white space and ids around it.
  A heading that has nothing in it but one picture becomes such a block too: a chapter's ornament, or its number drawn as a picture.
  Text or a second picture in the block makes it a paragraph or a heading with its pictures inline.
  A list item or a table cell that holds nothing but a picture keeps its kind, because its kind carries information that a picture block would lose, and its picture is inline.
  The same holds for a block whose first letter has its own style, or that begins with floated text, because either may be a drop cap.
  A picture that stands alone in a floated block and stands for a letter may be the next paragraph's drop cap instead (Drop caps, below).
- **Whether it is alone on its line.**
  A picture that is alone on a line of a paragraph or a heading stands alone too, in a block of its own, as in `<h2><img/><br/><br/>CHAPTER IV.</h2>`, where a chapter's headpiece is inside its heading.
  It is alone on its line if the block's start or a line end comes before it, and a line end or the block's end after it, with nothing but white space and ids between.
  A line end here is a `br`, or a line end that `white-space: pre-line` keeps, and not a line feed in text whose white space is kept as written.
  The importer writes what comes before the picture as one block, which ends with its line end, then the picture's block, and then what comes after as another block of the element's kind.
  It does not write the line end after the picture, and it writes any line ends after that one, so `<br/><br/>` after a headpiece leaves one empty line above the title.
  Only the first of an element's blocks has the element's space before it, its page break before it, and its indent.
  All of them have its margins at the left and right, its alignment, and its other marks.
  No block records space after it: the element's bottom margin is space before the block after the element ([Document blocks](document-blocks.md)), so no space separates a picture alone on its line from the lines above and below it.
  A headpiece is kept on the page with its heading's text, as that text is kept with the paragraph after it.
  Where the element is kept together, each of its blocks after the first is kept with the block before.
  None of them records that it carries on the block before, as the parts of a long paragraph do: each begins a line of its own.
  The importer does this in no list item and no table cell.
  It leaves a picture that a link holds in its line, unless the picture begins its block.
  It leaves a picture that shares its line with anything in that line: with text, such as a caption, or with another picture.
  The importer does not know a picture's size while it reads the text, so it cannot tell a large picture that shares its line from a small one that belongs there.
  The pager, which reads the size, gives a large one a line of its own as it lays out the block ([The chapter pager](chapter-pager.md)).

To know that a block holds nothing but its picture, or that a picture is alone on its line, the importer holds the picture back until what follows settles the question ([What the importer holds back](#what-the-importer-holds-back)).

## Ids

The `id` of any element, and the `name` of an `a` that has no `id`, becomes an anchor where the element opens.
Inside an open block, the anchor is the number of characters into the block where the element opens.
Between two blocks, it is at the start of the next block.
In content that is not shown, the same rules apply.
The importer places an id before white space that has not yet become a space.
It places an id at the start of a block whose first characters may still turn out to be a drop cap, and at the start of a paragraph whose first picture may still turn out to be all the paragraph holds.
While the importer holds a floated picture that may be the next paragraph's drop cap (Drop caps, below), it has written neither block.
An id in the picture's block, or between the two blocks, is then at the start of the block that the importer writes next: the paragraph that takes the picture, or else the picture's own block.
So the id of a heading that follows such a picture is at the start of the picture's block, one block before the heading.
The id of an element whose first block is a picture alone on its line is at the start of that picture's block, as the element begins there.
An id on a picture that is alone on a line after text, or anywhere else on that line, is at the end of the block of that text, which the importer has not ended when it meets the id.
That includes an id on the picture itself (`<img id="fig"/>`), which the importer meets before it knows that the picture is alone.

## Links

A link is an `a` with an `href`, with or without a prefix (`xlink:href`).
An `a` whose `href` is empty or only white space is not a link.
The importer writes a link's text between a link start and a link end ([Segments](segment.md)).

- **Where it begins and ends.**
  A link begins at the first text or picture in its element, so white space and a line end before that are outside it.
  It ends where its element ends, or where the block it began in ends, if that comes first.
  So a link around two paragraphs is a link in the first paragraph only.
  As a result, the importer writes everything for a link once, from the bytes of the document that define the link, and those bytes bound what any step writes for links.
  A link inside another link is not a link.
  The importer writes a link around a drop cap that is its first text, or around a picture that stands alone, as it does around anything else.
- **Where it leads.**
  The importer resolves the `href` to a path within the book as it does a picture's address.
  An `href` that names no file (`#n1`, `?q`) leads to the document itself.
  If the ZIP file names the document with a leading `/`, which no reference resolves to, the importer cannot know which chapter the document is, and such a link leads out of the book.
  The caller's `BookChapters` reports which chapter the file is.
  `BookPaths` answers with the file's first position in the spine, which is the number the bundle uses for the chapter ([below](#where-a-path-leads)).
  The place in the chapter is what follows the `#`, with each `%XX` decoded into the byte it stands for, at most 255 bytes.
  The importer drops a longer name and counts it, and the link then leads to the start of the chapter.
  A link that points outside the book (`https:`, `mailto:`), a link to a file that is not a chapter of the book, and every link when the caller passes no `BookChapters` lead out of the book, and the importer does not keep their targets.
- **Whether it is a note reference.**
  A link is a note reference if its prefixed `type` (`epub:type`) contains the word `noteref` or its `role` contains the word `doc-noteref`.
  The importer records an explicit backlink (`role="doc-backlink"` or `epub:type="backlink"`) as a return link even if the book also marks it as a reference.
  For other links the importer infers a reference if the first of its text is raised, as in a `sup` or by a sheet's `vertical-align` or `position: relative`, or if the chapter it leads to is one that the spine marks as not linear (`linear="no"`).
  The rule for raised text exists for the many books that mark a note reference only by putting it in a `sup`.

## Where a path leads

A picture's address and a link's `href` each become a path within the book, and the importer asks which of the book's pictures or chapters is the file at that path.
`BookPaths` (`epub/import_sources.h`) answers both, as the book's package would (`Package::PictureOf()`, `Package::SpineIndexOf()`, [The package](package.md)).
It looks paths up in the bundle's table of paths, so an import into a bundle that exists needs no package ([The bundle](bundle.md#making-a-bundle-from-a-book)).

- **The table holds only what the answers need**: the 48-bit hash of the path of each chapter, in the spine's order, and of each picture, in the manifest's order, with a bit for each chapter that is not linear.
  `BookPaths::CopyTable()` writes it from the package, a part at a time, as `BookBundler` makes the bundle.
  The number of a chapter or a picture is the place of its hash, so `BookPaths` stores no number.
  Where the spine lists a file again, the hash of the later chapter is that of the book's first chapter, so a search never ends there.
- **Memory**: the table, 6 bytes for each chapter and each picture, and a bit for each chapter, in memory that the caller provides, at any alignment.
  The package itself needs 24 bytes for a chapter and 16 for a picture.
- **A lookup** walks the chapters, or the pictures, once, from the first.

## Drop caps

A book marks a drop cap in one of three ways.
`DocumentBlocks` reports which blocks may have one in the first two ways.
The importer examines a block's first characters, and holds them back until it knows whether they are one:

- **A first letter that a sheet styles separately** (`p::first-letter`).
  The importer writes the block's first letter as a run in that style, together with the one or two quotation marks before the letter if they have the same style as the letter.
  If the rule floats the letter, the block records how many characters that is.
- **Floated text at the start of a block** (`<span class="dropcap">`).
  The block records it if the floated text is at most one letter with one or two quotation marks before it, all styled alike, or one picture whose `alt` is at most 64 bytes.
  When a block has both a first-letter style and floated text, the importer treats it in this second way, and assigns its letter the style of the floated element.
- **A picture alone in a floated block, before the paragraph** (`<div class="figleft"><img alt="A"/></div><p>LICE was beginning...</p>`), which is how many illustrated books mark a decorated initial.
  The importer holds a picture that stands alone in its block if the block is inside a floated block element, is in no table cell, the picture is in no link, and its `alt` is one letter, with or without one or two quotation marks before it.
  The `alt` tells an initial from an illustration that the book floats beside its text, whose `alt` describes it.
  If text begins the next block, and that block is a paragraph that is not floated, is in no cell, and has no drop cap of its own, the picture becomes the paragraph's first character and its drop cap.
  The paragraph then begins where the picture's block began in the document, and is kept with the block before if the picture's block was.
  It keeps nothing else of that block: the rest of its style record is the paragraph's own.
  Before any other block, and at the document's end, the importer writes the picture as the block it was.

The block records the count in two bits of its "breaking and the rest" field (`kBreakDropped`): zero to three characters, which stay in the block's text like any others.
A picture counts as one.
A letter here is one of the Latin, Greek, or Cyrillic alphabets (U+0041 to U+024F, U+0370 to U+052F, and U+1E00 to U+1FFF, excluding the signs among them), and for a first letter's style, a digit as well.
A quotation mark here is a single or double quotation mark, a guillemet, or the inverted mark that opens a Spanish question or exclamation.

## What the importer holds back

The importer reads the document once, so in some places it cannot tell how to write something until it has read what follows.
There it holds back a block's first characters, or one picture, and records what it waits for (`Waiting`).
It waits for one thing at a time, in one of five states:

| State | Where | What it holds | What it waits for |
|---|---|---|---|
| `kLetter` | In a block whose first letter has its own style | The quotation marks before the letter | The letter |
| `kFloated` | In a block that begins with floated text | The characters, or the picture, of the floated text | The end of the floated text |
| `kAlone` | In a paragraph or a heading | Nothing, and then the picture that begins it | Anything else in the block |
| `kNextBlock` | Between two blocks | The picture that was all of a floated block | The next block |
| `kRestOfLine` | In a paragraph or a heading, at the start of a line after its first | The picture that begins the line | What follows the picture on the line |

In the first three states, the writer has not begun the block, because the block's kind or its drop cap depends on what the importer waits for.
A block begins in one of them, or in none if it is a rule, an ordinary list item or cell, or a paragraph that takes the picture held in `kNextBlock` as its drop cap.
From `kAlone`, the importer passes to `kNextBlock` if the block ends with nothing in it but a picture that may be the next paragraph's drop cap.
After a picture that it wrote as a block because it was alone on its line, it returns to `kAlone` for the rest of the element, since the next line may hold only a picture too.

## Where a block begins

A block's place in the document is where the last tag before its first text began, whether that tag opens or closes an element.
For a block that an `hr`, a `br`, or a picture begins, it is that element's own tag.
For an empty item's block, it is the last tag before the item's end tag: the item's start tag, or the last tag inside the item.
The parser reports the end of an empty-element tag (`<li/>`) where the tag ends, which can be the document's end, so the block of an item written that way begins where its one tag begins.
For a block that a generated quotation mark begins, it is the tag that generated the mark: the element's start tag for the mark before its content, and its end tag for the mark after it.
The place is the same whatever size of pieces the parser reads the document in, and whatever encoding the document uses.

## The start of a chapter

A long chapter takes an X4 several seconds to import, and a reader who opens it needs only its first page.
So the caller can ask for the start of a chapter with `StopAfter()`, after `Begin()` or between two steps of an import.
It states a number of characters, and an id if the page that the reader wants begins at one.
The importer then stops at the end of the first block by which it has written that many characters after the chapter's beginning, or after the id.
The segment holds the first blocks of the chapter, with the same contents and the same places in the document as in the whole chapter, and the ids among them.
The chapter's record has the state `kStarted`.
The caller imports the whole chapter later, from its beginning.

The importer goes on to the end of the document, as if nobody had asked for a start, in these cases:

- The document has too little text after the place, or does not have the id.
- The rest of the document is shorter than 16 KB (`kStartLeavesBytes`), which an X4 imports in about a quarter of a second (calculated), or shorter than what the importer has read, which it would have to read again.
- The document has a reversed list with no `start` before the place to stop: the importer reads such a document twice.
- The importer could not read the whole document for its names ([More rules than the table has room for](#more-rules-than-the-table-has-room-for)).

Where the place to stop is in a table, the importer stops after the table, because the pager needs all of a table to lay out any of it.

Of the 834 documents in `corpus/` that have text, 200 are long enough for a start of 2,000 characters.
The importer takes 181 steps for the median one of these, and 44 for its start (counted on the desktop).

## What goes wrong

If a document fails partway through, the chapter is **cut short**: the importer keeps what came before the failure, and ends the open block there.
If the importer cannot open the document or find its sheets, or the document fails before the importer has written any block, the chapter is **refused**, and has no segment.
If the source fails while the importer reads the document for its names, the importer keeps the readable part only if the same read fails at the same place when it imports the text.
Otherwise it refuses the chapter as unreadable, since a missing name could have made it skip a rule that hides text.
The chapter importer cannot distinguish a damaged file from a read that the card failed, so the [book importer](book-importer.md) watches for failed reads, begins such a chapter again, and commits nothing for a chapter that had a failed read both times.
Exactly how much of the text before the failure the importer keeps depends on the parser, which reads a document a piece at a time: with pieces of another size, it can be a few characters more or fewer.
A device always reads pieces of 1,024 bytes, so a book always produces the same chapter.
The chapter's record holds the reason as a number, an `ImportReason`.
`epub/import_reason.h` declares it apart from the importer, so that code which only reports a record's reason, as the book viewer's notes do, includes nothing else of the importer.
The reasons are:

| Reason | | |
|---|---|---|
| 1 | no file | The book has no such file, or the file could not be opened |
| 2 | unreadable | The file could not be read to its end: it is damaged in the book |
| 3 | not XML | The document has a mistake that the parser does not repair where the chapter ends |
| 4 | no memory | The parser had too little memory for the document |

A document of the spine that the importer does not import at all has a record too (`ChapterWithoutDocument()`).
If the book does not have the document's file, the record marks the chapter refused.
If the spine item is not a text document, such as a picture in the spine, the record marks it as no document.

The import itself fails only if storage fails or the segment would not fit in a file.
Nothing the importer writes is part of the bundle until the caller commits the chapter.

**What the importer drops and counts.**
The chapter's record holds one count, which stops at 65,535, of everything that the importer, the segment writer, the `StyleStack`, and the cascade dropped because of a limit, and of the drawings whose text it left out:
- what the writer could not keep (an id longer than 255 bytes, an id past the last page of ids);
- characters the text uses that the writer had no room to keep, counted once for the chapter ([Segments](segment.md));
- a character name that names no character;
- white space before a `pre`'s first text that there was no room to hold;
- a link's place name that is too long to keep;
- what the `StyleStack` and the cascade dropped for being nested too deeply or for being one language too many ([Computed element styles](element-styles.md));
- an element with more tests of its attributes than the cascade makes ([The rules table and the cascade](css-cascade.md));
- a drawing with text, a line end, or a rule in it, or with no picture ([A document's blocks](document-blocks.md));
- a style rule that the chapter can use and that the table had no room for (above).

**The versions.**
A bundle's header page records which import rules built it (`kImportTextRules`, `kImportVersion`).
A change that can move text within a paragraph, or change which paragraphs there are, raises the first.
A change that improves importing without moving any text raises the second.
`epub/chapter_import.h` lists the change that raised each.
The book viewer rebuilds a bundle that records another value of either, with none of its chapters imported, when the book is next chosen ([The book shelf](book-shelf.md)).
So a change that raises either one has every book on every card imported again, each chapter as the reader reaches it, and the book opens where it was left ([Where a book was left](place-file.md)).

**Where a cell's row and table begin.**
Each block in a cell records how many blocks back its row of the outermost table begins, and how many blocks back that table begins, so that the pager can reach them through the chapter's index ([The chapter pager](chapter-pager.md)).
A row is the consecutive blocks in the cells of one row of the outermost table that has a cell open, including the blocks of tables inside those cells.
A table is its consecutive rows.
A block that is in no cell ends both.
Each count starts at 0 and stops at 65,535.
A block after its table's first row also records how far the cells of the outermost table in that first row reach, counting spans, up to 255.
The first row's own blocks record 0, because the row is not finished when the importer writes them.

## What it costs

**Memory.**
The caller provides the importer with about 26 KB (`ChapterImporter::kWorkBytes`), and none of it grows with the chapter or with a paragraph.
The segment's writer uses about 20 KB of it, and the rest is for the cascade, the blocks (32 open elements), the document's path, and the path that a picture or a link names.
The caller provides a separate 4,336 bytes in which the writer keeps the characters the text uses ([Segments](segment.md)).
`bn-bundle import` and the [book importer](book-importer.md) provide it, and an importer that has none writes chapters whose characters it did not keep.
Besides the importer's memory, reading any file of a book needs the parser's memory, the table of the book's style rules, the inflater's 32 KB window, a 4 KB buffer for each of the book's two open files and for the bundle, the sheet finder's 6 KB, and the bundle's page.
`bn-bundle import` provides 24 KB each for the parser and the table, or what the budget of the device that `BN_DEVICE` names sets for them ([Import memory budgets](memory-budgets.md)), and prints how much of each the book used.
Its `all` figure adds up all of this memory except the 4,336 bytes for the characters.
The parser's batches take no memory of their own: the importer lends the parser the 4 KB in which the sheet finder keeps a document's `<style>` text, which the finder has finished with by then ([A document's style sheets](document-sheets.md)).
It finds the book's pictures through the bundle, as a device does, and reads their sizes with `draw::PictureSizes`.

**Processor time.**
A step's processor time depends mostly on the number of elements the parser reports, and much less on the amount of text.
The importer writes the words of a piece of text together, with the single spaces between them, instead of one at a time, and examines only how that text ends.
It does so for text that leaves the block at least 512 characters (`kCarryNear`) short of the limit.
From there on, it writes each word on its own and examines each character, because any of them may be where it continues the paragraph in another block.
A least-squares fit over the steps that imported a book on an X4 yields about 1.1 ms for each element that starts, about 0.7 ms more for each block the importer writes, and about 4 ms to read and parse a piece (measured on the device, one build).
The importer therefore limits each step to 16 tags (`kMostTagsPerStep`), counting each start tag and each end tag, and the parser resumes the rest of the piece at the next step ([XML](xml.md)).
The parser reports those tags in a batch, after expat has found them all, so that expat's code and the importer's push each other out of the cache once in a step rather than at every tag.
A step reports one tag more than the limit when it pauses at an empty-element tag such as `<br/>`.
With the limit, a step that reads a piece takes at most about 35 ms on an X4: 4 ms for the piece, and 17 elements that each start a block.
Without it, one piece could start 342 elements in a single step, which would take about 0.6 s (both worked out from those rates).
Those rates are for the elements of an ordinary book.
In a book made to be slow, hundreds of rules can each search long attributes, and the document type can declare those attributes for every element at once, so that each tag of three bytes costs the cascade up to a million units of work.
So a step also ends after the tag with which the cascade's work in the step reaches 100,000 units (`kCascadeWorkPerStep`).
The next step begins with the rest of the batch, or, where there is none, the parser resumes the rest of the piece.
The cascade's work in one step is therefore less than that budget and the most that one element can cost, which the cascade limits too ([The rules table and the cascade](css-cascade.md)).
With the memory that an X4 gives an import, the costliest step that we could construct does 1.12 million units of work (counted on the desktop), which take 0.13 seconds at one instruction a cycle (calculated).
No step of a book in `corpus/` does more than 2,500 units of work, so the budget ends none of their steps.
The importer writes the same chapter wherever its steps end.
The bound on the pages that a step writes (below) follows from what a piece can hold, so it still holds with these limits, which only make each step write less.

**A step.**
One `Step()` does no more than one of these things: it opens the document, runs one step of the sheet finder, or has the parser read one piece of the document.
So it reads at most 1,024 bytes of the book.
After the document is finished, a step either opens one picture's file or runs one step of the sizer, which reads at most what its `MostBytesPerStep()` returns: 1,540 bytes for `draw::PictureSizes`.
A step writes at most `ChapterImporter::kMostPagesPerStep` pages of the bundle.

That bound follows from the most that one step can add to the segment.
In one step, the parser reports the step's own piece of the document, and the one tag that an earlier piece began and this piece finishes ([XML](xml.md)).
That text can begin a block every three bytes (`<hr/>a` is two blocks), which makes about 170 pairs of a rule and a one-character block.
With the longest records the two blocks may have without the markers of outer items (a rule's record has no marker at all), each pair occupies about 210 bytes of the segment.
The quotation marks that the piece's tags generate, at most one for every two bytes, add fewer bytes of the segment for each byte of the document than those pairs do: an empty quotation (`<q/>`) adds two marks and a style item for four bytes of the document.
The writer writes the blocks' records in the index into the segment a page at a time, when a page holds 256 of them, and the step can complete two such pages, of 4 KB each.
An id in the step can complete a page of ids that earlier steps filled, another 4 KB.
A style sheet can make any element a list item, so an empty item adds a block of one line end for as few as four bytes of the document (`<b/>`), and an item that opens in the step adds at most one outer item's marker, 11 bytes, for as few as three (`<b>`): both add fewer bytes of the segment for each byte of the document than the pairs do.
The items that were open before the step give their markers only to the step's first block, at most three of them.
A paragraph continued in another block adds a block end, a link end, a block head, and a style item.
An ornament before the first word of a block with letter spacing adds a style item and a text item for at least one byte of the document, which is fewer bytes of the segment for each byte of the document than those pairs.
A picture alone on its line writes at most two blocks, its own with its picture item and the one after it that the element goes on in, for at least seven bytes of the document (`<img/>` and a line end that `pre-line` keeps), which is fewer bytes of the segment for each byte of the document than those pairs.
A table that was open when the step began can end in the step, and its end writes a page of its columns ([Segments](segment.md)) of at most 68 bytes.
Any other table that the step ends also began in the step.
The block and the page of such a table occupy fewer bytes of the segment than a rule and a one-character block do, and more of the document: its block and the end of its cell occupy at least eight bytes, where `<hr/>a` occupies six.
The segment writer writes a page when the page is full, so the first page that a step writes can also hold bytes that earlier steps added.
`epub/src/chapter_import.cpp` computes the sum from the sizes of the segment's records.
The build fails if the sum is more than `kMostPagesPerStep` pages, or if one of the other cases above adds more bytes for each byte of the document than a rule and a one-character block do.
For a chapter of ordinary prose, the importer writes about one page for every four pieces it reads.

**In the trace.**
Each step is a span in the trace, named for what the step did:

- `epub/import_sheets`: opening the document to find its sheets, or a step of finding them;
- `epub/import_names`: opening the document for its names, or reading a piece of it for them;
- `epub/import_open`: opening the document to read it;
- `epub/import_piece`: reading a piece of the document, with the number of blocks the step wrote;
- `epub/import_end_blocks` and `epub/import_finish`: the steps of the segment's writer;
- `epub/import_sizes`: opening a picture's file, or a step of reading its size.

The span `epub/import_chapter` covers the import of a chapter from `Begin()` to its last step, and carries the number of blocks the chapter has.
Because the card's own spans nest inside these ([Storage](storage.md)), a trace shows how much of each step was the card's time and how much was the processor's.

## The tool

`bn-bundle import` imports the chapters of a book into the bundle that `bn-bundle make` built from the book, either one chapter by its number or all of them, and commits each one:

```
./build/host/tools/bundle/bn-bundle make book.epub book.bundle
./build/host/tools/bundle/bn-bundle import book.epub book.bundle all
./build/host/tools/bundle/bn-bundle chapter book.bundle 0
```

For a book whose spine lists a chapter, a picture, and a document that the book does not have, `import` prints:

```
chapter 0 whole reason=none blocks=5 characters=74 bytes=672 left_out=0 dropped=1 entities_left_out=0 held_left_out=0 too_deep=0 cascade_too_deep=0 languages=2 pictures=2 pictures_unknown=0 pictures_alone=1 pictures_sized=2 links=1 links_to_notes=1 links_outside=0 rules_chosen=0 rules_left_out=0 steps=38 path=OEBPS/chapter.xhtml
chapter 1 no-document reason=none blocks=0 characters=0 bytes=0 left_out=0 dropped=0 entities_left_out=0 held_left_out=0 too_deep=0 cascade_too_deep=0 languages=0 pictures=0 pictures_unknown=0 pictures_alone=0 pictures_sized=0 links=0 links_to_notes=0 links_outside=0 rules_chosen=0 rules_left_out=0 steps=0 path=-
chapter 2 refused reason=no-file blocks=0 characters=0 bytes=0 left_out=0 dropped=0 entities_left_out=0 held_left_out=0 too_deep=0 cascade_too_deep=0 languages=0 pictures=0 pictures_unknown=0 pictures_alone=0 pictures_sized=0 links=0 links_to_notes=0 links_outside=0 rules_chosen=0 rules_left_out=0 steps=0 path=-
memory work=25168 parser=24576 parser_used=11040 rules=24576 rules_used=307 window=32768 buffers=12288 sheets=6144 page=4096 all=129616
```

Each chapter's line reports:
- how the chapter's import ended, and why;
- its blocks and characters, and the bytes of its segment;
- what was left out, in total, drawings included, and, of that, the character names that name no character, the white space that was not held, and the elements nested too deeply for the `StyleStack` and for the cascade;
- how many blocks begin with a drop cap, and how many languages the document names;
- its pictures: all of them, those that are not the book's, those that stand alone, and those whose size the importer read;
- its links: all of them, those that are note references, and those that lead out of the book;
- whether the table held only the rules that the chapter can use (`rules_chosen`), and how many of those had no room;
- how many steps the import took, and the document's path in the book.

The last line reports the memory that `bn-bundle` provided for the import, and the most it used of the parser's memory and of the table's.
`--rules BYTES` after the chapter's number sets the size of the table in place of the device's, to see what a book's chapters do with less.

The chapter is the following document, with the sheet in [Style sheets](css.md).
The book's manifest lists three pictures: `images/plate.png` (the one in the spine, which is not a picture), `images/harbour.png`, a PNG of 1,200 by 800 pixels, and `images/lamp.gif`, a GIF of 32 by 48:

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

`chapter` prints the chapter the importer made of it ([Segments](segment.md#the-tool) explains each line):

```
chapter whole 0 747
language fr
size 1 1200 800
size 2 32 48
block paragraph 0 363 align=2* indent=96,0,0* left=0,0,0* right=0,0,0* before=0,0,0*
style 2 2 1* 0 1000 0
text For A.
end
id one
block heading 2 387 align=2* size=1500 left=0,0,0* right=0,0,0* before=192,0,0* breaking=3
style 1 0 1* 0 1000 0
text One
end
block paragraph 0 409 indent=0,0,0* left=0,0,0* right=0,0,0* before=96,0,0*
style 0 0 1* 0 1000 0
text It began, as these things do, in a 
style 0 0 1* 1 1000 0
text café
style 0 0 1* 0 1000 0
text .
link note 0 one
style 32 0 1* 0 833 0
text 1
endlink
end
block picture 0 532 before=0,0,0*
picture 1 0 0 4800 0 0 3200 0 The harbour
end
block paragraph 0 613 indent=0,0,0* left=0,0,0* right=0,0,0* before=64,0,0* breaking=256*
style 0 0 1* 0 3000 0
text A
style 0 0 1* 0 1000 0
text nd went 
style 2 0 1* 0 1000 0
text on
style 0 0 1* 0 1000 0
text  
picture 2 1 0 0 0 0 0 0 a lamp
text ,\x0Aand on.
end
# 5 blocks, 74 characters, 0 left out, 1 index pages, 1 anchor pages, 1 ids, 0 items of an unknown kind
# text by class: 0 69 0 0 0 0
# rows of characters: 00
# characters: 25 in 1 row: U+000A U+0020 U+002C U+002E U+0031 U+0041 U+0046 U+0049 U+004F U+0061-U+0069 U+006E-U+006F U+0072-U+0074 U+0077 U+00E9
```

In the third block, each run of white space is one space, and the named character `&eacute;` has become its character.
The French is the chapter's first language, and the book's own English has no number.
The block's last character is a link to the heading's id in the same chapter, 0.
The link is a note reference because its text is raised (32), as a `sup` styles it; the text is also smaller (833 thousandths).
The link starts before the style item of its text.
`images/harbour.png` stands alone in its `div`: it is a block of the picture kind, with picture 1 (the book's second) not inline (`0`), declared as 600 by 400 pixels (4,800 and 3,200 eighths of a pixel).
Its file records 1,200 by 800, which the `size` lines before the blocks show, as they show the lamp's size.
The last block's first letter is three times the size of the text, as its rule specifies, and the block records a drop cap of one character (256 is one, in the two bits above the low byte).
The lamp is inline (`1`), after a space.
The block's `br` is a line feed, with no space after it.
Every run uses a serif face, which the book's sheet names for the whole body.

## Tests

- `tests/unit/epub/chapter_import_test.cpp` imports documents written for each rule above into a bundle on storage the test owns, and reads each chapter back with `SegmentReader`.
  It covers white space of every kind, `pre` text, text that `white-space` keeps as written or whose line ends it keeps, character names, text styles, letter spacing, and the ornaments that have none, text in each case that `text-transform` asks for, languages, ids, pictures, each field of a block's record, where a block began, and every way a block does or does not begin with a drop cap.
  For pictures, it covers which of the book's pictures each one is, for every kind of address, their declared sizes, and each way a picture block stands alone or does not.
  For a picture alone on its line, it covers each place such a line can be in its block, the blocks before and after it and their styles, each thing that can share the line, and the ids and links around the picture.
  For a floated picture that stands for a letter, it covers the paragraph that takes it, each block that does not, each picture that the importer does not hold, and where the ids around it are.
  It also covers the sizes that the importer reads after it finishes the document, with no file, an unreadable file, a picture too large, a chapter cut short, and no sizer.
  For links, it covers links to other chapters, to places in their own document, out of the book, and to files that are not chapters, and links when the caller passes no `BookChapters`.
  It covers each way a link is a note reference, some links that are not note references, white space at a link's edges, and a place name too long to keep.
  It also covers a link around blocks, inside another link, right after another that the importer still holds, with nothing shown in it, around a picture that stands alone or is inline, and around or inside a drop cap.
  For paragraphs longer than a block, it covers cuts after a sentence end, at a space where no sentence ends, after a Chinese full stop and what closes after it, between two characters where there is no other place, and after a line end, in both collapsed and `pre` text.
  It covers each way that text can end where the importer first may cut a paragraph, such as with a stop, with closing marks after a stop or a word, and with a closing mark in another element.
  It also checks that a new block begins in the style of its text, and that a cut falls neither inside a link nor after an id, except where nothing else will do.
  It checks that a continuing block in a list item has the paragraph's record, except for what only the paragraph's first block has, and that a continuing block in a table cell stays in its cell and row.
  It checks that a cut comes before a picture, or before the second of two line ends, that would take the block past the limit.
  For failures, it covers a document with a mistake from some point on that the parser does not repair, and one with the mistakes that it repairs, which imports whole, one that cannot be read to its end, one that fails before the importer writes any block, a parser with too little memory, and storage failing at each of a chapter's first writes.
  The fixture holds every step of every import to the most a step may read and write, and to the budget of the cascade's work, and the tests build one document so that a step writes as much as importing can.
  A document that the parser reads a byte at a time produces the same chapter as when the parser reads it whole.
  The tests check this for long paragraphs generated from a seed too, because the importer writes no two words together when the parser reports them a byte at a time.
  For the start of a chapter, it covers a stop at each number of characters in turn, whose blocks, ids, and languages must be the first of the whole chapter's, a stop after an id, a request made during an import, and each case in which the importer goes on to the end.
- `tests/unit/epub/import_characters_test.cpp` checks each kind of character in `epub/import_characters.h` against characters of that kind and characters just outside it, and checks that bytes that are no character read as the replacement character.
- `tests/unit/epub/import_reason_test.cpp` checks each reason's name.
- `tests/unit/epub/package_test.cpp` checks that `BookPaths` returns the numbers that the package returns, from a table written in parts of any size, and `tests/unit/reader/import_check_test.cpp` checks that `BundlePictures` opens each picture by the number that the bundle records.
- `e2e.ImportTool` (`tests/e2e/import_tool.py`) compares each chapter of a book with a second working-out of it in Python, by a different method (`tests/e2e/reference/chapter.py`).
  The firmware's code reads a document once, and holds back only a space, a few bytes of white space, a block's first characters, one picture, and a letter with the marks after it.
  The second working-out instead keeps the whole document, gathers everything in a block into one list, and derives its answers from the list.
  It composes each run of text between two tags as the sample code of UAX #15 does, with Python's own Unicode data.
  It cases text as `text-transform` asks, with Python's own case mapping of each character, and tells the words for `capitalize` by Unicode's categories of characters.
  The test's documents have letters with marks written after them, in and out of canonical order, and on both sides of a tag.
  `bn-bundle chapter` must print the same result, line for line, and `bn-bundle import` must report the same counts.
  The test does this for a document written to bring up every rule, the document the blocks test was written for, 60 randomly generated documents and their sheets, documents cut short partway, and documents whose chapters the importer refuses.
  The book's manifest lists pictures of each kind, some of them twice, one that the book does not have, and a file that is not a picture.
  The test works out each picture's number from the manifest on its own, and each size from the picture's file: a PNG's and a JPEG's with the second readings in [Pictures](pictures.md), and a GIF's and a drawing's by parsing the file itself.
- `e2e.CarryTool` (`tests/e2e/carry_tool.py`) has `bn-bundle` import a chapter of paragraphs longer than a block may be, of every kind the rules cover, and reads the bundle with the format reader in `tests/e2e/reference/segment.py`.
  The paragraphs are prose with and without sentence ends, Chinese with and without full stops, `pre` text with and without line ends, lines ended by `br`, lines ended by line feeds that `white-space: pre-line` keeps, a link and an id where a paragraph would be cut, a link longer than the room near the limit, and a paragraph in a cell.
  Working from the document's own text, and using none of the importer's code, the test checks each paragraph against what the rules promise:
  - no block exceeds the limit, and no block reaches it except with a line end;
  - each block of a cut paragraph after the first records that it continues the paragraph, and the end of each block but the last records that the next block continues it;
  - the blocks' text, with the dropped spaces put back, is the paragraph's text;
  - each cut is at the first place the rules allow, or between two characters where there is none;
  - an id is where its element is, and at no block's end;
  - a link is whole in one block, except where nothing but cutting inside it would do.
- The fuzz target `chapter_import` imports whatever document and sheets it is given, with storage and the book failing where the input specifies, and reads the chapter back ([Fuzzing](fuzzing.md)).
  It checks that a block that continues another follows a block whose end records that the next block continues it, and has none of what only a paragraph's first block has.
  It has the importer read the sizes of made-up pictures, and imports some documents a second time after another chapter, which must change nothing.
  It also imports the start of each document, up to a place that the document decides, and compares it with the whole chapter.
- `tools/check-books.py` imports every document of the spine of each real book it is given, and compares how each import ended (whole, cut short, refused, no document) with what Python's reading of the book predicts ([Real books](real-books.md)).
  It also reads each chapter's pictures from its segment a second way.
  The pictures must appear in order among the pictures that Python finds in the document.
  Each must have the number that the manifest assigns to the file its address points to, and the size that a second reading of its file finds.
