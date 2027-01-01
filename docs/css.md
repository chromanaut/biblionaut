# Style sheets

`epub/css.h` parses CSS: a book's style sheets, the `<style>` elements of its documents, and the `style` attributes of their elements.
Its parser, `CssReader`, parses a sheet and reports what the sheet contains.
It does not decide which rules apply to which element; the cascade does that ([The rules table and the cascade](css-cascade.md)).

- `CssReader` reads a sheet from a `ByteSource`, 1 KB at each `Step()`, and never holds the whole sheet in memory.
  It reports what it finds to a `CssHandler` as it finds it.
  For a rule, it reports the start, each selector, each declaration, and the end.
  It also reports each `@import`, and everything it skipped, with the kind of thing skipped.
- **Selectors**: `CssReader` handles type, class, and ID selectors, joined by the descendant combinator (`div p`), the child combinator (`div > p`), or the next-sibling combinator (`h2 + p`), and the universal selector `*`.
  It reads `:link` as a test that the element has an `href` attribute: `a:link` becomes `a[href]`, and `:link` alone becomes `[href]`.
  So `:link` without an element name also matches an SVG `image` that names its picture with a plain `href`, as SVG 2 allows, though a browser does not treat an image as a link.
  Style sheets almost always write `a:link`, and most books name an `image`'s picture with `xlink:href`, as SVG 1.1 requires, which `[href]` does not match.
  It reads `:first-child`, with which many books remove the indent of a section's first paragraph, and reports it as a condition of its part of the selector, which counts toward specificity as a class does.
  It reads `::first-letter`, for drop caps, and `::before` and `::after`, for the quotation marks that they generate.
  It drops a selector that contains anything else: any other pseudo-class or pseudo-element, `~`, or a namespace prefix on an element name.
  It keeps the rule's other selectors, and drops a rule that has no selectors left.
  `CssReader` reports each selector with its specificity as CSS defines it: its counts of IDs, of classes, and of element names.
- **Attribute selectors**: a part of a selector may test that an attribute is present (`[hidden]`), or compare its value with another in any of CSS's six ways (`=`, `~=`, `|=`, `^=`, `$=`, `*=`).
  The value may be quoted or an identifier, and an `i` after it makes the comparison case-insensitive.
  `CssReader` reports an attribute's name as a document writes it, in lowercase: `epub|type` in a sheet becomes `epub:type`, because the XML parser reports names with their prefixes and does not resolve namespaces.
  So a sheet and a document have to use the same prefix.
  In practice, a book's sheets use only the prefixes `epub` and `xml`, and its documents write `epub:type`, so the two agree.
  `[*|type]` matches the name with any prefix, or with none.
  Each attribute test counts toward specificity as a class does.
  A selector may contain up to 8 attribute tests.
  The selectors of real books contain fewer.
- **Properties**: `CssReader` handles `font-style`, `font-weight`, `font-variant`, `font-variant-numeric`, `font-family`, `font-size`, `line-height`, `text-align`, `text-indent`, `text-decoration`, `vertical-align`, the four sides of `margin` and of `padding`, `display`, `float`, `width`, `height`, `content`, `quotes`, `white-space`, `text-transform`, `letter-spacing`, `visibility`, `opacity`, `position`, `top`, `bottom`, and `left`.
  That last property lets the style stack recognize [text positioned far off the page](element-styles.md).
  It also handles page breaks (`break-before`, `break-after`, and `break-inside`), and treats each `page-break-*` property as the matching `break-*` property.
  It handles the list item marker (`list-style-type`): none, a disc, a circle, a square, decimal numbers with or without a leading zero on the first nine, or letters or Roman numerals in lowercase or uppercase.
  It handles the top and bottom borders (`border-top-style` and `border-bottom-style`, `border-top-width` and `border-bottom-width`), where the named widths are 1, 3, and 5 pixels.
  It expands the shorthands `margin`, `padding`, `font`, `list-style`, `border`, `border-top`, `border-bottom`, `border-style`, and `border-width` into those properties.
  In `list-style`, it keeps only `list-style-type`, and skips the marker's position and its image.
  It skips a border's color and its left and right sides.
  For `font-variant-numeric`, it reports only whether figures are old-style: `oldstyle-nums`, or `normal` for any other valid value (`lining-nums`, `tabular-nums`, `ordinal`, and the rest, with no two values of the same kind), because such a value does not request old-style figures.
  `font` and `font-variant` reset it to `normal`, as CSS specifies, because it is part of each.
  In `border`, it treats anything written like a color as the color: a hex value, a color function, or any word made of letters, which it does not look up.
  It handles `content` only for quotation marks: `open-quote`, `close-quote`, `no-open-quote`, `no-close-quote`, `none`, and `normal`.
  It reads an empty string as `none`, which generates nothing either, and drops any other value, such as a string with text in it or a counter.
  It handles `quotes` as `none` or `auto`, and drops a value that lists the marks.
  It handles the single keywords of `white-space` (`normal`, `nowrap`, `pre`, `pre-wrap`, `pre-line`, and `break-spaces`), and drops the two-part values of CSS Text 4 (`collapse wrap`) and a browser's own names (`-moz-pre-wrap`).
  It handles `text-transform` as `none`, `capitalize`, `uppercase`, or `lowercase`.
  It drops `full-width`, `full-size-kana`, and `math-auto`, which change the width or the form of characters rather than their case, and any value of more than one keyword.
  It handles `letter-spacing` as a length, which may be negative, or `normal`, and drops a percentage, which CSS Text 4 added.
  It handles `visibility` as `visible`, `hidden`, or `collapse`.
  It reports an `opacity` as 0 where the number or the percentage is 0 or less, and as 1 for any other, because only an opacity of zero hides text ([Computed element styles](element-styles.md)).
  It reads that number in scientific notation too, and looks only for a digit that is not zero, so no number is too small or too large for it.
  It does not handle `word-spacing`.
  It drops any other property, and any value that it does not understand.
  It reports `!important` to the handler with the declaration.
