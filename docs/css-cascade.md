# The rules table and the cascade

`epub/css_rules.h` stores the rules that the CSS reader reports, and computes the value that they set for each property of each element of a document.

- **`CssRules`** is the table of rules.
  A `CssReader` reports to it as its handler, one sheet at a time, and the table keeps every sheet of a book in one block of memory that the caller provides.
  It stores each name once, a selector in about 12 bytes and a declaration in about 4.
  For a `font-family` list it stores a one-byte class and an optional four-byte name key ([Font family classes](css-families.md)).
  When a rule sets a property more than once, the table keeps only the declaration that would win.
  It keeps `content` only from a rule that has a `::before` or an `::after` selector, the only rules from which the cascade reads it.
  It keeps a rule's other declarations only if the rule has a selector for an element or its first letter.
  If a rule does not fit, the table drops the whole rule and counts it, and keeps the rules before it unchanged.
  It does not count a rule of which its caller reports no selector, because nothing could use it.
  Where a book's rules do not all fit, the importer reports only the selectors that the chapter can match ([A document's style sheets](document-sheets.md#more-rules-than-the-table-has-room-for)).
- **`CssCascade`** walks a document alongside its parser.
  Its caller calls `Open()` as each element opens and `Close()` as it closes, and the cascade fills in a `CssStyle`: for each property that some rule sets, the winning value.
  It fills in a second `CssStyle` the same way for the element's first letter (`p::first-letter`).
  From the rules for the element's `::before` and `::after`, it reads only `content`.
  It returns what each of the two generates in the element's own `CssStyle`, as two properties that no sheet can declare (`kBeforeContent` and `kAfterContent`).
  An element's own `style` attribute has no `::before` or `::after`, so the cascade ignores `content` there.
  The cascade picks the winner by CSS's own order: an `!important` declaration first, then the element's own `style` attribute over any rule, then the selector with the higher specificity, then the later sheet, then the declaration written later.
- **A document receives the sheets it references and no others**, in the order it references them.
  The table marks every rule with its sheet, and a cascade skips the rules of every sheet that its caller did not pass it.
  `DocumentSheets` finds which sheets a document references ([A document's style sheets](document-sheets.md)).
- **A document's own rules**: `DocumentSheets` adds a document's own rules (from its `<style>` elements) to the table after the book's rules, and removes them when it begins the next document.
  `Here()` returns the table's current position, and `BackTo()` discards everything added since that position.
- **The cascade keeps none of the document** except a few bytes for each open element.
  A selector can test anything about an element's ancestors and about the elements before it (`hgroup > h2 + p + p`, `tr + tr td`).
  Each distinct condition that selectors test on an ancestor or on an earlier sibling is a *node*.
  The table holds at most 255 nodes (`kMaxNodes`).
  If a rule would need more, the table drops the whole rule and counts it (`LeftOutForNodes()`).
  For each open element the cascade keeps two bits for each node: one set of bits records which nodes the element matches, and the other records which nodes the last element to close inside it matched.
  The node for `h2 + p` means "a `p` after an element that matches the node `h2`", so remembering one element is enough for a chain of `+` combinators of any length.
  For a book with no such selectors, the cascade keeps nothing at all.
  For `:first-child` it keeps one flag for the whole document: an element is the first in its parent if the last thing to happen before it opened was that its parent opened.
  In the documents of `corpus/` that the report below covers, it keeps at most 14 bytes for each open element.
  If an element is nested deeper than the memory allows, the cascade still applies to it the rules that test nothing about the elements around it.
- **The cascade returns values as the sheets wrote them.**
  It returns `inherit`, an em length, and `larger` unchanged.
  After the cascade, `StyleStack` computes inheritance from the parent element and the computed values that those values resolve to ([Computed element styles](element-styles.md)).
  The one exception is a `font-family` list, which the cascade returns as a family class and an optional name key.
  In the document below, the sheet sets the `font-family` of `body` to `Georgia, "Times New Roman", serif`, and the cascade returns `font-family: serif`.
- **The work is bounded.**
  The table finds a name by binary search.
  The cascade tests an element only against the selectors indexed under the element's id, its classes, or its name, and against the selectors indexed under none of those.
  A rule can ask for a long value in an attribute (`[title*="..."]`), and the bytes that such a test reads and compares count as work.
  The cascade finds a value inside another with a search that compares each byte of the attribute at most 6 times, however long the value is that it looks for (`core/text_search.h`).
  So a value that nearly matches at every place of an attribute costs no more, in proportion to the attribute's length, than one that matches nowhere.
  `CssCascade::MostWorkFor()` returns the most work that one element can cost, given the table's size, the element's number of attributes, the length of its name and attributes, and the number of elements open.
  The tests and the fuzz target check every element against that bound.
  In the documents of `corpus/` that the report below covers, the most expensive element costs 810 units of work, most of them bytes read or compared.
- **The tests of one element's attributes have a limit of their own**: 1,000,000 units of work (`kMostTestWork`).
  Nothing divides the work of one element between two steps of the importer, and in a book made to be slow, hundreds of rules can each search a dozen long attributes of one element.
  Once the tests have done that much work, no further test of an attribute passes for that element, so a rule that still needs one does not apply to it.
  Rules that test no attribute apply as before, and so does the element's own `style` attribute.
  The cascade counts the element (`TooManyTests()`), and the importer adds it to what was left out of the chapter.
  The cascade tests the element against the selectors that could style it before it tests what the element is to the elements inside it and after it.
  So the rules that apply to the element itself depend only on the element, the table, and the document's sheets, and not on how deeply it is nested.
  With the memory that an X4 gives an import, the costliest element that we could construct costs 1.12 million units (counted on the desktop).
  A comparison that ignores case is 18 instructions in the firmware's code, and reading a byte is two.
  If every unit were such a comparison, that element would be 20 million instructions, which an X4 executes in 0.13 seconds at one instruction a cycle (calculated).
  Even at four cycles an instruction it would need only half a second, and the watchdog stops the firmware after five.

`bn-css cascade` runs the cascade on a document with the sheets that apply to it:

```
./build/host/tools/css/bn-css cascade chapter.xhtml book.css
./build/host/tools/css/bn-css cascade --in book.epub OEBPS/chapter.xhtml OEBPS/book.css
```

The example below uses the sheet from [Style sheets](css.md) and this document:

```
<html xmlns="http://www.w3.org/1999/xhtml" xmlns:epub="http://www.idpf.org/2007/ops">
<body>
<section epub:type="dedication"><p>For A.</p></section>
<h2>One</h2>
<p>It began.</p>
<p class="first" style="margin-top: 1em">And went <i>on</i>.</p>
</body>
</html>
```

The tool prints a line when each element opens (`<`) and when it closes (`>`).
After each `<` line it prints the value that the cascade sets for each property of the element (`P`), the `content` of its `::before` (`B`) and of its `::after` (`A`), and the values for its first letter (`F`).
This is the output from the heading on:

```
< h2
P text-align: center
P margin-top: 2em
P margin-right: 0px
P margin-bottom: 1em
P margin-left: 0px
P break-before: always
>
< p
P text-indent: 0px
P margin-top: 0px
P margin-right: 0px
P margin-bottom: 0px
P margin-left: 0px
>
< p
P text-indent: 0px
P margin-top: 1em
P margin-right: 0px
P margin-bottom: 0px
P margin-left: 0px
F font-size: 3em
F line-height: 1
F float: left
< i
>
>
```

The first paragraph has no indent because it follows the heading (`h2 + p`).
The second paragraph has no indent because of its class, and its top margin comes from its own `style` attribute.
With `--sum`, the tool prints a single line instead: the checksum of those lines, and figures for what the table and the cascade used.

```
cascade 81d62929 elements=8 lines=47 table_bytes=334 nodes=2 level_bytes=2 left_out=0 too_deep=0 too_many_classes=0 too_many_tests=0 most_work=73
```

**How much memory.**
`bn-css book` puts every sheet of a book into one table and reports how much memory the table uses.
`tools/check-books.py --css-report` summarizes those figures over a folder of books.
For `corpus/`:

```
A table of all a book's rules, in the 28 books with style sheets:
  bytes: 2191 at the median, 4516 for nine in ten, 4939 at the most
  rules kept: 44 at the median, 96 for nine in ten, 106 at the most
  nodes: 7 at the median, 42 for nine in ten, 54 at the most
  books whose table is over 8 KB, 12 KB, 16 KB, 20 KB and 24 KB: 0, 0, 0, 0, 0
  rules left out of a table of 64 KB: 0
  bytes stored for each open element, in the documents that the script compared: 2 at the median, 10 for nine in ten, 14 at the most
  the most work for one element: 137 at the median, 311 for nine in ten, 810 at the most
```

**How it is tested.**
The unit tests pass the cascade sheets and documents written to exercise each case it must handle.
They also run a second implementation of the same rules (`tests/support/css_reference.h`), which keeps the whole document as a tree and tries every selector on every element.
The two implementations must agree on every element of four hundred random sets of sheets and twelve hundred random documents, and some of those runs cut the cascade's memory to a few bytes.
For each of those documents, a table that holds only the selectors that the document's names may match must agree with the reference implementation too, which has every rule.
The reference implementation makes every test of an element's attributes, so the tests do not compare the two from the first element that has more tests than the cascade makes.
The search is tested by itself against the standard library's, on every short text of two and of three letters and on long texts that repeat themselves (`tests/unit/core/text_search_test.cpp`).
`e2e.CssCascade` compares `bn-css cascade` with a third implementation, in Python (`tests/e2e/reference/css_cascade.py`).
That implementation reads its rules with the second CSS parser, the Python one in `tests/e2e/reference/css.py`, so that no part of the path from a sheet's bytes to an element's style is checked only against itself.
`tools/check-books.py` makes the same comparison on real books with `bn-css document`, which finds each document's sheets by itself.
It checks the first few documents of each book, and passes the Python cascade the sheets that the Python implementation in `tests/e2e/reference/sheets.py` finds ([A document's style sheets](document-sheets.md)).
