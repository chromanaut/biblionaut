# The rules table and the cascade

Two classes in `epub/css_rules.h` determine which declarations of a book's style sheets apply to each element of a document:

- **`CssRules`** is a table of the rules that the [CSS reader](css.md) reports, from all of a book's sheets.
- **`CssCascade`** walks a document alongside its parser.
  Its caller calls `Open()` when an element begins, and `Close()` when the element ends.
  `Open()` finds the rules that match the element, and returns the value that wins for each property.

Neither class allocates memory.
The caller provides one block for the table and another for the cascade's record of the open elements.

The cascade returns each value as the CSS reader reported it, such as `inherit`, `1.5em`, or `larger`, and computes nothing from it.
[`StyleStack`](element-styles.md) then computes the inherited values, and resolves the lengths and sizes.
For a `font-family` list, the cascade returns only the [family class](css-families.md) and an optional key for the first name.
For example, the class of `Georgia, "Times New Roman", serif` is `serif`.

## The table

`CssRules` stores each name once.
A selector needs about 12 bytes besides its names, and a declaration about 4.
If a rule sets a property more than once, the table keeps only the declaration that would win.

If a rule does not fit, the table leaves out the whole rule and counts it.
If the rules of a book do not all fit, the importer stores only the rules that the chapter can use ([More rules than the table has room for](document-sheets.md#more-rules-than-the-table-has-room-for)).

A document receives only the sheets that it references, but the table holds the sheets of every document read so far.
The table therefore records the sheet of each rule, and the cascade skips the rules of any sheet that its caller did not list in `Begin()`.
[`DocumentSheets`](document-sheets.md) makes that list.
It also adds the rules of a document's own `<style>` elements, and removes them before the next document.
For this, `Here()` returns the current end of the table, and `BackTo()` discards everything added after it.

## The precedence of declarations

The cascade follows the order that CSS defines.
If two declarations set the same property, the first of these rules that distinguishes them decides:

1. An `!important` declaration wins over a normal declaration.
2. The element's own `style` attribute wins over any rule.
3. The selector with the higher specificity wins.
4. The later sheet in the document's list wins.
5. The later declaration in the sheet wins.

`Open()` fills in two `CssStyle`s: one for the element, and one for its first letter (`p::first-letter`).
From the rules for `::before` and `::after`, the cascade reads only `content`.
It returns the two values in the element's `CssStyle`, as the properties `kBeforeContent` and `kAfterContent`, which no sheet can declare.

## Conditions on other elements

A selector can test the ancestors of an element and the elements before it.
Examples are `hgroup > h2 + p + p` and `tr + tr td`.
The cascade tests such a selector without storing the document.

Each distinct condition on an ancestor or an earlier sibling is a *node*.
For example, `h2 + p + p` has the node `h2`, and the node "a `p` directly after an element that matches the node `h2`".
For each open element, the cascade keeps two sets of bits, with a bit for each node in the table:

- the nodes that the element itself matches;
- the nodes that its most recently closed child matches.

The second set describes only one sibling, but that is enough for a chain of `+` of any length, because a node includes the condition on the element before it.
If no rule of the book has such a condition, the cascade stores nothing for an open element.

`:first-child` needs only one flag for the whole document.
An element is the first child if no element has closed since its parent opened.

The table holds at most `kMaxNodes` nodes, because it stores a node's number in one byte.
It leaves out a rule that would need more nodes, and counts the rule in `LeftOutForNodes()`.

If elements are nested so deeply that the cascade has no memory for an element's parent, it applies only the rules that have no such condition.
`TooDeep()` counts the elements for which the cascade has no memory.

## The bound on the work

The importer cannot pause while the cascade works on an element, so the work for one element has a bound that no book can exceed.

The table finds a name by binary search.
It indexes each selector under one name: its id, else its first class, else its element name.
The cascade tests an element only against the selectors under the element's id, its classes, and its name, and against the selectors that have none of these.
`CssCascade::MostWorkFor()` returns the most work that one element can cost, counted in units such as a selector tested or a byte compared.

Tests of attributes cost the most.
A selector such as `[title*="..."]` searches the whole value of an attribute.
A malicious book can test one element with a dozen long attributes against hundreds of such selectors.
Two limits apply:

- The search compares each byte of the value a fixed number of times at most, however long the text that it looks for (`core/text_search.h`).
- All tests of one element's attributes together have a budget, `kMostTestWork`.
  When the budget is spent, every further test of an attribute fails for that element, so the rules with those tests do not apply.
  The other rules and the `style` attribute apply as usual.
  `TooManyTests()` counts the element, and the importer adds it to what it left out of the chapter.

The budget keeps the costliest element far below the five seconds after which the watchdog stops the firmware.
An X4 would need about half a second for that element, even at four cycles an instruction (calculated).

The cascade tests the selectors before the nodes.
So the depth of an element does not change which rules fit in the budget.

## Running the cascade

`bn-css cascade` runs the cascade on a document, with the sheets that follow it on the command line:

```
./build/host/tools/css/bn-css cascade chapter.xhtml book.css
./build/host/tools/css/bn-css cascade --in book.epub OEBPS/chapter.xhtml OEBPS/book.css
```

This example uses the sheet from [Style sheets](css.md) and this document:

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

The tool prints a line when an element opens (`<`) and when it closes (`>`).
Between them it prints the value of each property of the element (`P`), the `content` of its `::before` (`B`) and `::after` (`A`), and the values for its first letter (`F`).
This is the output for the two paragraphs after the heading:

```
< p
P text-indent: 0px
P margin-top: 0px
...
>
< p
P text-indent: 0px
P margin-top: 1em
...
F font-size: 3em
F line-height: 1
F float: left
< i
>
>
```

The first paragraph has no indent because it follows the heading (`h2 + p`).
The second has none because of its class, and its top margin comes from its `style` attribute.

With `--sum`, the tool prints one line instead, with the checksum of those lines and the figures for the table and the cascade:

```
cascade 81d62929 elements=8 lines=47 table_bytes=334 nodes=2 level_bytes=2 left_out=0 too_deep=0 too_many_classes=0 too_many_tests=0 most_work=73
```

`bn-css document` does the same with the sheets that it finds for the document itself ([A document's style sheets](document-sheets.md#running-the-search)).
`tools/check-books.py --css-report` summarizes how much memory and work the books in a folder need.

## Tests

```
./build/host/tests/epub_tests --gtest_filter='CssRules.*:CssCascade.*'
ctest --preset host -R e2e.CssCascade
```

Two other implementations check the cascade:

- `tests/support/css_reference.h` keeps the whole document as a tree, and tries every selector on every element.
  The unit tests and the fuzz target compare it with the cascade on random sheets and documents.
- `tests/e2e/reference/css_cascade.py` is written in Python, and reads the sheets with a second CSS parser.
  `e2e.CssCascade` compares it with `bn-css cascade`, and `tools/check-books.py` compares it with `bn-css document` on real books.