- **A `font-family`**: `CssReader` reports the value to the handler with its names as written and with the family class they map to: `serif`, `sans`, `mono`, `script`, or `other` ([Font family classes](css-families.md)).
- **Lengths**: `CssReader` reports a length as a number of thousandths in one of four units (pixels, ems, rems, and percent).
  It converts points, inches, and the other absolute units to pixels (12pt is 16px), and `ex` and `ch` to half an em.
  It does not read a length that depends on the screen (`vh`, `vw`).
- **`@media`**: `CssReader` reads the rules in a block if the block is for `all` or `screen`, or for "not" some other kind of device (`not amzn-mobi`, which some trade books use), and has no condition in parentheses.
  It skips a block for print, for one manufacturer's device, or for a screen of some size.
  It does not query the screen's size, because nothing built from a book may depend on the device that built it.
- **Other at-rules**: `CssReader` applies the same media test to an `@import`, and reports the import to the handler only if the test accepts it.
  It skips the rest, with their blocks: `@font-face`, `@page`, `@supports`, `@namespace`, `@charset`.
- **Errors** stop nothing.
  Whatever bytes a sheet contains, `CssReader` continues to its end, and drops any declaration or rule that it cannot parse, as CSS's own error-handling rules specify.
  In one case it is more lenient than those rules: an unclosed bracket ends with its rule, where by the rules it would consume the rest of the sheet.
  It drops a selector list longer than 1,024 bytes, or a declaration longer than 512.
  The selector lists and declarations of real books are shorter.
- **A `style` attribute**: `ReadCssDeclarations()` reads the declarations of one, which are already in memory.
  It removes comments as `CssReader` does in a sheet: anywhere except inside quotes and after a backslash.
  It joins the parts of a declaration that has a comment inside it in a buffer of 512 bytes, and drops the declaration if the parts do not fit.
  Any other declaration of an attribute may be of any length.
- **Memory**: `CssReader` holds about 2 KB inside the object, for the selectors or the declaration it is working on.
  It allocates nothing from the heap.
- **`CssReader` counts what it skips**, by kind, and reports it to the handler with its text, so that a tool can total what a collection of books loses to all of the above (below).

`bn-css` runs the same code on the desktop:

```
./build/host/tools/css/bn-css rules book.css
./build/host/tools/css/bn-css style 'margin: 1em 0; font-weight: 700 !important'
./build/host/tools/css/bn-css book book.epub --dropped
```

`rules` prints what `CssReader` finds in one sheet, one item to a line.
For this sheet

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

it prints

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

`{` and `}` mark the start and end of a rule, `S` a selector after its specificity, `D` a declaration, `I` an import, and `X` something that `CssReader` skipped, with its kind.
`style` prints the same for a `style` attribute.
`book` reads every sheet in an EPUB as it comes out of the ZIP file.
For each sheet it prints how reading ended, the checksum of what `rules` would print for it, its rules, the declarations in them, and how many things `CssReader` skipped.
With `--dropped`, it also prints each distinct thing that `CssReader` skipped and how many times.
Before the totals for the sheets, `book` prints a line for their `font-family` values and the family classes they map to ([Font family classes](css-families.md)).
For Standard Ebooks' *Flatland*, which is in `corpus/`, and which names no font:

```
ok dc96daf7     38     99     50 epub/css/core.css
ok b1313d47      9     27     18 epub/css/local.css
ok 4bbcc118     15     33     13 epub/css/se.css
css_families=0 css_families_keyword=0 css_families_name=0 css_families_unclassed=0 css_families_serif=0 css_families_sans=0 css_families_mono=0 css_families_script=0 css_families_other=0
css_sheets=3 css_failed=0 css_bytes=10955 css_rules=62 css_declarations=159 css_dropped=81
css_table_bytes=3192 css_table_names=56 css_table_nodes=31 css_table_rules=56 css_table_selectors=96 css_table_left_out=0 css_table_sheets_left_out=0
```

The last line shows how much memory one table of all those rules uses ([The rules table and the cascade](css-cascade.md)).

The unit tests check what `CssReader` reports for sheets written for them: sheets that cover every property and unit and every kind of selector and of error, the same sheet split into pieces of every size, and four hundred sheets damaged at random.
An end-to-end test (`tests/e2e/css_tool.py`) compares `bn-css` with a second parser reading the same sheets.
Python's standard library has no CSS parser, so the second parser is the tests' own (`tests/e2e/reference/css.py`), and works a different way: it reads the whole sheet at once and removes comments first.
Every line must agree, on sheets the test generates, on 600 of them damaged at random, and, through `tools/check-books.py`, on the sheets of real books.

**What books lose to `CssReader`.**
`tools/check-books.py --css-report` totals what `CssReader` skipped across a folder of books.
Over `corpus/` its report begins:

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

and continues by naming the pseudo-classes, at-rules, and media blocks.
`CssReader` skipped 51 rules in 16 books.
Of the 132 pseudo-classes it skipped, 108 were `:root` in Standard Ebooks sheets.
