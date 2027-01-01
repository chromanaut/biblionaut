# XML

`epub/xml.h` reads XML: the files that describe an EPUB, and its chapters.
[expat](https://libexpat.github.io) does the parsing behind `XmlParser`, and the rest of the code never sees expat itself.

- The parser reads a document from a `ByteSource`, 1 KB at each `Step()`, and never holds the whole document, so it can parse a chapter as the chapter comes out of the ZIP file and the inflater.
  It reports each thing to an `XmlHandler` as soon as it finds it, or at the end of the step (Batches, below): the start of an element with its attributes, the end of an element, text, and an entity that it did not expand.
  A step reports what is in its own kilobyte, plus the one tag, comment, or declaration that an earlier kilobyte began and this one finishes.
  So a step starts at most 342 elements (`<a>` is three bytes).
  By default, when an item is too long to finish in one piece, expat waits: it does not parse again until twice as much input has arrived, and then reports all of it in one step.
  The parser turns that deferral off.
  Instead, it scans an unfinished item again at each step until the item ends, and a step scans no more than the parser's memory holds.
  `Begin(source, handler, tagsPerStep)` can limit the number of tags that one step reports, counting each start tag and each end tag.
  When a step reaches the limit, the parser pauses expat at that tag.
  The next step resumes expat on the rest of the same piece and reads nothing from the source, so each step either reads a new piece or finishes one it already holds, never both.
  With enough memory, the handler receives the same calls, with the same text in each, whatever the limit.
  Each time expat returns, at the end of a piece or at a pause, it copies the names of the open elements into memory that it allocates.
  Pauses therefore change when expat allocates, so when a document needs nearly all of the parser's memory, a limit can change whether and where the parser runs out.
  Up to that place, the handler receives the same calls.
  Expat reports an empty-element tag such as `<br/>` as a start and an end together, so a step that pauses at its start reports one tag more than the limit.
  The importer sets a limit of 16 tags ([Importing a chapter](chapter-import.md)), and the table of contents reader sets one that depends on the number of files in the book ([The table of contents](toc.md)).
  No other caller sets one.
  A handler can also end the step itself, after the tag that it is receiving (`PauseAfterTag()`): the parser then pauses there as it does at the limit.
  The importer does so when the styles of the step's elements have taken as much work as a step may do.
- **Batches**: a caller can lend the parser memory in which it keeps what a step finds, until expat has finished with the step (`Begin()`, `epub/xml_batch.h`).
  The parser then reports all of it to the handler: the same calls in the same order, each with the `ByteOffset()` that it has without batches.
  On an X4, the cache holds 16 KB, less than the code of expat and of the importer together.
  Without batches the two take turns at every tag, and each pushes the other out of the cache; with them, each runs once in a step.
  An import spends between 6% and 22% less processor time that way, and the more tags a chapter has, the more it saves (calculated for four chapters, with a simulation of the X4's processor and cache).
  Only the importer lends the parser memory for batches: 4,096 bytes ([Importing a chapter](chapter-import.md)).
  When a handler asks for a pause in the middle of a batch, the step ends there.
  The next step reports the rest of the batch and reads nothing.
  With split delivery the step can also end as soon as it fills a batch.
  A deadline allows delivery to yield between events.
  For [chapter imports on two cores](book-importer.md#parsing-chapter-text-on-the-second-core), `CaptureBatch()` records events without calling the handler.
  The application delivers the earlier batch while the worker reads the next.
  If an event needs a direct call, the worker requests a serial replay of the chapter.
  The parser pauses expat early where the batch has less room left than one more token can take (`XmlBatch::MostTokenBytesFor()`, 2,112 bytes).
  So only a tag longer than the whole batch can find no room, and such a tag is always the first of its step: the parser reports it at once, as it does without batches.
  With less than 3,168 bytes (`kLeastBatchBytes`), the parser does not use batches.
  Nor does it for a document whose type declares a value for an attribute, because each of its short tags can then have attributes of any length.
- **Memory**: the caller provides the parser with a block of memory when it creates the parser, and expat allocates everything it needs from that block, through a small heap, written for this project, that lives inside the block (`core/region_heap.h`).
  Neither the parser nor expat allocates anything from the general heap.
  After a document ends or fails, `ScratchAfterDocument()` can free expat and lend the caller one allocation until the next `Begin()` or the parser's destruction.
  This resets the heap's per-document counters and preserves the parser's status, line, and byte offset.
  The [book importer](book-importer.md) uses this space to read picture sizes when the book's paths fill the usual space.
  That heap checks every piece that expat frees or resizes by walking its own records to that piece.
  So if the library makes a mistake with a pointer (frees one twice, frees one kept from an earlier document, or frees one that points into the middle of a piece), the heap rejects the pointer and counts the rejection, and the mistake cannot make the heap hand out memory outside the block.
  The heap also keeps each piece's size in two places, in the piece's own record and in the record of the piece after it, and follows a size only where both agree.
  So if the library writes past the end of a piece and changes one of the two sizes, the heap treats the piece of that size as in use, and never hands it out, until the parser begins the next document.
  A check walks past 17 pieces on average.
  Expat frees or resizes a piece, at a cost of one check, about once in every 12 to 25 things the parser reports.
  On the desktop, the checks cost under 1% of the parser's time.
  The parser rejects a document that needs more than the block (`kNoMemory`).
  In practice, such a document has elements nested hundreds deep, or a name longer than the block.
  Text can be any length.
- **Long tokens**: expat must hold a whole tag, comment, or processing instruction before it reports the token.
  It keeps an unfinished token in a buffer that must also have room for the next kilobyte of the document.
  It doubles the buffer when the two do not fit, and holds the old buffer and the new one while it copies.
  It copies the values of a tag's attributes into a second block, which grows in the same way.
  So a token that fits a buffer of some size can need three times that size, and one long `alt` text could end a chapter with `kNoMemory`.
  The parser therefore shortens a token that is too long for its memory before expat reads it (`XmlTokenLimiter`, `epub/xml_token_limit.h`).
  It allows expat a buffer of a sixth of its memory, rounded down to a power of two (`XmlParser::MostTokenBytesFor()`).
  With the 24,576 bytes that a device without PSRAM gives the parser, the buffer is 4,096 bytes, and holds a token of 2,976 bytes and the next kilobyte.
  A comment or a processing instruction longer than that loses its end; the parser reports nothing of either at any length.
  An attribute's value longer than a third of that, 992 bytes, loses its end, so that a tag with three long values still has room for its other attributes.
  A tag that reaches the limit loses the attributes and the white space that follow, and remains an empty-element tag if it was one.
  The parser cuts a value between two characters, and never inside a reference such as `&amp;`.
  The handler receives the same elements and the same text as it would from the whole document.
  `TokensShortened()` reports how many tokens of the current document the parser shortened.
  `Line()` and `ByteOffset()` do not count the bytes that it removed.
  The parser does not shorten an element's name or an attribute's name, the declarations of a DOCTYPE, the XML declaration, or anything in a UTF-16 document.
  Where a DOCTYPE declares a default for an attribute, an element whose attribute the parser dropped gets the default.
  On the desktop, finding where the tokens end takes about a tenth of the parser's time (measured over the chapters of the books in `corpus/`).
- **Tables of names**: expat keeps the names of a document's elements and attributes in hash tables, and mixes a salt into each hash.
  Someone who knows the salt can write a book whose names all collide, so that expat compares each tag's name with every other name.
  Such a document took about five times as long to parse with 24,576 bytes of memory, and up to ten times with 65,536 (measured on the desktop); the parser's memory limits the number of names.
  So the firmware sets a random salt at each start, for every parser (`XmlParser::SetSalt()`).
  The desktop programs and the tests keep a fixed salt, so that each run does the same work.
  The handler receives the same calls with any salt.
- **Speed**: on an X4, the parser read about 960 KB a second, with every event counted and checksummed (measured on the device).
  Book by book, the rate ranged from 640 KB a second, for a book dense with markup, to 1,890 KB a second, for Chinese prose with few tags, with a median of 940 KB a second.
- **Bad input**: the parser does not trust the document.
  Whatever bytes the document holds, parsing ends with a status.
  The parser rejects a document that is not XML, with expat's error number and the line the error is on, unless it repaired the mistake (below).
  By then the parser has already reported everything it found before the error.
  If a read fails, `ByteOffset()` counts the bytes passed to expat before that read, after shortening long tokens.
- **The parser does not expand entities.**
  The five entities that every XML document has (`&amp;` and the rest) and numeric character references (`&#160;`) come out as text.
  If the document names a DTD, as XHTML with a `PUBLIC` doctype does, the parser reports an HTML entity such as `&nbsp;` to the handler by name.
  In a document that names no DTD, such an entity is an error under XML's rules, and parsing stops there, unless the parser repairs the document (below).
  An entity that a document declares for itself comes out as text, exactly as the reference was written.
  So no document can make the parser expand anything without end.
  The parser passes an attribute's value whole, so it has no way to report a reference inside the value by name.
  It drops an undeclared reference from the value and does not report that it did (`alt="caf&eacute;"` arrives as `caf`).
- **Stopping, and what a handler may do**: a handler may stop the parser from inside one of its own calls.
  The parser then reports nothing more to it, not even the end of an element written as one tag (`<br/>`) whose start it was reporting.
  Parsing ends as `kStopped`, whatever else was wrong with the document at that point.
  The parser counts these requests in `xml_stops`.
  For example, the stylesheet reader stops when it reaches the body.
  `xml_failures` counts parser and source errors.
  The caller reports its own errors separately.
  A handler must not begin or step the parser that is calling it.
  `Begin()` and `Parse()` called from a handler return `kInUse`, `Step()` called from a handler does nothing and returns false, and the document in progress continues.
- **Names** come out as written, prefix and all (`dc:title`).
  The parser does not resolve namespaces, which also means it can still read a book that uses a prefix that the book never declares.
- **Encodings**: the parser accepts UTF-8, UTF-16, ISO-8859-1, and US-ASCII, and outputs everything as UTF-8.
  It rejects any other encoding (`kUnsupportedEncoding`).

## Repairs

A browser reads a page of HTML with a mistake in it to its end, and a book's XHTML has the same mistakes; XML's rules would end the chapter at the first.
So the importer has the parser repair a chapter's mistakes before expat reads them (`XmlRepairs::kHtml`, `epub/xml_repair.h`), in each pass over the chapter and in the pass over its head for its style sheets ([Importing a chapter](chapter-import.md), [A document's style sheets](document-sheets.md)).
The parser reads a package, a table of contents, and every other document as XML's rules say: an EPUB 3 package's `<meta>` has text in it, which the repairs below would move.

- **What the repairer repairs**:
  - an end tag that closes an element other than the innermost open one: where an element further out has that name, the repairer closes the elements inside it first, as a browser does with a tag closed out of turn (`<b><i>x</b></i>`); where none has, it drops the end tag; a name in other cases of its letters matches (`<P>x</p>`);
  - an element still open at the document's end, which it closes there;
  - an element that HTML defines as empty, such as `<br>`, `<img>`, or `<link>`, written without its slash: the repairer makes it an empty element, unless the element's own end tag follows with nothing but white space before it;
  - a reference to a character by an HTML name, such as `&nbsp;`, in a document that names no DTD and declares no entities: the repairer writes the character's number (`&#160;`), or `&amp;name;` for a name that HTML does not define; in a document that names a DTD the parser reports the name by itself (above);
  - an `&` that begins no reference, or a name with no `;` after it (`AT&T`, `?x=1&y=2`), which becomes `&amp;`;
  - a missing `;` after a numeric reference with at least one digit (`&#65` becomes `&#65;`), and a number outside XML's allowed characters (`&#0;` or `&#x110000;`), which becomes U+FFFD however many leading zeros it has;
  - a `<` that begins no tag (`a < b`), in text or in an attribute's value, which becomes `&lt;`; and `]]>` in text, whose `>` becomes `&gt;`;
  - an attribute's value without quotation marks (in `<img src=images/cover.png/>` the first slash belongs to the path and the last closes the tag), an attribute with no value (`nowrap`), and two attributes with no space between them;
  - two dashes inside a comment, which XML forbids: a space goes between them;
  - anything after the root element but white space, comments, and processing instructions, which the repairer drops;
  - a character that XML forbids (a control character other than a tab, a line feed, and a carriage return), which it drops; and, in a document in UTF-8, a byte that is not UTF-8, or U+FFFE or U+FFFF, which becomes U+FFFD;
  - a comment, a CDATA section, or a processing instruction left open at the end, which it closes.
- **What it does not repair**: a name that is not a name, a mistake in a DOCTYPE or in the XML declaration, an attribute written twice, an encoding that the parser does not read, and a document in UTF-16, which passes unchanged.
  The parser still ends the document at such a mistake.
- **A document that is XML passes unchanged**, byte for byte, and the parser reports the same things for it with repairs and without.
  The exception is an element that HTML defines as empty with something in it, such as text inside `<br>` and `</br>`, or inside `<hr>` and `</hr>`.
  The repairer puts that content after the element, as a browser does.
  It keeps up to 47 bytes of white space between those tags in place.
  Longer runs move after the element, just as text does.
  White space inside the closing tag, before its `>`, has no such limit.
- **Positions**: `Line()` and `ByteOffset()` count the bytes that a repair adds or removes, as they leave out the bytes that the limiter removes.
  A document with no mistake has the positions it has without repairs.
  A repaired document is at most six times as long as the document, and 576 bytes longer for the end tags that close what is open at its end (`XmlRepairer::MostWrittenFor()`).
- **Memory**: the repairer takes 1,696 bytes of the parser's memory for each document it repairs (`XmlRepairer::kMemoryBytes`): a kilobyte of the document, the names of the open elements, and what it holds while it decides what some bytes are.
  It keeps the names of the 64 outermost open elements, up to 384 bytes of them, none longer than 64 bytes; past those it closes no element whose name it did not keep, and passes each end tag there as it is.
  Over the 945 documents of `corpus/`, the most memory that the parser used with 24,576 bytes was 17,192 bytes without repairs and 18,904 with them (measured on the desktop).
  An `XmlParser` takes 272 bytes, of which its repairer takes 112 and its batch 28; the repairer's code takes 11,476 bytes of the firmware's flash, and the parser's own 520 bytes more (measured with the firmware compiler).
- **Work**: the repairer reads each byte once.
  It passes runs of text, of quoted values, and of the names in tags straight through, and examines the rest byte by byte.
  A step of the parser reads at most one piece of the document into the repairer, and gives expat at most a kilobyte of the repaired document, as it would without repairs.
  Each step fills up the repairer's input, so what expat has read never trails the document by more than the repairer holds.
  Where a piece ends inside an end tag or a reference, which the repairer holds until it has the rest, that step gives expat those few bytes fewer, and expat's later pieces begin that much earlier than without repairs.
  So a chapter with a limit on its tags in a step (as the importer sets) can take a step more or fewer.
- **Speed**: over the documents of `corpus/`, `bn-xml book` read 73 MB a second without repairs and 63 MB a second with them, a sixth slower (`host-release`, measured on the desktop).
  The repairer by itself spends about 0.5 ns on each byte of text and 7 ns on each byte of markup there.
  These figures come from the desktop only.
- `Repairs()` counts the mistakes that the parser repaired in the current document.

expat is not in this repository.
CMake downloads the release named in `third_party/expat/CMakeLists.txt`, checks its hash, and compiles it with the settings in `third_party/expat/expat_config.h`, the same for the desktop and the device.
Those settings leave out what an EPUB does not need: entity expansion, parameter entities, and external DTDs, and namespace processing.
In the firmware, expat occupies 71 KB of flash once any code there uses it.

`bn-xml` runs the same code on the desktop:

```
./build/host/tools/xml/bn-xml events chapter.xhtml
./build/host/tools/xml/bn-xml book book.epub
./build/host/tools/xml/bn-xml book book.epub --memory 16384
```

`events` prints what the parser finds in one file, one event to a line.
With `--repair`, either command repairs a document as the importer repairs a chapter (for `book`, each file whose name ends in `.xhtml`, `.html`, or `.htm`), and reports on standard error how many mistakes it repaired.
`book` parses every XML file in an EPUB as it reads the file out of the ZIP archive.
For each file it prints how parsing ended, a checksum of the file's events, and the most memory the parser used.
At the end it prints the count and the combined checksum of all the files' events (`epub/xml_digest.h`), and how many bytes the parser was given, which end in each file where the parser stopped.
The firmware's book check reports the same figures for a book ([Reading the books on a card](book-check.md#the-desktop-tools-that-match-it)).
A file that `bn-xml` cannot open in the EPUB is not one of the documents, and the last line counts it by itself (`not opened: 1`).
`--memory` limits the parser to that many bytes, as a device would.
Without it, `bn-xml` gives the parser 8 MB, with which the parser shortens no token of a megabyte or less.
When the parser shortens tokens of a document, `bn-xml` reports on standard error how many, and to what length, and the last line of `book` counts those of all the files (`tokens shortened: 1`).

The unit tests check what the parser reports for documents written for them, and for one of those documents with each of its bits flipped in turn, cut short at every length, and with a byte inserted or removed at every position.
They parse documents whose tokens are far longer than the parser's memory, and tokens of exactly the limit, with each of several amounts of memory, and check that the parser's memory refuses no allocation.
The limiter's own tests check what it keeps of documents written for them.
They also shorten random well-formed documents, and check that each still parses, with the same elements and text and the start of each attribute's value, and that the limiter keeps the same bytes however the document is divided into pieces.
An end-to-end test (`tests/e2e/xml_tool.py`) compares `bn-xml` with the expat that Python ships, which is a different build and a different version, driven by different code (`tests/e2e/reference/xml_events.py`): every event of every document must agree.
