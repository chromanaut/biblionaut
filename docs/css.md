# Style sheets

`epub/css.h` parses CSS: a book's style sheets, the `<style>` elements of its documents, and the `style` attributes of their elements.
`CssReader` reads a sheet and reports its contents to a `CssHandler`.
It does not decide which rules apply to an element: the cascade does ([The rules table and the cascade](css-cascade.md)).

`CssReader` supports only a part of CSS.
It reports what it skips, so that a tool can show what a collection of books loses.

## Reading a sheet

`CssReader` reads a sheet from a `ByteSource`, at most 1 KB for each `Step()`, and never holds the whole sheet in memory.
It reports each item after reading it: the start of a rule, each of the rule's selectors, each declaration, the end of the rule, and each `@import`.

The object is less than 2 KB, and allocates nothing.
Its buffer holds the selector list or the declaration that `CssReader` is reading.
`CssReader` drops a selector list that is longer than `kMaxPrelude`, and a declaration that is longer than `kMaxDeclaration`.
[Limits](limits.md#style-sheets) lists these limits and those of a selector.

## Selectors

`CssReader` supports these selectors:

- **Names**: elements, classes, IDs, and `*`.
- **Combinators**: the descendant (`div p`), the child (`div > p`), and the next sibling (`h2 + p`).
- **Attribute tests**: `[hidden]`, and the six comparisons of CSS (`=`, `~=`, `|=`, `^=`, `$=`, and `*=`), with an optional `i` to ignore case.
- **`:first-child`**, with which many books remove the indent of a section's first paragraph.
- **`:link`**, as the attribute test `[href]`.
- **`::first-letter`**, for drop caps.
- **`::before` and `::after`**, for the quotation marks that they generate.

It drops a selector that contains anything else, such as another pseudo-class, `~`, or a namespace prefix on an element's name.
The other selectors of the rule stay valid.
If `CssReader` drops all of them, it also drops the rule.

`CssReader` reports each selector with its specificity, as CSS defines it.

### Prefixes of attributes

The XML parser reports an attribute's name with its prefix, and does not resolve namespaces.
So `CssReader` reports `epub|type` as `epub:type`, and a sheet matches a document only if both use the same prefix.
In practice they do, because books use the usual prefixes `epub` and `xml`.
`[*|type]` matches the name with any prefix, or without one.

### Links

`:link` without an element's name also matches an SVG `image` that names its picture with a plain `href`, which a browser does not treat as a link.
This rarely matters: most sheets write `a:link`, and most books write `xlink:href` in an `image`, which `[href]` does not match.

## Properties

`CssProperty` lists the properties, with the values that `CssReader` reports for each.
`CssReader` drops any other property, such as `color` or `word-spacing`, and any value that it does not support.

It expands the shorthands `margin`, `padding`, `font`, `list-style`, `border`, `border-top`, `border-bottom`, `border-style`, and `border-width`.
It treats each `page-break-*` property as the matching `break-*` property.

For some properties, it supports only some of the values:

- **Borders**: only the style and the width of the top and the bottom.
  `CssReader` ignores the left and the right, and the color.
  It accepts any word of letters as a color, without checking it against CSS's names.
- **`list-style`**: only the type of the marker.
  `CssReader` ignores the position and the image.
- **`font-variant-numeric`**: only whether the figures are old-style.
  `CssReader` reports any other valid value, such as `tabular-nums`, as `normal`.
- **`content`**: only quotation marks (`open-quote` and the other three keywords), `none`, and `normal`.
  An empty string counts as `none`.
  `CssReader` drops other text, and counters.
- **`quotes`**: only `none` and `auto`, and not a list of marks.
- **`white-space`**: only the single keywords, and not the two-part values of CSS Text 4 (`collapse wrap`) or browser-specific names (`-moz-pre-wrap`).
- **`text-transform`**: only the values that change the case.
  `CssReader` drops `full-width`, `full-size-kana`, and `math-auto`, and any value of several keywords.
- **`letter-spacing`**: not the percentages of CSS Text 4.
- **`opacity`**: 0 for a value of 0 or less, and 1 for any other, because only an opacity of 0 hides text ([Computed element styles](element-styles.md)).

`CssReader` reports `left` because `StyleStack` uses it to recognize [text that a book places far off the page](element-styles.md).

### Lengths

`CssReader` reports a length in thousandths of a pixel, an em, a rem, or a percent.
It converts the absolute units, such as points and inches, to pixels (12pt is 16px), and `ex` and `ch` to half an em.
It drops a length that depends on the size of the screen (`vh`, `vw`).

### Font families

For a `font-family`, `CssReader` reports the names as the sheet wrote them, and the [family class](css-families.md) of the value.

## At-rules

`CssReader` reads the rules in an `@media` block only if the block's media query is for a reading device.
Such a query is `all`, `screen`, or `not` with another device: some books use `not amzn-mobi`.
A query with a condition in parentheses, such as the width of the screen, never applies.
`CssReader` does not compare the screen's size, because nothing that the importer builds from a book may depend on the device.

The same test decides whether `CssReader` reports an `@import`.
The handler decides whether to read the imported sheet ([A document's style sheets](document-sheets.md)).

`CssReader` skips every other at-rule with its block, such as `@page`, `@supports`, and `@namespace`.
A handler can request the descriptors of `@font-face` rules (`OnFontFaceBegin()`), as the book viewer does to find [the fonts of a book](fonts.md#finding-a-books-fonts).

## Errors

No sequence of bytes stops `CssReader` before the end of the sheet.
It drops a declaration or a rule that it cannot parse, and continues after it, as CSS specifies.
In one case it is more lenient than CSS: an unclosed bracket ends at the next `{` or at the end of its rule.
In CSS, the bracket would consume the rest of the sheet.

## Style attributes

`ReadCssDeclarations()` reads the declarations of a `style` attribute, which is already in memory.
So a declaration there can have any length, unless a comment is inside or beside it.
The function joins the parts around the comment in a buffer of `kMaxDeclaration` bytes, and drops the declaration if it does not fit.

## Source files

These files in `epub/src/` implement `epub/css.h`:

| File | Contents |
|---|---|
| `css.cpp` | `CssReader`, which splits a sheet into rules and at-rules, and `CssMediaApplies()`, which tests a media query |
| `css_selectors.cpp` | the parser for selectors |
| `css_declarations.cpp` | the parser for declarations, including those of a `style` attribute |
| `css_families.cpp` | the parser for font family names, and their [classes](css-families.md) |
| `css_names.cpp` | the names of properties, keywords, and units that `bn-css` prints |

## Reading a sheet with bn-css

`bn-css` runs the same code on the desktop:

```
./build/host/tools/css/bn-css rules book.css
./build/host/tools/css/bn-css style 'margin: 1em 0; font-weight: 700 !important'
./build/host/tools/css/bn-css book book.epub --dropped
```

`rules` prints the contents of one sheet, one item to a line, and `style` prints the same for a `style` attribute.
For this sheet:

```
@import url("fonts.css");
body { margin: 0 5%; font-family: Georgia, "Times New Roman", serif }
h2 { text-align: center; page-break-before: always; margin: 2em 0 1em }
p { text-indent: 1.5em; margin: 0; widows: 2 }
h2 + p, p.first, p:first-child { text-indent: 0 }
section[epub|type~="dedication"] > p { text-align: center; font-style: italic }
p.first::first-letter { float: left; font-size: 3em; line-height: 1 }
@media amzn-mobi { p.first::first-letter { float: none } }
a:link { text-decoration: none; color: #036 }
```

It prints:

```
I fonts.css
{
S 0,0,1 body
D margin-top: 0px
D margin-right: 5%
D margin-bottom: 0px
D margin-left: 5%
D font-family: georgia, times new roman, serif
}
{
S 0,0,1 h2
D text-align: center
D break-before: always
D margin-top: 2em
D margin-right: 0px
D margin-bottom: 1em
D margin-left: 0px
}
{
S 0,0,1 p
D text-indent: 1.5em
D margin-top: 0px
D margin-right: 0px
D margin-bottom: 0px
D margin-left: 0px
X property: widows
}
{
S 0,0,2 h2 + p
S 0,1,1 p.first
S 0,1,1 p:first-child
D text-indent: 0px
}
{
S 0,1,2 section[epub:type~="dedication"] > p
D text-align: center
D font-style: italic
}
{
S 0,1,2 p.first ::first-letter
D float: left
D font-size: 3em
D line-height: 1
}
X media block: amzn-mobi
{
S 0,1,1 a[href]
D text-decoration: none
X property: color
}
```

`{` and `}` are the start and the end of a rule.
`S` is a selector after its specificity, `D` a declaration, `I` an import, and `X` an item that `CssReader` skipped, after its kind.

`book` reads every sheet in an EPUB, and prints a line for each.
The line has the result of the reading, the checksum of the lines that `rules` would print, and the numbers of rules, declarations, and skipped items.
With `--dropped`, it also prints each distinct item that `CssReader` skipped, and how many times.
For Standard Ebooks' *Flatland*, which is in `corpus/`:

```
ok dc96daf7     38     99     50 epub/css/core.css
ok b1313d47      9     27     18 epub/css/local.css
ok 4bbcc118     15     33     13 epub/css/se.css
css_families=0 css_families_keyword=0 css_families_name=0 css_families_unclassed=0 css_families_serif=0 css_families_sans=0 css_families_mono=0 css_families_script=0 css_families_other=0
css_sheets=3 css_failed=0 css_bytes=10955 css_rules=62 css_declarations=159 css_dropped=81
css_table_bytes=3192 css_table_names=56 css_table_nodes=31 css_table_rules=56 css_table_selectors=96 css_table_left_out=0 css_table_sheets_left_out=0
```

The `css_families` line counts the [family classes](css-families.md).
The last line describes one [table](css-cascade.md) with the rules of all the book's sheets.

`tools/check-books.py --css-report` adds up what `CssReader` skipped in a folder of books.
For `corpus/`, its report begins:

```
Style sheets: 1431 rules read, with 4113 declarations; 768 items skipped, in 28 books:
       460  in   28 books  property
       132  in   15 books  pseudo-class
        78  in   26 books  at-rule
        51  in   16 books  rule
        25  in   20 books  value
        19  in    9 books  media block
         2  in    1 books  sibling selector
         1  in    1 books  pseudo-element
  property, the 27 of 27 skipped most often:
          75  in   15 books  all
          58  in   19 books  color
          40  in   19 books  background-color
          35  in   21 books  background
```

Most of the pseudo-classes are the `:root` of the sheets from Standard Ebooks.

## Tests

```
./build/host/tests/epub_tests --gtest_filter='Css*'
ctest --preset host -R e2e.CssTool
```

The unit tests (`tests/unit/epub/css_test.cpp`) read sheets with every property and every kind of selector and error, in pieces of several sizes, and sheets with random damage.

`tests/e2e/css_tool.py` compares `bn-css` with a second CSS parser on generated sheets, some of them damaged, and `tools/check-books.py` compares the two on the sheets of real books.
Python's standard library has no CSS parser, so the tests have their own (`tests/e2e/reference/css.py`).
That parser shares no code with `CssReader`, and works differently: it reads the whole sheet at once, and removes the comments first.
The fuzz target `css` covers `CssReader` and `ReadCssDeclarations()` ([Fuzzing](fuzzing.md)).
