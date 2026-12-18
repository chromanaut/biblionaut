# XML

`epub/xml.h` reads XML: the files that describe an EPUB, and its chapters.
[expat](https://libexpat.github.io) does the parsing behind `XmlParser`, and the rest of the code never sees expat itself.

- The parser reads a document from a `ByteSource`, 1 KB at each `Step()`, and never holds the whole document, so it can parse a chapter as the chapter comes out of the ZIP file and the inflater.
  It reports each thing to an `XmlHandler` as soon as it finds it: the start of an element with its attributes, the end of an element, text, and an entity that it did not expand.
  A step reports what is in its own kilobyte, plus the one tag, comment or declaration that an earlier kilobyte began and this one finishes.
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
  The importer sets a limit of 16 tags ([Importing a chapter](chapter-import.md)).
  No other caller sets one.
- **Memory**: the caller provides the parser with a block of memory when it creates the parser, and expat allocates everything it needs from that block, through a small heap, written for this project, that lives inside the block (`core/region_heap.h`).
  Neither the parser nor expat allocates anything from the general heap.
  That heap checks every piece that expat frees or resizes by walking its own records to that piece.
  So if the library makes a mistake with a pointer (frees one twice, frees one kept from an earlier document, or frees one that points into the middle of a piece), the heap rejects the pointer and counts the rejection, and the mistake cannot make the heap hand out memory outside the block.
  A check walks past 17 pieces on average.
  Expat frees or resizes a piece, at a cost of one check, about once in every 12 to 25 things the parser reports.
  On the desktop, the checks cost under 1% of the parser's time.
  The parser rejects a document that needs more than the block (`kNoMemory`).
  In practice, such a document has elements nested hundreds deep, or a name longer than the block.
  Text can be any length.
- **Long tokens**: expat must hold a whole tag, comment or processing instruction before it reports the token.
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
- **Speed**: on an X4, the parser read about 960 KB a second, with every event counted and checksummed (measured on the device).
  Book by book, the rate ranged from 640 KB a second, for a book dense with markup, to 1,890 KB a second, for Chinese prose with few tags, with a median of 940 KB a second.
- **Bad input**: the parser does not trust the document.
  Whatever bytes the document holds, parsing ends with a status.
  The parser rejects a document that is not XML, with expat's error number and the line the error is on.
  By then the parser has already reported everything it found before the error.
  If a read fails, `ByteOffset()` counts the bytes passed to expat before that read, after shortening long tokens.
- **The parser does not expand entities.**
  The five entities that every XML document has (`&amp;` and the rest) and numeric character references (`&#160;`) come out as text.
  If the document names a DTD, as XHTML with a `PUBLIC` doctype does, the parser reports an HTML entity such as `&nbsp;` to the handler by name.
  In a document that names no DTD, such an entity is an error under XML's rules, and parsing stops there.
  An entity that a document declares for itself comes out as text, exactly as the reference was written.
  So no document can make the parser expand anything without end.
  The parser passes an attribute's value whole, so it has no way to report a reference inside the value by name.
  It drops an undeclared reference from the value and does not report that it did (`alt="caf&eacute;"` arrives as `caf`).
- **Stopping, and what a handler may do**: a handler may stop the parser from inside one of its own calls.
  The parser then reports nothing more to it, not even the end of an element written as one tag (`<br/>`) whose start it was reporting.
  Parsing ends as `kStopped`, whatever else was wrong with the document at that point.
  A handler must not begin or step the parser that is calling it.
  `Begin()` and `Parse()` called from a handler return `kInUse`, `Step()` called from a handler does nothing and returns false, and the document in progress continues.
- **Names** come out as written, prefix and all (`dc:title`).
  The parser does not resolve namespaces, which also means it can still read a book that uses a prefix that the book never declares.
- **Encodings**: the parser accepts UTF-8, UTF-16, ISO-8859-1 and US-ASCII, and outputs everything as UTF-8.
  It rejects any other encoding (`kUnsupportedEncoding`).

expat is not in this repository.
CMake downloads the release named in `third_party/expat/CMakeLists.txt`, checks its hash, and compiles it with the settings in `third_party/expat/expat_config.h`, the same for the desktop and the device.
Those settings leave out what an EPUB does not need: entity expansion, parameter entities and external DTDs, and namespace processing.
In the firmware, expat occupies 71 KB of flash once any code there uses it.

`bn-xml` runs the same code on the desktop:

```
./build/host/tools/xml/bn-xml events chapter.xhtml
./build/host/tools/xml/bn-xml book book.epub
./build/host/tools/xml/bn-xml book book.epub --memory 16384
```

`events` prints what the parser finds in one file, one event to a line.
`book` parses every XML file in an EPUB as it reads the file out of the ZIP archive.
For each file it prints how parsing ended, a checksum of the file's events, and the most memory the parser used.
At the end it prints the count and the combined checksum of all the files (`epub/xml_digest.h`).
The firmware's book check reports the same two figures for a book.
`--memory` limits the parser to that many bytes, as a device would.
Without it, `bn-xml` gives the parser 8 MB, with which the parser shortens no token of a megabyte or less.
When the parser shortens tokens of a document, `bn-xml` reports on standard error how many, and to what length.

The unit tests check what the parser reports for documents written for them, and for one of those documents with each of its bits flipped in turn, cut short at every length, and with a byte inserted or removed at every position.
They parse documents whose tokens are far longer than the parser's memory, and tokens of exactly the limit, with each of several amounts of memory, and check that the parser's memory refuses no allocation.
The limiter's own tests check what it keeps of documents written for them.
They also shorten random well-formed documents, and check that each still parses, with the same elements and text and the start of each attribute's value, and that the limiter keeps the same bytes however the document is divided into pieces.
An end-to-end test (`tests/e2e/xml_tool.py`) compares `bn-xml` with the expat that Python ships, which is a different build and a different version, driven by different code (`tests/e2e/reference/xml_events.py`): every event of every document must agree.
