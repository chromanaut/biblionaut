# XML

`XmlParser` (`epub/xml.h`) reads the XML in an EPUB: the files that describe the book, and its chapters.
[expat](https://libexpat.github.io) does the parsing, and only `epub/src/xml.cpp` uses expat directly.
`XmlParser` adds what a small device needs:

- It works in [steps](#steps) of bounded work.
- It uses a fixed amount of [memory](#memory), and [shortens tags](#long-tokens) that are too long for it.
- It can [repair](#repairs) the mistakes that books commonly make in a chapter.

## Steps

The parser reads a document from a `ByteSource`, `kChunkBytes` at each `Step()`, and never holds the whole document.
So it can parse a chapter while the ZIP reader inflates it.
It reports each start tag, end tag, piece of text, and entity that it did not expand to an `XmlHandler`.

Expat reads a document as *tokens*, such as a tag, a comment, or a declaration.
A step reports the content of its own piece of the document, which can include the end of one token that an earlier piece began.
To keep this bound, the parser turns off expat's *reparse deferral*.
With deferral, expat waits for twice as much input before it parses an unfinished token again, and one step could then report several pieces.
Without deferral, expat scans an unfinished token again at each step, but the parser's memory limits the length of that token.

The shortest start tag has three bytes, so one step can start more than 300 elements.
For a handler that does much work for each tag, two limits end a step earlier:

- `Begin()` accepts the number of tags that a step may report.
  The [importer](chapter-import.md) and the reader of the [table of contents](toc.md) set it.
- A handler can call `PauseAfterTag()`.
  The importer does so when it has done as much work on the styles of the step's elements as a step may do.

In both cases, the parser pauses expat at that tag, and the next step resumes expat on the rest of the same piece.
The handler receives the same calls with any limit, unless the document needs nearly all of the parser's memory.
Each time expat returns, it copies the names of the open elements into memory that it allocates, so pauses can change whether and where the parser runs out of memory.

## Batches

The X4's processor has a cache of 16 KB, which is less than the code of expat and of the importer together.
If the two alternated at every tag, each would push the other out of the cache.
So the importer lends the parser memory for a *batch* (`epub/xml_batch.h`).
The parser stores what expat finds in a step, and reports it to the handler when expat has finished.
The handler receives the same calls in the same order, each with the same `ByteOffset()`.
In a simulation of the X4's processor and cache, batches save up to about a fifth of an import's processor time.
They save the most in chapters with many tags.

The parser pauses expat when the batch may have too little room for the next token of a piece (`XmlBatch::MostTokenBytesFor()`).
Only a tag that is longer than the whole batch can then fail to fit, and the parser reports that tag directly.
The parser does not use batches for a document whose DOCTYPE declares a value for an attribute.
Expat adds such an attribute to each tag of its element that lacks it, so the length of a tag does not limit the size of its event.

If the handler calls `PauseAfterTag()` in the middle of a batch, the next step reports the rest of the batch and reads nothing.
A caller can also make a step end before it reports its batch, or between two events once a deadline has passed.

Batches also let a [second core](book-importer.md#parsing-chapter-text-on-the-second-core) parse a chapter.
`CaptureBatch()` stores the events of a step without calling the handler.
`XmlJobs` (`epub/xml_jobs.h`) runs it on the worker while the application passes the previous batch to the handler.
If the parser cannot store an event in the batch, `CaptureBatch()` returns `kReplay`, and the importer parses the chapter again without the worker.

## Memory

The caller provides one block of memory when it creates the parser.
Expat allocates from that block through a small heap (`core/region_heap.h`), and the parser does not use the general heap.
The small heap checks each pointer that expat frees or resizes, so a mistake in expat cannot make the small heap allocate memory outside the block.

A document needs more memory if it has longer tags, more different names, or more deeply nested elements.
If it needs more than the block, parsing ends with `kNoMemory`.
In practice, such a document has elements nested hundreds deep, or a name longer than the block.
Text can be any length.

After a document, `ScratchAfterDocument()` frees expat and lends the caller memory from the block until the next `Begin()`.
The [book importer](book-importer.md) reads the sizes of pictures in this memory when the book's paths fill the space that it usually uses.

## Long tokens

Expat must hold a whole tag, comment, or processing instruction before it reports it.
It keeps the unfinished token in a buffer that also needs room for the next piece of the document.
It doubles the buffer when the two do not fit, and holds both buffers while it copies.
It also copies the values of a tag's attributes into a second block, which grows in the same way.
A token can therefore need three times the size of its buffer, and one long `alt` text could end a chapter with `kNoMemory`.

So `XmlTokenLimiter` (`epub/xml_token_limit.h`) shortens long tokens before expat reads them.
The parser derives the limit from its memory (`XmlParser::MostTokenBytesFor()`): with the [budget](memory-budgets.md) of a device without PSRAM, a token can have almost 3 KB.

- A comment or a processing instruction loses its end.
  The handler never receives either of them.
- An attribute's value loses its end if it is longer than a third of the limit, so that a tag with a long value still has room for its other attributes.
- A tag that reaches the limit loses the attributes that follow.
  It remains an empty-element tag if it was one.

The limiter cuts a value between two characters, and never inside a reference such as `&amp;`.
The handler receives the same elements and the same text as it would without the limiter.
If a DOCTYPE declares a value for an attribute that the limiter dropped, the element gets that value.

The limiter does not shorten the names of elements and attributes, the declarations in a DOCTYPE, the XML declaration, or anything in a UTF-16 document.

## Entities

The parser does not expand entities, so a small document cannot expand into an enormous amount of text.

- The five entities of XML (`&amp;` and the others) and numeric references (`&#160;`) become text.
- An entity that the document does not declare, such as `&nbsp;`, goes to the handler by its name if the document names an external DTD, as XHTML with a `PUBLIC` DOCTYPE does.
  The handler can find the character with `HtmlEntity()` (`epub/html_entities.h`).
  In a document that names no DTD, XML makes this reference an error, which ends the document unless the parser [repairs](#repairs) it.
- A reference to an entity that the document declares arrives as text, exactly as the document wrote it (`&me;`).

The parser passes an attribute's value as a whole, so it cannot report the name of an entity inside it.
Where it would report the name in text, it drops the reference from the value without notice: `alt="caf&eacute;"` arrives as `caf`.

## Names and encodings

The parser passes names as the document writes them, with the prefix (`dc:title`).
It does not resolve namespaces, so it can read a book that uses a prefix without declaring it.
It reads UTF-8, UTF-16, ISO-8859-1, and US-ASCII, and passes everything as UTF-8.
Any other encoding ends the document with `kUnsupportedEncoding`.

## Untrusted documents

Parsing any sequence of bytes ends with a status.
If a document is not well-formed, the handler has received everything before the error, and the parser reports expat's error number and the line.

Expat keeps the names of elements and attributes in hash tables, and mixes a salt into each hash.
Someone who knows the salt can write a book whose names all collide, so that expat compares each name with every other.
On the desktop, such a document takes up to ten times as long to parse.
So the firmware sets a random salt at each start (`XmlParser::SetSalt()`).
The desktop programs and the tests keep a fixed salt, so that each run does the same work.

## Repairs

Books make the same mistakes in XHTML as web pages make in HTML.
A browser reads past them, but XML's rules end the chapter at the first one.
So the parser can repair a document before expat reads it (`XmlRepairs::kHtml`, `epub/xml_repair.h`).
The importer requests this when it reads a [chapter](chapter-import.md) or its head for the [style sheets](document-sheets.md).
For every other document, XML's rules apply.
An EPUB 3 package, for example, has text in `<meta>`, which the repairs would move.

`XmlRepairer` makes these repairs:

- **Elements**
  - An end tag that does not match the innermost open element closes the nearest open element with that name, and the elements inside it (`<b><i>x</b></i>`).
    The case of the letters may differ.
    If no open element has the name, the repairer drops the end tag.
  - The repairer closes the elements that are open at the document's end.
  - An element that HTML defines as empty, such as `<br>` or `<img>`, becomes an empty-element tag.
    The exception is an element whose own end tag follows, with at most a short run of white space in between.
  - XML allows only white space, comments, and processing instructions after the root element.
    If anything else follows, the repairer drops the rest of the document from there.
- **Attributes**
  - A value without quotation marks gets them.
    In `<img src=images/cover.png/>`, the first slash belongs to the path, and the last one closes the tag.
  - An attribute without a value (`nowrap`) gets an empty value.
  - Two attributes without white space between them get a space.
- **References and markup characters**
  - An HTML name such as `&nbsp;` becomes the character's number (`&#160;`), and a name that HTML does not define becomes text (`&amp;name;`).
    If the document's DOCTYPE names an external DTD or has an internal subset, the repairer leaves the name to the parser.
  - An `&` that begins no reference, or a name without its `;`, becomes text: `AT&T` becomes `AT&amp;T`.
  - A numeric reference without its `;` gets one.
    A number that XML does not allow (`&#0;`) becomes U+FFFD.
  - A `<` that begins no tag becomes `&lt;`, and the `>` of `]]>` in text becomes `&gt;`.
- **Characters and comments**
  - The repairer drops the control characters that XML forbids.
    In a UTF-8 document, bytes that are not UTF-8, and U+FFFE and U+FFFF, become U+FFFD.
  - Two dashes inside a comment get a space between them.
  - The repairer closes a comment, a CDATA section, or a processing instruction that is open at the document's end.

It does not repair an invalid name, an attribute that is written twice, a mistake in a DOCTYPE or an XML declaration, or anything in a UTF-16 document.
The parser ends the document at such a mistake.

A well-formed document passes byte for byte, with one exception.
If an element that HTML defines as empty has content (`<br>text</br>`), the repairer puts the content after the element, as a browser does.

`Repairs()` returns how many mistakes the parser repaired in the document.
`Line()` and `ByteOffset()` are positions in the document that expat reads, after the repairs and after the limiter shortened long tokens.

### The repairer's costs

The repairer uses `XmlRepairer::kMemoryBytes` of the parser's block.
This memory holds a piece of the document, the names of the open elements, and the bytes that the repairer cannot identify yet.
It keeps the names of a limited number of open elements (`kMostOpen`, `kNameBytes`, `kMostName`).
Inside elements that are nested deeper, it closes no element, and passes each end tag unchanged.

A step still reads at most one piece of the document, and gives expat at most one piece.
The repairer can hold back a few bytes at the end of a piece.
Expat's pieces then begin at different places than without repairs, so a chapter can take a step more or less.
On the desktop, repairs make parsing about a sixth slower.

## Expat

The repository does not contain expat.
CMake downloads the release that `third_party/expat/CMakeLists.txt` names, checks its hash, and compiles it with the settings in `third_party/expat/expat_config.h`, which are the same for the desktop and the device.
The settings leave out entity expansion, parameter entities, external DTDs, and namespaces.

## The tool and the tests

`bn-xml` runs the same code on the desktop:

```
./build/host/tools/xml/bn-xml events chapter.xhtml
./build/host/tools/xml/bn-xml book book.epub
./build/host/tools/xml/bn-xml book book.epub --memory 16384
```

- `events` prints what the parser finds in one file, one event per line.
- `book` parses every XML file in an EPUB.
  For each file, it prints the status, a checksum of the events (`epub/xml_digest.h`), the number of events, and the most memory that the parser used.
  The last line has the totals, including the number of bytes that the parser read.
  If the tool cannot open a file in the EPUB, it does not count the file as a document, and the last line reports it (`not opened: 1`).
  The firmware's [book check](book-check.md#the-desktop-tools-that-match-it) reports the same figures.
- `--memory` limits the parser's memory, as on a device.
  Without it, the parser has so much memory that it shortens only tokens longer than about a megabyte, and attribute values longer than a third of that.
- `--repair` repairs a document as the importer repairs a chapter.
  With `book`, it applies to the files whose names end in `.xhtml`, `.html`, or `.htm`.

Both commands report shortened tokens and repaired mistakes on standard error, and the last line of `book` also counts the shortened tokens (`tokens shortened: 1`).

The unit tests are `xml_test.cpp`, `xml_repair_test.cpp`, `xml_token_limit_test.cpp`, `xml_batch_test.cpp`, and `xml_jobs_test.cpp` in `tests/unit/epub/`.
They also parse one document with each bit flipped, cut off at every length, and with a byte inserted or removed at every position.
`tests/e2e/xml_tool.py` compares every event of `bn-xml` with Python's own expat, which is another version in another build.
