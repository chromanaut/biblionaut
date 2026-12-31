# Fuzzing

Every reader of a book's own files, from the inflater to the table of contents, has a fuzz target in `tests/fuzz`.
So do these other pieces:

- the heap that the XML parser allocates its memory from;
- the hyphenator, the paragraph setter, and the code that measures text in a fonts image's faces, which all receive a book's words;
- the pager, which receives a chapter's bytes from the card;
- `epub::PlaceFile`, which reads the file that stores a book's place, since the card can hold anything in that file;
- `reader::SettingsFile`, which reads the file that keeps the reader's settings, for the same reason;
- each reader of a drawing, and the drawing maker, which combines them with the drawing spool and the ditherer;
- the readers of PNG and JPEG pictures, the scaler, and the picture maker, which combines them with the ditherer;
- `draw::FacePlan`, which reads the character map and ligatures of a built-in face;
- `draw::KerningTable`, which reads a built-in face's kerning index from a span of bytes;
- `draw::FontImage`, which reads the fonts image, since the partition can hold anything in its place.

A fuzz target is one function that receives some bytes, passes them to the code under test, and ends the program if that code does anything it should not.
The sanitizers catch any access outside that code's memory and any undefined behavior.
[The standard library's checks](checks.md#the-standard-librarys-checks) catch an index past the end of an array or a span that stays inside an object, and a read of an empty optional.
The target checks everything else itself: what the code's header promises, and that no single call does more work than the header allows a call to do.

For each target, the list below names the code that reads its input, and then what the target checks, beyond that code staying inside its memory:

- `inflate` feeds its input to `core::Inflater` twice, with the stream and the output split into pieces in two different ways.

  No call reads more from its source than `MostInputFor()` allows.
  Both passes produce the same bytes.
  Those bytes are the bytes that zlib produces from the same stream, and the inflater reports a stream complete if and only if zlib does.
  The exception is a stream with more than `kMaxEmptyBlocksInARow` blocks in a row that produce nothing, which the target counts with zlib: the inflater rejects it as bad data.

- `zip` feeds its input to `epub::ZipArchive`, `ZipEntryReader`, and `ZipBookFiles`.
  It walks the directory from end to end, looks up and reads the first few entries, and then opens those entries the way the code opens a book's files: by their places and by their names.

  Each call reads no more from storage than it is allowed: 20 reads to open a file, 2 for an entry of the directory, and, for a call on an entry, the inflater's bound converted to blocks.
  An entry read again from where its record begins is the entry that the walk read there.
  A search in steps ends as a whole search does, in no more steps than the directory has entries, plus one; a step of it makes at most 3 reads, and a step of opening a book's file by its name at most 5.
  A search finds only an entry that the directory gives the name searched for, in some case of its ASCII letters, and a name that the directory has, with the case of each ASCII letter swapped, is never "not found".
  An entry that `ZipEntryReader` reports as sound produced as many bytes as the directory records for it, with the directory's checksum.
  A file that the target opens by its place has the path that its own header records, truncated to the room available, and it opens if and only if that path was read in full and the entry can be opened.
  A deflated entry of a few kilobytes can produce megabytes, so the target stops after 512 KB of one file's entries, and makes no more than 4,096 calls that ask for as few bytes as the input chooses.

- `xml` feeds its input to `epub::XmlParser`, with more or less memory, and with a handler that may stop the parser or try to call it from inside a callback.
  It parses each input whole, with a limit on the tags in a step, and in batches with a handler that asks for pauses.
  The handler must receive the same calls each time.
  It also compares repaired XHTML parsed directly and captured in batches for later delivery.
  Capture must never call the handler and must preserve the same events up to any request for replay.
  It also gives the input to the limiter that the parser shortens long tokens with (`epub::XmlTokenLimiter`), with each of four limits from 64 to 928 bytes, so that a short input reaches every cut.
  The limiter must keep the same bytes however the input is divided into pieces, and must leave an input unchanged if it shortens no token of it.
  Where the input is well-formed, what the limiter keeps must be well-formed too, with the same tags and text, and with the start of each attribute's value.

  Each step reads from its source once, requesting 1 KB.
  A step begins no more elements than that kilobyte and the one item it finishes can hold, which is 342.
  So the parser keeps nothing it read at an earlier step to report at a later one.
  The parser's heap is consistent after every step.
  Text arrives in whole characters, and is never more than twice the bytes read, which is the most that a change of encoding can produce from them.
  After a handler stops the parser, the parser reports nothing more to it.
  Afterward, the parser reads a well-formed document correctly.

- `xml_repair` gives its input to the repairer of a chapter's XHTML (`epub::XmlRepairer`), in pieces of one of eight sizes, and has it write into one of eight sizes of room ([XML](xml.md#repairs)).
  The repairer must write the same bytes and count the same repairs however the input is divided and however much room it writes into, and must make no call that does nothing.
  What it writes is never longer than `MostWrittenFor()` says.
  Where the parser reads the input to its end without repairs, the repairer writes the input byte for byte and counts no repair; the target leaves out an input with an element that HTML defines as empty written with an end tag (`<br></br>`), whose content the repairer moves.

- `package` feeds its input to `epub::Package` one step at a time, three times.

  No step reads more than five blocks from storage, or makes more comparisons than `Package::kComparesPerStep`.
  The package reports nothing about the book until the reading has finished.
  A book that was read has documents, and each document can be found again by its entry's name, and by that name with the case of each ASCII letter swapped.
  The package finds every document whose path is the name of an entry of the ZIP file, and the cover, each as the first entry of that name.
  Where the target builds the ZIP file, the package finds the same documents, cover, and tables of contents with the file's entries in the reverse order.
  `BookPaths`, over a table of exactly the size that `BundlePathsBytes()` states, gives the name of each entry of the ZIP file the chapter and the picture that the package gave it, once the package has forgotten the book's files and the target has overwritten its memory.
  The package then answers for no path, and keeps the title and the cover.
  The second reading, in as much memory divided into two blocks, reports what the first reported, uses as much memory, and gives each path the same chapter and picture.
  The third reads the title, the author, and the cover alone, in no memory for the book's files.
  Where the first read the whole package file, the third succeeds, and each name that it gives is the first's.
  A cover that it finds is the first's too: the same entry of the ZIP file, with the same type and the same number among as many pictures.
  If the target built the ZIP file and the first reading found a cover, the third reading finds a cover too, except in two kinds of package file.
  A `meta` after the first `item` can name the cover after the third reading has passed its picture, and the target cannot search a file in UTF-16 for such a `meta`.

- `toc` feeds its input to `epub::TocReader` one step at a time, twice, with a handler that may request no more entries.

  No step reads more than five blocks.
  In some inputs the book's package lists a thousand files more than the ZIP file holds, and no step then looks up more links than `Package::kComparesPerStep` comparisons with the manifest allow.
  Every label consists of whole characters, has its white space collapsed, and is within its length limit.
  Every entry points at a document of the book or at none.
  A reading that the handler stopped reports that it was stopped.

- `css` feeds its input to `epub::CssReader` twice, with the sheet split into pieces in two different ways, and then reads the same bytes as a `style` attribute.

  Each step reads from its source once, requesting 1 KB.
  `CssReader` reports each rule whole and in order.
  A selector has no more parts or classes than there is room for, and no more attribute conditions, and its specificity is what its parts account for.
  A number is within its bounds, and is not negative where the property cannot be.
  A list item's marker type is one of the keywords for marker types, and those keywords mean nothing else.
  The same holds for a border's line style, and a border's width is a length that is not a percentage.
  `content` is a quote, `none`, or `normal`, the words for quotes mean nothing else, and `quotes` is `none` or `auto`.
  `white-space` is one of its keywords, and those keywords, apart from `normal`, mean nothing else.
  `text-transform` is `none` or one of its keywords, and those keywords mean nothing else.
  `letter-spacing` is `normal` or a length that is not a percentage.
  `visibility` is one of its keywords, and those keywords mean nothing else, except that `hidden` is also a border's line style.
  `CssReader` reports an `opacity` as 0 or 1.
  No declaration sets a property that only a cascade sets.
  A list of font families receives the family class of the first name in it that has one; the target finds that name by classifying each name separately.
  `CssReader`'s counts match what it reported.
  Both readings report the same things.

- `css_rules` feeds its input to `epub::CssRules`, `epub::CssCascade`, `epub::StyleStack`, and `epub::DocumentBlocks`.
  It reads up to four sheets into a rule table of one of four sizes, and walks a document with a cascade that has one of four amounts of memory.
  It then rolls the table back to its state before the last sheet, and walks the document again.

  The table stays inside its memory.
  If the table left no rule out, the cascade assigns every element, with what its `::before` and `::after` generate, and every first letter, exactly what a simple reference computation of the same rules assigns it (`tests/support/css_reference.h`).
  The reference makes every test of an element's attributes, so from the first element for which the cascade does not (`TooManyTests()`), the target no longer compares the two.
  No element needs more work than `MostWorkFor()` allows, and that work includes the bytes that the tests of its attributes read and compare.
  `TooManyTests()` counts an element at most once, and only if its tests did `kMostTestWork`.
  A rolled-back table has the size it had before, and produces for the document the same result as a table that never read the last sheet.
  Reading the last sheet into it again brings it to the same result as the first time.

  A style stack (`epub::StyleStack`) runs beside the cascade and keeps one of four numbers of open elements.
  The target checks that the stack:

  - counts the open elements, and the elements nested too deep to keep;
  - keeps no more languages than it has room for;
  - does no more work for an element than `MostWorkFor()` allows;
  - reports only kinds and bits that exist;
  - reports display `none` for every element inside an element whose display is `none`;
  - never marks a block's own text as raised or lowered;
  - assigns a line height an amount of its own kind (a multiple or a length) and none of the other kind;
  - reports a first letter exactly where a rule sets something for one;
  - reports no quote for an element that is not shown or that it does not keep;
  - hides an element with `visibility` or `opacity` exactly where the target's own computation does;
  - reports no quotation mark for an element whose text is hidden, and no border line for an element whose pictures are hidden;
  - reports that an open element passes on to the elements inside it the same style that the stack reported for the element when it opened, and generates after its content the quote that the stack reported then;
  - reports the same for the document on the second walk.

  `epub::DocumentBlocks` finds the document's blocks, and also receives the document's text and pictures.
  The target checks that it:

  - reports for each element what the style stack reports;
  - ends a block only where one is open and an element opens or closes, and begins one only where none is open;
  - begins no block for white space;
  - puts all other text and every picture in a block, except what is hidden, which it leaves out;
  - begins no block at a hidden `br`, but ends the line there if a block is open;
  - assigns each block a record of a kind that exists, assigns every heading a level from 1 to 6 and no other block a level, and assigns no marker or first letter to a horizontal rule;
  - assigns outer items' markers only to a block with a marker of its own, at most three of them, and none that is none;
  - begins and ends an empty item's block as the item closes, where no block is open, as a list item's or a heading's block with a marker that is not none;
  - ends floated text only in a block that began with it;
  - assigns a block in a table cell spans of 1 to 255 and a table depth of 1 to 4, and assigns a block outside any cell no cell information;
  - shows no text inside a drawing (an `svg`), and lets no line end or rule inside one begin a block or end a line, while it shows a picture there as anywhere else;
  - counts as left out exactly the drawings that contain text, a line end, or a rule, or that contain no picture (the target ignores white space and everything that the book hides, and recognizes an `svg` by its name, not with `IsDrawing()`);
  - marks a block as a note's text exactly where it begins inside a kept element that the target itself finds marked as a note;
  - does no more work in a call than `MostWorkFor()` allows.

  Where a reversed list needs a second walk through the document (`NeedsAgain()`), the target walks it again from `BeginAgain()`, with the same checks.
  No call of that second walk needs a third walk.
  The second walk begins and ends blocks, lines, and floated text where the first did, and leaves out the same lists.

- `document_sheets` feeds its input to `epub::DocumentSheets`.
  The input is a book of up to eight files held in memory.
  The target provides one of four amounts of memory each to the sheets' names, to a document's `<style>` text, and to the rule table, and reads files in pieces of one of four sizes.
  One file may fail part way through.
  Of the files whose paths differ only in the case of ASCII letters, the book has the first.
  The target finds the sheets of each document, and hands every other document over already open.
  It may abandon the first document part way through and start it again, and at the end it finds the first document's sheets again.
  The book takes from one to four steps to open a file, as the input chooses.

  Every document ends with a list of sheets, in a number of steps that the length of the book's files and `kMostMoves` bound.
  A step does at most one step of opening a file or reads at most `kMostBytesPerStep` bytes of the book, and never does both.
  A list has no sheet twice.
  Every sheet in a list is in the table, and every sheet except the document's own is a file of the book.
  The table holds the sheets that were read and no others.
  What `DocumentSheets` reports as left out matches its counts.
  Until something is left out for lack of room, the list and the counts match a simple reference computation (`tests/support/sheets_reference.h`).
  The reference goes along every chain of imports, and gives up on a book whose sheets import one another so often that there are thousands of chains; the target then compares neither the lists nor the counts for the rest of that book.
  Until something is left out for lack of room, and where the table kept every rule it was given, the document's own rules are as many as its `<style>` texts contain, each read to its own end.
  Where nothing was left out for lack of room, a document found a second time has the same list, and `DocumentSheets` opens nothing for it except the document itself.
  No file except a document is opened twice for the book, in whatever case the book names it, apart from the sheet that was being read when a document was abandoned.
  The digest of what the documents received (`epub/sheets_digest.h`) counts what was found; unless something was left out for lack of room, or the first document was abandoned part way, it also equals the checksum of the lines that the reference computation produces.

- `chapter_import` feeds its input to `epub::ChapterImporter`.
  The input is a book of up to four files held in memory: a document and its sheets, and in some inputs a second document.
  The target reads them in pieces of one of four sizes, provides one of four amounts of memory to the parser and to the rule table, and picks one of four languages as the book's own.
  The document may fail part way through, and storage may fail at one of its writes.
  The target imports the document into a bundle, commits it, and reads it back.

  The import ends.
  A step does at most one step of opening a file or reads at most `kMostBytesPerStep` bytes of the book, never both, and writes at most `kMostPagesPerStep` pages.
  The cascade's work in a step is less than `kCascadeWorkPerStep` and the work of the costliest element.
  Once the import has ended, a step does nothing.
  Unless storage failed, the import ends successfully, with a chapter that is whole, cut short, or refused, or started where the target asked for the chapter's start.
  A chapter is whole only if the importer read the document to its end.
  A refused chapter has no segment, and a chapter that is cut short or refused has a valid reason.

  An imported chapter reads back with every checksum valid, and with the blocks and characters that its record counts.
  Each block is of a kind that the importer writes, every heading has a level from 1 to 6 and no other block has one, and a horizontal rule has no content.
  Text consists of whole characters and contains none of the bytes that never occur in text.
  A style item is followed by text, and changes something from the style item before it.
  The blanks and ornaments before a paragraph's first other character have no letter spacing.
  A picture's number is either the number for a picture that the book does not have, or a number that `BookPictures` returned when the importer passed it a path.
  A picture has no more alternative text than the importer keeps.
  The importer opens each picture that the chapter shows once, and no other, up to the number of pictures that a chapter's directory holds.
  A step that opens a picture or runs the picture sizer does that once, and neither opens nor reads any other file.
  The directory records the size of each picture that opens and whose sides are from 1 to 65,535 pixels, and records every other picture as one without a size.
  A picture lies in a line, except in a block that holds a picture by itself, which holds that one picture and nothing else.
  A block whose record assigns its drop cap a number of characters has at least that many characters, and begins with text or a picture.
  Each id is in a block that exists, or just after the last block, no further into its block than the block's length, and the ids follow the document's order.
  Each block's position in the source is within the document as the parser repaired it, and not before the previous block's position.

  Where the importer kept only the rules that the document can use, the target compares the chapter with one imported using the largest table.
  It compares them only if the larger table held every rule, the smaller one held every rule the chapter could use, neither cascade ran out of room for open elements, and both made every test of every element's attributes.
  Even the largest table can run out of nodes for selectors.

  A link starts inside no other link, has text, a style item, or a picture after its start, and ends before its block does.
  A link out of the book records no destination.
  Any other link leads to a chapter number that `BookChapters` returned when the importer passed it a path, and names its place with a name no longer than the importer keeps.

  A block that continues another block follows a block whose end marks that the next block continues it, and only such a block does.
  A continuing block has none of the properties that only a paragraph's first block has.
  The block that it continues falls short of the limit on a block's characters by no more than the margin within which the importer splits a paragraph.

  Where the parser has enough memory both times, a document that is well-formed XML to its end is well-formed whatever size of pieces the target reads it in, and produces the same chapter.
  Where storage does not fail and the chapter has text, the target also imports the start of the chapter: so many characters from its beginning or from one of its ids, both decided by the document's bytes.
  It states that the document is far longer than it is, so that the importer may stop at the end of any block.
  The start's languages, blocks, and ids are the first of the whole chapter's, and it has at least the characters requested after the place; or the importer went on to the end, and the chapter is the whole one.

  Where the input has a second document, the target also imports the first one after it, with the same importer, sheets, and parser, and the first produces the same chapter as by itself.
  It compares the two only if storage does not fail, the parser has the most memory it can have, and neither the rule table nor the cascade ran out of room.

- `mark_composer` feeds its input to `epub::MarkComposer`.
  The target passes it text in pieces of one of sixteen sizes, cut anywhere or only at the end of a character, and flushes the composer after every few pieces or only at the end.

  The composer's output is the text as the sample code of UAX #15 composes it over the whole text at once, under these rules:

  - each piece is decoded as UTF-8 on its own;
  - bytes that are not valid UTF-8, and each flush, end the current composition;
  - a run of more than `kMostMarks` marks is cut as if by a character that composes with nothing;
  - each run of marks is put in canonical order first.

  Nothing comes out longer than it went in.
  The composer finishes each piece in no more calls than the piece's byte count plus two, and after a flush it holds nothing.

- `text_caser` feeds its input to `epub::TextCaser`.
  The input chooses the transform, how much room each call has to write in, and how much of the text the caser passes before it cases the rest.

  Each call reads at least one character, writes no more than its room, and writes at most three times the bytes it reads.
  The text cased a few bytes at a time comes out as the text cased in one call.
  With no transform, the text comes out as it went in.
  In uppercase and lowercase, each character comes out as `unicode::MapCase()` maps it, and each byte that is not UTF-8 comes out as it is.
  With `capitalize`, each character comes out as itself or, if it changes in uppercase, as its titlecase mapping.
  A caser that passes text follows its words as one that copies the same text does, so the two make the same of the text after it.

- `bundle` feeds its input to `epub::Bundle`.
  The target opens a file one step at a time, reads its records and the book's strings, checks its tables, commits two chapters to it, and opens the file again.
  The input specifies the file's length and the pieces of the file that are not zero, because a bundle is mostly empty pages.
  The input also chooses whether the target repairs the checksums of the header page and the slots or leaves them as they are.

  A step makes at most one read from storage, of at most a page, and opening writes nothing.
  A file that does not begin as a bundle is not a bundle, and a file that does not open leaves nothing to query.
  In a bundle that opens, the tables follow one another before the slots, and the segments end on a sector boundary within the file.
  Every chapter's record has its segment among the segments, and its directory inside that segment.
  The slot in force is the one that passes its checksum, holds valid values, and has the higher sequence number, or the first slot where the two have the same number.
  The bundle reports that slot's sequence number, end of the segments and records, and the totals of those records, as the target reads and adds them up itself.
  Each of the book's strings matches what the string table holds, truncated to the room available, or the bundle reports it damaged where a length before it runs past the table's end.
  Reading a string takes at most ten reads from storage.
  Each table checks as whole or as damaged, according to its actual state.
  The index of the contents (`epub::ContentsIndex`) has the entries that the contents table holds whole, up to the first that does not fit in the table, and each entry, its label and its id match a plain reading of the table (`tests/fuzz/contents_check.h`).
  The index takes exactly as many steps as that many entries need, at `kEntriesPerStep` entries a step.
  The target leaves out contents tables longer than 32 KB, to stay quick.
  The committed chapters are found again when the file is opened afresh, with the sequence number two past the one before, and with every other record unchanged.
  Each commit writes one page of a slot per step, to one slot only, and writes nothing over the header page or the tables.
  Once the target corrupts the slot that a commit wrote, the file opens as the bundle it was before that commit.
  The first commit writes every page of its slot.
  The second commit is of the chapter 46 records further on, counting round from the first chapter, which in a small book can be the same chapter.
  It writes the other slot, and only the pages in which the two slots differ, each once and in any order: at most six.
  The slot it writes passes its checksum, which the target computes itself.
  A file that opens has a header page and a slot that pass their checksums, which the target computes itself.

- `book_bundle` feeds its input to `epub::BookBundler`, which reads a book's package and builds its bundle one step at a time, twice.
  The book is either a valid ZIP file that the target builds around the package, the NCX, and the nav that the input provides, with a few documents and pictures for them to name, or the input itself.

  The bundler writes nothing for a book whose package it could not read.
  A step reads at most five blocks of the book and writes at most two whole pages of the bundle.
  A bundle that was built opens, and records what the book contains:

  - the book's strings;
  - a record for each document, which records the location of its file as the package states it;
  - a record for each picture, of the first file that the ZIP directory has for it, and no such record for a picture that has no file;
  - for the name of each entry of the ZIP file, the document and the picture that the package gives it;
  - the contents that a reading of the table of contents produces, also as the index of the contents reads them, and whether those contents are complete.

  Every table passes its checksum, the directory's checksum matches the one computed from the file's bytes, and the second build is identical to the first, byte for byte.

- `place_file` feeds its input to `epub::PlaceFile`.
  The target reads the file that stores a book's place, saves a place over it, and reads it again.
  It then fits the place it read to a chapter with the number of blocks that the input specifies, in two ways: by the place's own rules, and by looking up the place's source position, where the input decides what the lookup finds.
  The input also chooses whether the target repairs or leaves each slot's magic, version, and checksum.

  Reading writes nothing, reads each slot that the file is long enough to hold, with one read per slot, and leaves no file open.
  Reading returns a place if and only if a slot is whole.
  The place then comes from the whole slot with the later sequence number, where the numbers wrap around past the last one.
  The target works this out itself, with zlib's CRC-32.
  Saving writes one whole slot at the location the format specifies, syncs once, and leaves the other slot unchanged.
  Reading again returns the saved place, and with the slot that saving wrote corrupted, reading returns what it returned before.
  The place fitted to a chapter is inside the chapter or at its end.
  By its own rules, it is in its block or in the chapter's last block, at the place's offset into that block.
  By its source position, it is in the block that the lookup found, at the place's offset, where that block began at that position; otherwise it is at the start of a block.

- `page_index` feeds a file to `reader::PageIndex`, optionally repairing the sector checksums.

  A step makes at most one read, one write, or one sync, of at most two sectors.
  Loading writes nothing, and finds a count if and only if a plain reading of the file by its format finds one.
  The count then has the same pages and the same starts.
  A summary of the same file writes nothing, and succeeds exactly where loading does.
  It has the count's pages and how many of them begin before a place that the input chooses, or the bounds on that number where the file does not keep the starts around the place.
  A second summary, from the file that the first left open, is the same and does not read the directory again.
  Saving a count just loaded writes nothing.
  A fresh count survives a power cycle even when the old file was damaged.

- `library_index` feeds a file to `reader::LibraryIndex`, optionally repairing each record's magic, version, and checksum.
  The target reads the rows of a page, with or without an open book, sometimes after a few steps for another page.
  The listing that it gives the index can have another EPUB in the place of either of two books, of another time or of another size, and the open book's bundle can record another EPUB too.
  It then saves the open book's record and adds the record of each book whose title the index asks for, in either order, and reads the rows again with the same index and with a new one.
  Each step makes at most one read, of at most eight records, and reading writes nothing and leaves no file open.
  A row is known if and only if its book is the open one or a whole record names it, and then it shows what the first such record holds, which the target works out itself, with zlib's CRC-32.
  Where the listing's EPUB has another size, the row shows nothing of the record.
  The index requests the title of a book, other than the open one, if and only if the book has no record, its record is from another EPUB, or its record has no cover and names another version of the cover rules (`epub::kCoverRules`).
  That holds from the moment that the index reports the rows as known.
  When the target adds the title, the index replaces the old record.
  A row has a cover if and only if a record written from the same EPUB names a file that a row can show, and reading where it is costs one read and gives what the record holds.
  Each write changes one record or adds one, and afterward nothing is left to save.
  The new index also tells an order when each book was read, in one pass of eight records to a step, and each listed book has the latest number of the records with its name and its size.

- `settings_file` feeds its input to `reader::SettingsFile`.
  The target reads the file that keeps the reader's settings, saves other settings over it, and reads them again.
  It checks the settings it read against the format, read at its offsets, including how a slot that names an unknown typeface, an invalid family name, alignment, sleep screen, or vibration, too long a path, or a light, warmth, or margin above its limit, reads.
  The input chooses whether the target repairs or leaves each slot's magic, version, and checksum.

  Reading writes nothing, reads each slot that the file is long enough to hold, with one read per slot, and leaves no file open.
  Reading returns settings if and only if a slot is whole, and they come from the whole slot with the later sequence number, which the target works out itself, with zlib's CRC-32.
  Saving writes one whole slot at the location the format specifies, syncs once, and leaves the other slot unchanged.
  Reading again returns the saved settings, and with the slot that saving wrote corrupted, reading returns what it returned before.

- `segment` feeds its input to `epub::SegmentWriter` and `epub::SegmentReader`.
  Either the target writes a chapter's segment from what the input describes (blocks, text, styles, links, pictures, ids, tables, and runs of small blocks and of ids) and reads it back, or it reads the input's own bytes as a segment.
  For the input's own bytes, the input chooses whether the target repairs the checksums that the chapter's record and the directory carry.

  For a segment that the target wrote:

  - every call of the writer writes at most two whole pages, in order;
  - the chapter's record matches what the target passed, and counts as left out each id past the last that the directory has room for, and each table past the last that may have a columns page;
  - every block reads back as the target passed it, including whether its end marks that the next block continues it;
  - no text item is longer than a kilobyte or cut part way through a character;
  - each block, character count, source position, and id is found where it is;
  - each table that has a columns page has the columns that the target measures in the blocks that it passed, and no other block has any;
  - with one byte changed, every query either ends in a status other than `kOk` or returns what the chapter held;
  - the segment's page of characters holds the characters of the given text, or, where it reports that some had no room, as many rows of them as it may have;
  - where the input leaves the writer no memory to keep the characters in, the segment has no page of characters and reports that they were not kept.

  For any bytes:

  - opening and every query end in a status, in no more steps than the format allows, and no call requests more than a page of data from the file;
  - walking from block to block ends;
  - looking for a block's end before each item agrees with the item that follows, and leaves the text before it unchanged;
  - no item, name, or language exceeds its limit, and no block that is read to its end has more characters than a block may have;
  - a place that is found belongs to a block before the directory;
  - a page of characters that is read has as many rows as the directory records, in order of their numbers, each a valid row with a character in it.

- `region_heap` feeds `core::RegionHeap` a sequence of requests and invalid calls that the target generates from its input.
  Some inputs also overwrite a size in the record in front of a piece in use, with one that no piece can have.

  Allocations lie inside the block and share no byte.
  Each allocation keeps what the target wrote into it.
  The heap writes nothing outside the block.
  Every invalid call is counted and changes nothing.
  The heap's records are consistent after every request, until one is overwritten.
  From then until everything is freed at once, the heap may reject valid calls, and it reports that its records are not consistent, but the rest of this list still holds.

- `hyphenator` feeds its input to `layout::Hyphenator`: either a language's table as the input holds it, or a table that the target builds from patterns that the input writes out, and then words.

  The hyphenator either opens a table or rejects it.
  A table that opens consists of a header, its language tag, and its three pieces, and nothing more, and the hyphenator reports the tag from where it lies in the table.
  A table that begins as a table of another version is reported as such, and a rejected table has no language.
  No word needs more work than `MostWorkFor()` allows for a word of that many characters.
  A word's hyphenation points are in order, each at the start of a character, with enough letters directly on each side of it by the target's own reading of the word.
  A word too long to examine has no hyphenation points.
  With room for fewer points, the hyphenator returns the first ones.
  The same table at another address in memory, in a hyphenator that had another table open before, produces the same answers.
  With a table, the points are the ones that the target finds by reading the table one edge at a time.
  With patterns, the points are the ones that the target finds by laying every pattern over every position in the word.
  The target queries at most 16 words, and none after the words before have cost 200,000 units of the hyphenator's work, because a table can make one word cost a million.

- `paragraph` feeds its input to `layout::ParagraphSetter`: a paragraph's text in runs of up to eight styles, with line ends requested in it, on lines from 1 to 30,000 wide, measured in four ways.
  The input can also have three of the styles stand for inline pictures, whose text is then the byte that the pager passes for a picture (`ChapterPager::kPictureByte`), and can have a hyphen, and the end of a line inside a word, add more width the further into a piece of text they come.

  A line that is said to cut a word shows no hyphen, has more of the word after it, and comes only from a paragraph in which the setter ended a line as a last resort.
  The setter finishes a paragraph in a number of calls that depends only on the paragraph's length.
  No call does more than `MostWorkFor()` allows, passes the line breaker more than one item, passes the hyphenator more than one word, or passes the measure more than a word's worth of bytes.
  The lines hold all the text, once and in order.
  Each line is as wide as its text adds up to, and has the number of word spaces it reports.
  The width includes what the measure adds at the very place where the line ends.
  In a word of 64 bytes or more, or a word that the setter does not take whole, the target only bounds what the measure adds there.
  A line is too wide only when it holds a single character that is itself too wide, or when its text fits and what ending the line with nothing shown adds does not.
  The measure never receives a soft hyphen.
  Where the text between the line ends that the input requests is whole characters, the measure never receives a piece that begins inside a character, however many styles a character's bytes are split across.
  A character takes the style of its first byte.

  The next three checks apply only where the setter takes every word whole and ends no line at a place where nothing allows a break.
  No line ends after a hyphen or dash that is followed by a word joiner, U+FEFF, or punctuation that no line may begin with, unless the text requests a line end there or an address allows a break before that punctuation.
  A line ends inside an address only where the Chicago Manual of Style allows an address to break (`tests/support/address_reading.h`), after a dash that is not a hyphen-minus, or at a soft hyphen or a zero width space.
  The Chicago rule breaks after a colon or a double slash, before a single slash, a dot, or another of the marks that `layout/paragraph_setter.h` lists when more of the address follows, and before or after an equals sign or an ampersand.
  A line that ends inside a word that is not an address ends with a hyphen shown, at a soft hyphen or a zero width space, or after a hyphen or a dash.
  The target recognizes addresses with a reading that shares no code with the setter (`tests/support/address_reading.h`).

  The checks from here on apply to every input.
  No line that ends inside an address shows a hyphen, except at a soft hyphen.
  The lines are the same when the target offers the text all at once.
  The target then lays out the paragraph again with `ParagraphSettings::keepsIndent` set.
  It repeats all of these checks except two: that a line cuts a word only as a last resort, and that the lines are the same when the target offers the text all at once.
  An indentation is never wider than the spaces that the text has there, or than half the narrowest line.
  It is exactly as wide as the smaller of the two if the line's first word fits after it.

- `face_measure` feeds its input to `layout::FaceMeasure` and `layout::GlyphRun`, in faces built for the target that kern and form ligatures.
  The input is a stretch of text in one of four styles, and the target cuts it into pieces at each zero byte in the input.
  The style is in small capitals or not, has old-style figures or not, and has no letter spacing or one of seven amounts, and the faces include the fallback face or not.

  Walking the text one glyph at a time produces the glyphs of a simple second layout of the text, which the target computes from its own description of the faces.
  Each glyph stands for the same bytes, and every byte is covered once.
  No ligature spans something that is not drawn, or two faces, and text with letter spacing has none.
  A character that is never drawn has no glyph, even if a face has one for it.
  In small capitals, a lowercase letter is the small capital from the style's own face where that face has one, kerned as that face kerns it.
  Where that face has none of that letter, the letter stays as it is written, even if the fallback face has a small capital for it.
  Where that face has no small capitals at all, the letter is its capital, from that face or else the fallback, and otherwise stays as it is written.
  With old-style figures, a figure is the face's old-style figure in the same way.
  Each piece's width, the width of each piece's hyphen, and what ending a line after each piece with nothing shown adds, match that layout, which the target computes in four ways:

  - the text from a cut onward, laid out by itself;
  - the text up to a cut, followed by a hyphen;
  - the text up to a cut, followed by nothing;
  - after a cut inside a ligature, the glyphs followed for as many glyphs as the header specifies and no further.

  The layout adds the letter spacing after each glyph and after the hyphen, except before a mark and between two blank glyphs, and never moves the pen back.
  Every width is a whole number of pixels, and nothing is written past the pieces that were requested.
  A caller that requests no line ends receives the same widths and hyphens, and the last piece's line end is 0.
  The widths of a stretch's pieces add up to the whole when the stretch is cut only between its glyphs.
  The target also measures the text in a style that stands for an inline picture, as wide as the input's first byte makes it.
  Each piece is then as wide as one picture for each of its bytes that does not continue a character, up to the widest width there is, with no hyphen and nothing added at a line's end.

- `line_placer` feeds its input to `layout::LinePlacer`, in faces built for the target that kern and form ligatures.
  The input is a line's text in three styles, each with or without letter spacing, and in styles that stand for inline pictures, which the target passes to the placer in pieces, with marks that change every few bytes.
  The input also decides whether the line is justified, whether it shows a hyphen, and whether the faces include the fallback face.

  The line ends where the widths that the measure finds for its parts add up to:

  - each stretch between spaces in one style is as wide as the measure finds it when the measure lays it out by itself, and the placer splits a stretch that is too long to draw as one into the parts that the header specifies;
  - each space is as wide as its style's space, and as style 0's in a picture's style;
  - the line includes all of the extra width that justification adds, if the line has a word space;
  - where the line shows a hyphen, it includes the width that the measure finds for the hyphen.

  The pen never moves back, and no glyph with an advance lies past the line's end.
  The placer reports each glyph with an advance at the pen and at its style's vertical position.
  The faces also have combining marks with no advance, which go above, below, or through a letter, or over two letters.
  The placer reports such a mark at the pen, or moves it onto the letter directly before it in the same style.
  If the placer moves the mark sideways, the middle of the mark is within the letter's columns, allowing for the slant of an italic.
  A moved mark clears the rows of the letter and of the marks already on it, unless it goes through the letter.
  The placer reports the same glyphs at the same positions however the text is cut into pieces.
  The placer reports every pen move, from the line's start to its end, each starting where the previous one ended.
  A glyph's move comes after the glyph, and starts at the pen position that the placer reported for it if the glyph has an advance.
  A picture's move comes after the picture, from the position where the placer reported it, and is as far as the picture is wide.
  The moves over spaces add up to the spaces and the extra width.
  Each move has its style's rise, none for a picture, and the moves and the pictures are the same however the text is cut.
  The marks change nothing about the glyphs or the moves, and a line with one mark throughout carries that mark on every move.
  A justified line has the same glyphs as the same line without justification.
  Justification moves no glyph back, moves each glyph by no less than the glyph before it, and moves no glyph by more than the extra width that it adds.
  The placer reports nothing before a line begins or after it ends.

- `list_marker` feeds its input to `layout::MarkerText()` and `draw::PaintMarker()`: the marker that a record specifies, for any number, and a shape drawn in a box of any size, with exactly the room it needs, less, or more.

  The text is what CSS's counter styles produce, as the target computes it independently, and is no longer than the room available.
  `PaintMarker()` draws a shape where its box is not empty and the room is enough.
  It then writes nothing past the shape's picture, and where it does not draw the shape, it writes nothing at all.
  A square is all ink.
  A disc and a circle in a square box are unchanged when flipped about either axis or either diagonal, and at no pixel does the circle have more ink than the disc.

- `face_setting` feeds its input to `layout::FaceSetting` and `layout::ChapterHyphenators`.
  The input holds records of blocks and run styles with arbitrary contents, and the target queries them in the order that the pager does.
  The target also sets up:

  - two hyphenators whose tables name languages, and the application's default language, the book's language, and a chapter's languages, each a tag of arbitrary bytes;
  - one of four fonts images built for the target: one with every kind of face; one with no regular serif, which records the underline and strike-through lines of its faces, some of zero thickness and some far too thick or too far from the baseline; one with more sizes than the setting keeps as steps; and one with only a fallback face;
  - the image, which the target either holds whole or reads one face at a time with limited room;
  - a reader who chose the serif or the sans;
  - a page with room beside it for any list's marker, for none, or for 8 or 24 pixels.

  The steps are the smallest sizes at which the image has a regular face of the reader's kind, and the reader's size is the step nearest to the size that the reader chose.
  A block's lines are as wide as the page less the block's margins and indent, each of them clamped to its limit, and the lines lie where the margins and the indent place them.
  The lines are as high as the block's record and the reader's face specify, clamped to their limits.
  The spaces above and below the block are its lengths, clamped to their limits.
  Those limits are the reader's own, none, or one of two sets that the target defines.
  A block's lines are justified where the book justifies them, unless the reader chose ragged lines, and where the reader chose justified lines for a block that is not a heading.
  A block's costs of hyphens are the squares of the gaps that the reader chose for lines aligned as the block's are, at the block's step.
  The costs for ragged lines and those for justified lines are each the reader's own, none, or one of two sets that the target defines, and the reader's choice of justification is any of the three.
  A length in pixels is within half a pixel of the sum of its three amounts.

  A run receives the first hyphenator whose table is for the run's language, as a simple reference reading of the tags and the list of three-letter codes determines; where neither table is for its language, the run receives none.
  A run in a heading receives no hyphenator, and no run receives one before the target passes a chapter's languages.
  Each run receives a number that identifies a face.
  The number stands for the face that a simple reference computation of the rules assigns the run, or for the block's own face where the run would need a ninth face in the block, with the fallback face of the same size.
  The number's vertical position is where the rules place raised and lowered text.
  A face at two heights counts as two of the block's faces, and so does a face that the block uses both in small capitals and not, both with old-style figures and not, or with two amounts of letter spacing.
  The number is in small capitals and has old-style figures as the run's style specifies.
  Its letter spacing is the run's, in proportion to the step that the run is laid out at, clamped to its limits, and rounded to a whole pixel.
  `FaceSetting` counts the runs that fell back to the block's own face this way (`RunsGivenUp()`), and the target checks the count.

  A block has a marker where its record specifies a known marker, and one for each of its outer items' markers that is known, in the record's order.
  The marker is either text or a shape.
  Marker text is set in the number that its own run received, and is as wide as its text measures.
  The block's own marker ends a space of that face before the first line, or before the block's later lines where the target queries it beside a drop cap, as it does for a block whose record marks one.
  Each outer marker ends a space before its item's start side, with the item's margin limited as the block's is, or a space before the marker inside it, whichever is further out.
  In a block read from right to left, each begins a space after them.
  The setting moves the block in for whichever marker reaches furthest past the room beside the page, in the first line or, where the record marks a drop cap, beside the capital.
  A marker is a shape's picture exactly where the face itself has no glyph for the marker, whatever the fallback face has.
  A block that is not a horizontal rule has no rule line.
  When the target queries a block again as a rule shown as a line, between its sides and in any columns of a table row, the block has one.
  That line is centered between those sides and lies within them, and is one CSS pixel thick.
  It is a quarter of the width between the sides, or the width by which the book centers it, and no wider than the distance between the sides.
  It lies within the block's line.
  A number's underline and strike-through lines are the ones that the image records for its face, or, where the image records none, lines computed from the face's size and x-height.
  Either way, the lines' thickness and their distance from the baseline stay within limits that the face's size sets.
  A number without a face has none.
  A picture is no taller than the page, and one of a known size, drawn as high as the setting makes it, is no wider than its block's first line, whatever width and height the book declares for it.
  A block has a drop cap only where the rules allow one, with at most three characters, each of which has an outline in the face that its style resolves to.
  The drop cap stands on the last of the lines that its size requires, beside those lines and one more for each line that its tail reaches into (one of the image's outlines is a capital with a tail).
  The lines beside it are narrower than the block's other lines by its ink and a third of the block's step, but no narrower than a tenth of the page.
  A query about a drop cap changes none of the measure's numbers.
  A picture is a drop cap only where it has a size, beside the two or three lines that its size in the book calls for.
  It is then as high as all but one of those lines plus what stands above the first line's baseline, keeps its shape, and makes the lines beside it narrower by its width and a third of the block's step, but no narrower than a tenth of the page.
  In an image that the target reads one face at a time, a number's face is one that the image holds (`FontImage::Hold()`), or none.

- `chapter_pager` feeds its input to `layout::ChapterPager`.
  Either the target writes a chapter from what the input describes and lays it out in pages, or it reads the input's own bytes as a segment and lays them out in pages.
  A chapter that the target writes has blocks with their own page-break requests and lengths, blocks that keep their white space as written, drop caps, text, styles, pictures, and runs of small blocks.
  The target lays it out with as few records for a page's lines, entries for the page chooser, and nodes for the line breaker as the input specifies.
  It lends some of the paragraphs that the pager offers a second measure with the same widths, which must change no line and no page.

  The target compares the lines and pages of a chapter that it wrote with those of the second implementation that the pager's unit tests use (`tests/support/pager_reference.h`), which holds the whole chapter in memory.
  For a chapter that the target wrote:

  - every piece of work ends `kOk`;
  - a block's lines are the lines that the setter produces from the block's whole text, with the same indentation, and each with the height, the space above, and the marks that its block and the previous block assign it;
  - where the target's rules assign a block a drop cap, the lines are those of the rest of its text, and the lines beside the drop cap are narrower, marked, and kept together;
  - a picture that comes first in a block whose record states a drop cap is that drop cap where the target's rules drop it, and is laid out as any other picture where they do not;
  - a large inline picture stands on a line of its own, as high as the target's rules make it, with the line before it ended, and a small one stays in its line of text, as wide as the target's rules make it;
  - the page down from a line, the page up to a line, and the page around a position consist of the lines that summing heights over the whole chapter selects, each at the position that the sum yields;
  - a page with more lines than there are records ends, or begins, where the records run out, and reports that it did;
  - paging down from the first line, each page begins where the previous one ended;
  - where the target changes one bit of the chapter, the pager either returns no lines for a block, or returns the lines it returned before, except for what the first two lines take from the previous block.

  For any bytes, every piece of work ends `kOk`, or reports that the chapter could not be read or has no such block.
  A page that is returned has lines that follow one another down the page, and a page of more than one line does not exceed the page's height.
  The lines of a table row, laid out side by side, count as one line, each in a cell and none above the row's first line.

  The target also reads the chapter from its first block with `SegmentReader`, and finds the first block that is not where the index has it, that cannot be read to its end, or that disagrees with the block before it about where their table row begins.
  Where a page lies wholly before that block:

  - its lines are in the chapter's order, with no block left out between them;
  - a page filled down, or around a place, holds that place, and ends after its last line: further into that line's block, or at the next block;
  - a page filled up ends with the line above the place requested, or with the whole of the place's table row;
  - each of a dozen pages, paging down from a place that the input selects, begins where the previous one ended.

  For both, no step makes more than one call to the segment reader or the setter, requests more than a page of data from the file, or accepts more lines than the breaker has nodes.
  No piece of work takes more steps than the chapter's bytes allow.

- `svg_tags` feeds its input to `draw::SvgTagReader` twice: once whole, and once in pieces, where the target hands back to `SvgTagReader` the end of each piece that it passes.

  Each call either consumes a byte or reports something.
  `SvgTagReader` reports things in an order that tags can have, and `Depth()` is the number of elements that were opened and not closed.
  Each tag is in the file where `TagOffset()` reports that it began.
  `SvgTagReader` reports no more bytes than it consumed, and an entity stands for one character.
  Once reading has failed, `SvgTagReader` reports nothing more.
  Both readings report the same things.

- `svg_sheet` feeds its input to `draw::SvgSheetReader` twice: the whole sheet, and the sheet cut into pieces of one of eight sizes.

  Each call either consumes a byte or reports something.
  `SvgSheetReader` reports a rule as its selectors, the properties it sets, and its end, in that order.
  A selector is a class or an element's name, made of the characters that a name may contain.
  A property's name is lowercase with no spaces.
  No selector, property name, or value is longer than its limit.
  Both readings report the same things, and report the same about what they dropped.
  The target also passes the input to `draw::SvgDeclarationReader` as the text of a `style` attribute, and to `SvgSheetReader` after the `{` of a rule.
  Both report the same declarations.

- `svg_values` feeds its input to each parser of an attribute's value (`draw/svg_values.h`), and to `ParseSvgTransform`.

  A parser that rejects the text leaves its output unchanged.
  White space around the text changes nothing, and neither does the case of a color's letters.
  A list of lengths has at least one length and no more than it has room for, and text that parses as a length parses as a list of one.
  A fitted view box lies where SVG places it, as the target computes again in floating point.

- `svg_path` feeds its input to `draw::SvgPathReader`, `PathFlattener`, and `Filler`: it draws a shape whole, and again in strips with its path data cut into pieces.

  A call returns at most one command more than the caller requested.
  A curve becomes at most 1,024 lines, and an arc at most 32,768.
  A line adds to no more cells than `MostCellsPerLine()`.
  The filler writes nothing outside the strip, and leaves every cell empty.
  The two pictures are identical, byte for byte.

- `svg` feeds its input to `draw::SvgRenderer`: it reads a file with nothing to draw into, draws it whole, and draws it in strips from the file cut into pieces.

  No call passes an outline more than `kMostCommandsPerStep` commands, passes the filler more than `kMostLinesPerStep` lines, fills more than one shape or stroke, reads more than `kReusedPerStep` bytes of what the file defined, or searches what it kept more than three times.
  No more than 32 groups are open, and the renderer keeps no more than there is memory for.
  That memory is one of eight sizes, and the target fills it with other data before each pass.
  Where it has room for the whole file besides what the renderer keeps in it, no transform comes too late, since the renderer can hold the path data before it.
  A file that is not a drawing leaves the picture unchanged.
  Every strip's reading of the file is the same reading, including the style rules and gradients it kept, and the two pictures are identical, byte for byte.
  The same holds when the target stores the file in a `SpoolWriter` and plays it back one band at a time, where each step reads one chunk and fills at most once.

- `spool` has `draw::SpoolWriter` replay a recording whose chunks are the input's bytes, in a picture of one of four widths, with one of four heights and four numbers of bands.
  The store may fail at one of its reads.

  Replaying a band ends, in no more steps than its chunks and the fillings that they can hold.
  A step reads at most one chunk, fills at most once, and adds to no more cells than its lines can.
  Nothing is written outside the band's strip or the filler's cells, and once a last filling has used the lines that are left, every cell is empty.
  A replay ends whole, as damaged, or, only where the store failed, with the store's failure, and after a failure the writer replays nothing.
  Replaying a band again produces the same rows, whatever the writer replayed in between.
  The target stops a replay once the filler has added to, or examined, 400,000 cells and pixels.

- `png` feeds its input to `draw::PngReader` in four ways: for the header alone with no memory, with the room and the pieces that the input chooses, with all the room that `PngReader` needs, and against a simple reference reading of the same file with zlib (`tests/support/png_reference.h`).

  No step reads more from its source than `MostInputPerStep()`, and reading the header alone reads exactly 33 bytes.
  Rows arrive in order, each in pieces from its left that a single step produces and that add up to the picture's width, and a picture is complete only with all of them.
  `PngReader` reports a lack of room only when it has less than `RowBytesFor()`, and reports a picture as interlaced only if the file's header marks it so.
  Reading the header alone reports what the whole reading reports about it.
  With the room it needs, `PngReader` produces the same rows whatever pieces the input comes in.
  The rows are the reference reading's rows, and `PngReader` ends where and how the reference reading ends.
  The reference reading counts the blocks in a row that produce nothing, and calls the data bad where the inflater rejects them.
  Where the data ends in a block that has produced nothing yet, `PngReader` may report bad data instead of truncated data, because the inflater rejects a block's header as soon as nothing could complete it.
  Where a chunk of the data is faulty and the data before it holds every row, `PngReader` ends in that chunk's fault, after any number of rows, because it reads the rest of the data after the last row.

- `gif` feeds its input to `draw::GifReader` in four ways: for the header alone with no memory, with the room and the pieces that the input chooses, with all the room that `GifReader` needs, and against a simple reference reading of the same file whose table stores each code's full string (`tests/support/gif_reference.h`).

  No step reads more from its source than `MostInputPerStep()` or produces more than one row, and reading the header alone reads exactly 13 bytes.
  Rows arrive in order, each as wide as the screen, and a picture is complete only with all of them.
  `GifReader` reports a lack of room only when it has less than `RowBytesFor()`.
  Reading the header alone reports what the whole reading reports about it.
  With the room it needs, `GifReader` produces the same rows whatever pieces the input comes in.
  `GifReader` ends where and how the reference reading ends, with the same rows, and skips the same extensions.
  `GifReader` outputs no row before it has read the image descriptor, and the number of pixels that it reports it decodes for the image is the number that the reference reading counts a row at a time.
  An image can be far wider than its screen, so for an image of more than 200,000 pixels to decode, the target takes no more steps than `GifReader` needs to decode that many.
  It also stops once the rows produced hold 262,144 pixels.

- `jpeg` feeds its input to `draw::JpegReader` in four ways: for the header alone with no memory, with the reduction, the room, and the pieces that the input chooses, with all the room that `JpegReader` needs in pieces of 4 KB, and at an eighth of the size.

  No step reads more from its source than `MostInputPerStep()`, or produces more than one row.
  Rows arrive in order, each as wide as the picture is read, and a picture is complete only with all of them.
  The reduction used is the one requested, or an eighth for a progressive picture, and the dimensions read are the picture's dimensions divided by it.
  `JpegReader` reports a lack of room only when it has less than `RowBytesFor()`, and any header it accepts is one for which it can report the room needed.
  Reading the header alone reports what the whole reading reports about it, and fails in the same way.
  `JpegReader` produces the same rows whatever pieces the input comes in, and ends at an eighth of the size in the same way as at the requested reduction.

- `jpeg_scans` feeds its input to `draw::JpegReader` as a file that it reads at any offset, which is how it reads every scan of a progressive picture.
  The input chooses the reduction, whether the JPEG reader reads a progressive picture by its first scan alone, and how much room the rows and the scans have.

  No step reads more from the file than `MostFilePerStep()`, or produces more than one row, and the rows arrive as they do for `jpeg`.
  Between one group of a progressive picture's rows and the next, `JpegReader` takes at least as many steps as the blocks of its scans need at `kScanBlocksPerStep` blocks a step.
  `JpegReader` decodes at most `kMostScans` scans, and with ample room leaves out only the scans past that number.
  It reports a lack of room only where the rows have less than `RowBytesFor()`, where the scans have less than `ScanBytesFor()`, or where it left a scan out.
  It reads a picture that is not progressive, and a progressive one by its first scan, from a file as it does from a source, with the same rows.
  A progressive picture that it reads whole is read whole with any room for scans from `ScanBytesFor()` up, unless it then has to leave out the scan of Y's DC values, and has the same rows where it decodes the same scans.
  Such a picture is also read whole at an eighth, and ends in the same way at another reduction.
  The rows of a progressive picture read whole are those of a baseline picture with the same coefficients.
  To check that, the target decodes the picture a second way: each scan over the whole picture, one after another, as T.81's Annex G describes them, into Y's coefficients.
  It writes those as a baseline file, which the JPEG reader reads, and compares the rows.
  The second way gives up on a file that is unusual in any way, such as one whose scans refine a bit out of order, and the target then compares nothing.
  In a file that the second way decodes, the JPEG reader must find no scan's data invalid or cut short.

- `picture_size` feeds its input to `draw::PictureSizes`, reading the file as the kind that the input specifies, in pieces of the size that the input specifies and in pieces of 4 KB, each time after the same sizer has read a GIF of a known size.

  Nothing remains of the earlier GIF.
  No step reads more from its source than `MostBytesPerStep()`, and the reading ends.
  Once the reading is over, a step does nothing and the size stays unchanged.
  A size is at least one pixel each way, and is the same whatever pieces the file comes in.
  The size is the one that the readers report when they read the whole file:

  - for a PNG or a JPEG, the size in its header, where reading only the header ends successfully;
  - for a GIF, the two numbers after its signature;
  - for a drawing, its size as the renderer computes it, from its own reading of the file's tags but with the same `SvgSizeReader`.

- `picture_cache` feeds its input to `draw::PictureCache`, which reads a file that the card holds: a whole file, or pictures that the target puts a header and lists before, with their checksums repaired or not, looking for a picture that the file claims to have or for another.

  Reading ends in a status, and leaves at most the one file open.
  A search finds a picture only where a second reading of the format, written in the target, finds it, and at the same position, and it reads no more headers than it may look at.
  The same holds for a search for the picture that fits a box, which returns that picture's size, or leaves the caller's key as it was.
  Another picture can be stored in the same file and reads back the same, and about half of the time that picture has more rows than the cache has memory for.
  When the cache stores the picture and reads it back, it writes and reads whole sectors, and a picture abandoned part way through is not found.
  The picture that the target looked for first is still there afterward, with the same rows.
  The memory that the cache gathers rows in is from one to eight sectors, and some of those sizes include part of one more sector.
  In some inputs, the target leaves each read after every call, looks for another picture, and resumes the read where it stood: the read resumes, continues from the row where it stood, and ends with the same rows and the same check of their checksum as a read that never stopped.
  The cache returns only whole rows, and no more rows than the picture has.
  Once the cache has read a picture whose rows' checksum is wrong, no search finds that copy again, and a mark taken at the picture's first row reads the same rows again.
  A picture stored unlisted is found by no search, and reads back the same from the mark that the cache returned.
  A picture read through without error has the file's own rows, is the picture requested, and has the checksum that its header records.
  Stored again, a picture takes the same place and reads back the same.

- `scale` feeds its input to `draw::Scaler`, with sizes that the input specifies (zero sides and sides past the largest allowed among them) and pixels that the input provides.
  Sometimes the pixels are all one gray, and sometimes the target passes an old row out of turn.
  The input also chooses whether the target passes each old row whole or in pieces of a few pixels.

  The scaler rejects a side that is zero or too long, and produces nothing.
  `Row()` and `RowPiece()` produce no new row, no new row is ready between two pieces of an old one, and `Step()` produces at most one.
  The new rows arrive in order, each as wide as the new picture, and there are as many of them as the new picture is high.
  A row passed out of turn stops the scaler.
  Every new pixel is within one gray level of the value computed in real numbers, and a picture of one gray stays that gray.

- `picture_maker` feeds its input to `draw::PictureMaker`.
  The target reads a file as a PNG, a JPEG, or a GIF, as the input specifies, reads its header, and then makes the picture at a size from 0 to 96 pixels in each direction.
  The picture has one of eight numbers of gray levels from 2 to 256, and one of four amounts of room for its rows, and the target feeds it pieces of the size that the input specifies.
  Where the input specifies it, the maker makes the picture from a file that it reads at any offset, as it makes a progressive JPEG from every scan.

  Reading the header ends, and a known header reports a picture of some size.
  The maker rejects a picture that it cannot make, and produces no row for it.
  It rejects a JPEG for lack of room only where its rows do not fit at an eighth of its size, as the target finds with its own JPEG reader.
  No step reads more from its source than `MostInputPerStep()`, or from its file than `MostFilePerStep()`, or produces more than one row.
  The maker wants a file only for a progressive JPEG.
  The rows arrive in order, each as wide as the picture made, no more of them than the picture is high and as many as the maker reports.
  Every pixel is the gray of one of the levels.
  A finished picture has every row, and an unfinished one reports why.
  A picture that the maker rejects as too large, which for a GIF it can do after `Make()` has accepted the picture, has produced no row.
  The maker begins no picture whose header specifies more pixels than `PictureMaker::kMostPixels` or more rows than `PictureMaker::kMostRows`.
  Neither has a GIF whose first image has more pixels for the GIF reader to decode than `PictureMaker::kMostPixels`: the target reads the file as far as the image descriptor with its own GIF reader to count them.
  The target abandons a picture once its steps have covered 4,000,000 pixels, counting a step as a row of the wider of the picture read and the picture made.
  The limit is there because a GIF of a few hundred bytes can claim a screen thousands of pixels wide and tens of thousands high, and its reader produces every row of it.
  A GIF's image can also be far wider than its screen, and decoding a pixel costs far more than producing a white one.
  So for an image of more than 500,000 pixels to decode, the target takes no more steps than the GIF reader needs to decode that many, at 1,024 pixels a step.

- `drawing_maker` feeds its input to `draw::DrawingMaker`, which makes the drawing at a size from 0 to 160 pixels in each direction.
  The input chooses the number of gray levels, how much of the file the maker reads at a time, how much memory a band has, and whether the store of the recording fails.

  The maker rejects a picture that it cannot make, and reads nothing for it.
  No step reads the source more than once, produces more than one row, or appends more than eight chunks to the recording.
  No row comes before the source's end.
  If the store refuses a chunk, the maker reports a store failure.
  The maker never runs out of room for a picture that it began, and within the lines that the target lets it draw (below), it stops at a drawing as too large only once the recording holds 2 MB.
  The rows arrive in order, each as wide as the picture, and every pixel is the gray of one of the levels.
  A finished picture has every row, and an unfinished one reports why.
  The pixels are those of the same drawing rendered in one strip and dithered, whether the maker rendered the drawing whole or recorded it.
  The target abandons a picture once the renderer has drawn 100,000 lines of it.

- `font` feeds its input to `draw::FontImage` and `draw::Face`.
  A raster face may use the dedicated interface role, while outline faces retain the four book and fallback roles.
  The target opens an image twice and examines its first twelve faces and its last.
  It looks up in each face the code points at the edges of its ranges and four code points that the input names.

  Opening ends the same way both times, and a rejected image has no faces.
  A search by a face's own family, style, and size finds a matching face, using the family numbers read from the image bytes.
  An image has records of underline and strike-through lines for all its faces or for none.
  A face's lines match a simple reading of its record's bytes, or the face has none.
  Finding a glyph takes no more steps than a binary search of the face's ranges.
  A glyph that the face returns has a bitmap of the size that its width and height specify, which lies entirely inside the image, and is the glyph that its number identifies.
  In a face whose ranges are sorted and do not overlap, a code point has a glyph exactly when a linear search of the ranges finds it, and the glyph matches a simple reading of the image's bytes.
  The face kerns every pair of its glyphs by the amount that a simple reading of the image's bytes finds, which is zero for a class that the face's table does not have, and kerns no glyph of another face.
  Every pair and triple of glyphs forms the ligature that a simple reading of the image's bytes finds: the first of the face's ligatures that consists of those glyphs, if that ligature's glyph is available.
  That glyph then lies inside the image, as any glyph does.
  No glyph of another face forms a ligature, and the face marks the glyphs that begin a ligature as a simple reading of the image's bytes does.

  The target then opens the image a third time, through a map with as much room as the input specifies, where each mapped stretch is a copy of exactly its size.
  At first the image maps only the header, the tables of faces and of their lines, and the optional layout checksum and family table.
  The checksum and each face's lines agree with those of the image opened as a span.
  The image holds a face exactly when the map has room for the face's stretch of the image, and maps only that stretch for it.
  While the image holds a face, the face returns the same glyphs as the image opened as a span returns, and kerns them and forms ligatures from them in the same way.
  At the end, nothing remains mapped.

  A face of outlines reports what its record holds, and a search by its role and style finds it.
  A glyph that it returns has an outline as long as its record states, within the face's own outlines.
  Through a map, the face has no glyph until the image holds it, and then it has the glyphs that the whole image has.

- `face_plan` reads a built-in face plan and compares its character lookup with a linear search.
  The target supplies every checksum but the font's, so changes to the characters, glyph numbers, and ligatures reach the rules that check them.
  The target checks each glyph number, the reverse mapping to a character or no character, and the order and indices of all ligatures.
  A plan that opens must include a usable kerning table.

- `kerning_table` reads an index for a built-in face and prepares nine glyphs at a size the input selects.
  The target supplies the checksum so changes to the index reach the reader.
  It checks the workspace bound and the dimensions of the resulting class table.
  It compares every pair with a linear search of the original rows and columns, including rounding, clipping, and the size mask.
  It also checks that class numbers follow the order of the glyphs, and that no class is all zeros or duplicates another.

- `glyph_store` sends `draw::GlyphStore` requests that the target generates from its input: values to store and keys to find, sectors to erase, losses of power during a write, and restarts.
  The flash is erased at the start, or every group begins with bytes of the input, with or without the header of the group's shape before them.
  Thirty-two of the target's keys are pairs that share a tag, a group, and a first slot, so that only the key in a record tells the two apart.

  The store reads nothing outside the flash, and a value that it finds lies among the records of one group.
  It writes only what flash can store without an erase.
  A search examines at most 32 slots in each of two groups.
  A value that the store accepted is the key's value, byte for byte, until its group is erased, through any loss of power and any restart.
  A value whose writing the power cut short is found whole or not at all.
  In flash that began erased, the store finds nothing for a key that it never accepted a value for.
  Storing an acceptable value fails only when the power fails, and reports no room only when neither of the key's groups is erased or has both room for the record and an erased slot within reach.
  Storing writes at most a header, the record in pieces of 256 bytes, and a slot.
  An erase step erases at most one sector, and reports correctly whether the group is then wholly erased.

- `outline` feeds its input to `draw::OutlineReader` and `draw::LetterPainter`.
  `OutlineReader` reports and measures the input's bytes as an outline, and `LetterPainter` fills them as a letter at a size and an em that the input specifies, with memory for as few rows at once as the input specifies.

  The target has `OutlineReader` report an outline twice, and `OutlineReader` reports it the same way both times, with no more items than the outline's points plus twice its contours, and begins and closes each contour once.
  Every point that `OutlineReader` reports lies inside the box that measuring finds, and that box extends no further than a point can.
  The painter rejects a letter for its size, for bytes that are not an outline, or as too large.
  Otherwise the painter makes the letter a picture of at most 255 pixels each way.
  The painter draws the letter in no more steps than the picture has rows, and writes only inside the bytes provided for its picture.
  The picture is the same whether the painter has memory for as many rows at once as the input specifies or for sixteen.
  Given one byte too few for the picture, or for a row of the filling, the painter reports that it has too little memory, and does not start the letter.

The `package` and `toc` targets do not take a ZIP file as their input.
Nearly every change to a ZIP file would fail an entry's checksum, and the engine would never reach the code that reads what the entry holds.
Instead, these targets receive the text of the files and build a valid ZIP file around them each time (`package` can also take the ZIP file itself).
The `png` target does the same for a picture.
Unless its input requests the file unchanged, the target repairs every chunk's checksum.
It may also treat what the `IDAT` chunks hold as the rows themselves, and compress them before `PngReader` sees them, in chunks of the size that the input chooses.
The `gif` target, unless its input requests the file unchanged, treats what its first image's data blocks hold as the image's indices and compresses them itself.
It puts clear codes and the end code where the input chooses, in blocks of the length that the input chooses.
It does so because nearly any change to compressed data would produce a code that cannot occur.
Each target's source describes how its input is laid out.
The first byte or two hold its choices: how much memory the code under test has, how large a piece it requests at a time, when the handler stops, and how many rows a strip of a picture has.

The targets that draw use a picture of at most 64 by 48 pixels.
They abandon a drawing once it reaches 200,000 lines, which a few bytes of arcs can request, and they then do not compare its pictures.
The target for a whole file also stops once the renderer has re-read 200,000 bytes of what the file defines, which a few bytes of `use` can request.

The hyphenator's bound is a single figure for a whole word, and most tables stay well under it, so work beyond what a table declares about itself would not show.
So some of its seeds are tables that declare the least a table can (patterns of one letter, states of one edge) but contain more.
With those tables, work that follows what the table actually contains exceeds the bound at once.

`tests/fuzz/targets.txt` lists the targets, one on each line, with the longest input that the engine may make for each, its dictionary, and the libraries it links.
The build, `tools/fuzz.py`, and the script that makes the seeds all read their targets from it.
So a new target needs a source file, `tests/fuzz/<target>_fuzz.cpp`, a module that makes its seeds (below), a line in that list, and an entry in this document that says what it covers.
`e2e.FuzzSeeds` fails while the list leaves out a target that has a source file or kept inputs.

Each target is built in two ways.

- **In every ordinary build**, the target is a program that runs once through the inputs kept for it in `tests/fuzz/inputs/<target>/`, and CTest runs it as `fuzz.<Target>`.
  So both compilers build the targets, the targets run with the sanitizers and without them on every change, and a fault that an input once found stays found.
  The kept inputs are the seeds and the inputs that found faults.
  `tests/fuzz/make_seeds.py` generates the seeds from text written for the purpose: a stream of each kind, a book of each kind, a table of contents with entries in it, a language's table and words for it, paragraphs of text, and a drawing that uses a little of everything.
  It runs a module for each target, named after the target, in `tests/fuzz/seeds/`: the module describes the target's input and makes its seeds.
  The modules write their seeds with `tests/fuzz/seeds/registry.py`, and take what more than one target's seeds hold from `builders.py` and `texts.py` there.
  The script runs the modules in the order of `targets.txt`, because the seeds of `picture_size` and `picture_maker` are made from those of `png`, `jpeg`, and `jpeg_scans`.
  A developer reduces an input that ever found a fault to the smallest input that shows the fault (`tools/fuzz.py --shrink`), and names it `found-` followed by what it found.
  Where a seed must carry the current version of a format for the code to read it (of a bundle, of a place file, or of the settings), `tests/fuzz/make_seeds.py` reads that version from the header that declares it (`kBundleFormat`, `kPlaceFormat`, `kSettingsFormat`).
  So once someone runs the script again, a change to the format leaves no seed rejected for its version.
  A seed that is meant to have another version carries the version after the current one.
  A bundle also carries the versions of the importer's rules, which the code that opens a bundle only returns, so the seeds have numbers of their own there, and a change to those rules changes no seed.
  Run the script again after a change to a format, or to what a target reads, and commit what it writes.
  CTest's `e2e.FuzzSeeds` runs it with `--check`, which fails while the kept seeds are not the ones the script makes, and names each that differs.
  For that, the script makes the same bytes with every version of Python and on every system, except where Python's zlib is another implementation, such as zlib-ng, that compresses the same data to other bytes.
  With such a zlib, the check compares only the names of the seeds of the targets that have compressed seeds, and CTest lists `e2e.FuzzSeeds` as skipped if it finds nothing wrong.
  The script then does not write those targets' seeds; the comment on `SAMPLE` in the script says how to move the seeds to another zlib.
- **For fuzzing**, the target is linked with LLVM's fuzzing engine, libFuzzer.
  The engine generates new inputs by mutating the ones it has, keeps each input that reaches code that no input reached before, and continues from those.
  `tools/fuzz.py` builds the targets that way and runs them:

  ```
  tools/fuzz.py                  # every target, a minute each
  tools/fuzz.py --time 3600      # an hour each
  tools/fuzz.py xml zip          # only those two
  tools/fuzz.py --merge          # reduce the inputs kept for every target
  ```

  It ends with a line for each target in each build: how many kept inputs the run replayed, how many inputs it tried after them, how many of those it kept, and whether it found anything.
  The engine replays every kept input before it tries a new one, however long that takes.
  A run whose time was over before it tried any has looked for nothing new, so the summary says that it only replayed, and `tools/fuzz.py` fails, with the exit code 3 where no run found anything.
  It limits each target's inputs to a length that holds what the target reads (`tests/fuzz/targets.txt`).
  The engine reads only the start of a kept input that is longer, so `e2e.FuzzSeeds` also fails while an input kept for a target is longer than the target's limit, and names the input.

  It takes its own turns among the heavy checks ([the queue](checks.md#the-queue-for-heavy-checks)): one turn with the whole machine to build the targets, and then one in the background for the runs.
  The runs are in no hurry, and in the background they hold nothing up.
  In the background a run has the lowest priority the machine has, and as many runs proceed at once as the background has processors: two on a Mac with two efficiency cores.
  So a run tries far fewer inputs in its minute than it would with a processor to itself, about a ninth as many on a busy Mac, and a pass over many targets takes a long time.
  To get further, give a run more time, or start it in an ordinary turn (`tools/queued --cores 4 tools/fuzz.py --time 600 svg`), where it does all of its work at the ordinary priority.
  In such a turn it builds with as many processors as the turn has, and makes no more runs at once.

  It runs each target in two builds at once: one with AddressSanitizer, and one without.
  It does so because the heap inside a block is laid out one way with AddressSanitizer and another way without it, and the firmware uses the layout without it.
  The inputs that the engine has kept are in `.fuzz/corpus/`, and the next run starts from them, so a run gets further the more runs have come before it.
  They grow with every run, and in time most of them reach nothing that smaller ones do not reach.
  `tools/fuzz.py --merge` has the engine reduce them to a set that reaches the same code in both builds.
  Each target's merge may take 50 minutes (`--time SECONDS` for another limit), because it runs every kept input once in each build.
  Where a merge takes longer, fails, or meets an input that makes the target fail, the script leaves all of that target's inputs as they were, says so, and fails.
  The engine saves an input that makes a target fail in the folder that `tools/fuzz.py` passes it, `.fuzz/found/`, and the summary that `tools/fuzz.py` prints explains how to reproduce the failure and how to reduce the input (`tools/fuzz.py --shrink FILE TARGET`).
  An input can fail in one build and pass in the other, so the summary names the build that the input failed in, and `--shrink` reduces the input in a build where it fails: the build whose folder in `.fuzz/found/` holds it, if it fails there, or else the first build in which it fails.
  It needs the LLVM version named in `tools/llvm-version`, because Apple's compiler has no fuzzing engine.

Fuzzing is not one of the checks that a pull request must pass.
A minute per target finds only problems that lie near the seeds, and it takes hours, starting from a set of inputs kept between runs, to find the rest.
So fuzzing has its own workflow, `.github/workflows/fuzz.yml`, which runs `tools/fuzz.py` on GitHub's Linux machines, with the targets split four to a job and all the jobs running at once:

- for a pull request that changes anything a target is built from (the portable parts, the reader's code for the settings file, the page index, and the library's index, `tests/fuzz`, `third_party`, the build's own files), five minutes per target in each build;
- for main, every night, half an hour;
- when someone starts it by hand, for as long as requested, on the named targets, for example an hour per target before anyone considers a set of readers finished: `gh workflow run fuzz.yml -f seconds=3600 -f targets='svg png'`.

A run for main keeps the inputs that the engine has kept, and the next run, including a pull request's run, continues from them.
Before it saves them, the run merges those of the targets that it fuzzed (`tools/fuzz.py --merge`), so that the next run spends little of its time on replaying them.
A merge that fails loses nothing: the run saves all of that target's inputs, gives a warning, and passes if it found nothing.
Its summary has a line for each target: how many inputs were kept for it before the merge and after it, or why there was no merge.
The whole list of targets divides into groups of four, in its own order, and each group has a number (`tools/fuzz.py --groups` prints them).
A job fuzzes the targets of one group and keeps the inputs of all the group's targets together, under the group's number.
A run of a few named targets has a job for each group that holds one of them, with that group's number: the job brings back the whole group's inputs, fuzzes the named targets, and keeps the whole group's inputs again.
A new target belongs at the end of the list (`tests/fuzz/targets.txt`): one added in the middle moves every later target into another group, away from the inputs kept for it.
CTest's `e2e.FuzzTool` checks the groups, and that the workflow's plan step prints them.
With stand-ins for the engine, it also checks what the summary reports, and that a merge keeps every input that either build needs and, when it cannot finish, every input there was.
In a pull request's run, replaying the kept inputs tests the changed code on all of them, so a target that had no time for more gets a warning, and the run passes.
A run for main fails there, because it looked for nothing new.
The workflow's path filter names what the targets are built from, and CTest's `e2e.FuzzFilter` compares it with the files that the targets include: a target that tests more of the reader fails that test until the filter names the code that it reaches.
A run that finds something fails.
Its summary names the target and the input, in the lines that `tools/fuzz.py` ends with.
The input is among the run's files, along with what each run printed.
`gh run download` fetches them, and the summary's own lines explain how to reproduce the failure on a developer's computer and how to reduce the input.
The rules for `main` do not require these runs, so check a pull request's run before you merge the pull request.
Closing or merging a pull request cancels its run if that run is still in progress, and the nightly run for `main` fuzzes the merged code.
The workflow fuzzes whatever targets `tools/fuzz.py` lists, so the workflow fuzzes a new target without naming it.

On a developer's computer, run `tools/fuzz.py` for a minute on the targets of what changed, which finds problems that lie near the seeds.
Run it for as long as you like, starting from what that computer has kept.

Fuzzing does not test the following:

- **How long a call takes.**
  A target counts what a call reads, not how long the call takes.
- **A bound that only a large input can reach.**
  The engine's inputs are at most 32 KB for `segment` and 16 KB for every other target, and only a ZIP directory of more than five blocks, or a megabyte of blocks that produce no output, could test whether a step stays within its bound.
  The unit tests build those files and hold the same bounds over them.
  The same goes for the megabyte of what a drawing defines that the renderer may re-read: the target abandons a drawing long before that, and a unit test builds a file that reaches it.
- `ZipArchive::Find`, which reads as much of a directory as it needs to, and which no check here holds to a bound.
- **Whether a drawing is drawn correctly.**
  The SVG targets check that a picture is the same however it is cut into pieces, not that it is the picture the file describes.
  The unit tests and the end-to-end tests check that, because they have something to compare it with.
- **A drawing of any size.**
  The pictures are small, and path data too long for the renderer to hold takes up a large part of the longest input that the engine makes, even with little memory for definitions.
- **Constructs that need several tags that agree with one another**, short of a long run: a `use` that names another `use`, a group inside what is used, or `inherit` for a property.
  The engine is slow to reach these by mutating bytes, and it has not tried what it has not reached.
  The seeds for a drawing include one of each such construct that the engine's kept inputs in `.fuzz/corpus/` do not reach, as a build of the targets with clang's source coverage shows when it runs over those inputs.
  With those seeds, the only parts of the renderer and the style-sheet reader that the engine's inputs and the seeds together do not reach are the megabyte above, the names that the renderer uses for things in its reports, and checks that nothing written in a file should be able to trip.
  The seeds alone reach less.
