# Computed element styles

The [cascade](css-cascade.md) returns only what a book's style sheets declare for an element.
It returns `1.5em`, `larger`, and `inherit` unchanged, and most properties of most elements have no declaration at all.

`StyleStack` (`epub/style_stack.h`) computes the element's complete style.
It walks a document alongside the cascade, and as each element opens, it combines:

- the values that the element inherits from its parent;
- the defaults for the element's type, such as a large bold `h1`, which come from HTML's user-agent style sheet (`kKinds` in `epub/src/style_stack.cpp`);
- the declarations of the book, and attributes such as `align`, `type`, `dir`, and `lang`.

[`DocumentBlocks`](document-blocks.md) then turns the styles into blocks of text, and the [importer](chapter-import.md) writes them into the book's bundle.

## Values

The stored styles must not depend on the reader's settings, because the importer writes them once.
So the stack resolves sizes and lengths to amounts that the pager can scale later:

- **A font size** is in thousandths of the reader's text size.
  A CSS pixel is a sixteenth of the reader's text size, and `medium` is the reader's text size.
- **A length** (`StyleLength`) is the sum of three amounts: a fraction of the reader's text size, a number of pixels, and a percentage of the page's text width.
  The sum makes it possible to add the margins of nested elements that use different units.

Most values also record whether the book declared them, or the element's type supplied them.
The reader's settings can therefore override the book's styles without another import.

## How the stack applies CSS

The stack follows CSS, except for the differences [below](#differences-from-a-browser).
These rules are easy to miss:

- **`inherit` and `initial`.**
  For a property that CSS does not inherit, such as a margin, the stack ignores `inherit` and counts it, because it does not store such values for the parent.
  `initial` sets the initial value that CSS defines for the property.
- **Font sizes.**
  An em or a percentage is relative to the parent's size, even for an element whose type has its own size, such as an `h1`.
  `smaller` and `larger` scale by a factor of 1.2.
- **Bold** is a `font-weight` of 600 or more, or `bolder`.
- **Underline and line-through** accumulate, and no descendant can remove a line that an ancestor draws.
- **`vertical-align`** counts only on an inline element, and sets whether its text is raised or lowered.
  For `baseline`, `middle`, and a length of zero, the text stays where the parent's text is, because CSS aligns an element with the baseline of its parent.
  So a link in a `sup` stays raised.
- **`position: relative`** on an inline element moves its text one step up or down, as `top` or `bottom` requires.
  The normalize.css sheet, which some books include, raises a `sup` this way, after it sets `vertical-align: baseline`.
  The stack treats a percentage as `auto`, as a browser does in a block whose content sets its height.
- **Figures** are old-style if the book declares `font-variant-numeric: oldstyle-nums`.
- **Letter spacing** is inherited as an amount, so an em is relative to the size of the element that declares it, and not to the sizes of its descendants.
  The [face setting](face-setting.md#letter-spacing) limits what a page shows.
- **Language** comes from the nearest element that declares one, and `xml:lang` takes precedence over `lang`.
- **Alignment of a header cell.**
  HTML centers a `th` only if the alignment that it inherits is unset or `start`.
- **First-line indent** is inherited, but not by a `table`.
- **White space.**
  `pre`, `pre-wrap`, and `break-spaces` keep white space as written.
  `pre-line` keeps only the line ends.
  `normal` and `nowrap` collapse white space, and the stack counts `nowrap`, because lines on a page always wrap.
- **List markers.**
  The `type` attribute overrides the default marker, and `list-style-type` overrides both.
  The default bullet of a `ul` depends on how deeply it is nested in other lists.
- **Borders.**
  The stack reports only whether a visible line runs along the top or the bottom of an element.
  An `hr` has both lines until the book removes them, and then the `hr` is only blank space.
- **Page breaks.**
  `avoid` becomes "keep with the previous element", "keep with the next element", or "keep together".
  `DocumentBlocks` works out which blocks must then be on one page.
- **A first letter** (`p::first-letter`) has its own text style.
  A rule that floats the letter specifies a drop cap, a large letter beside the first lines of a paragraph.
  The importer ignores a `text-transform` for the first letter, and uses the element's.

## Quotation marks

A `q` generates an open quote before its content and a close quote after it.
The `content` of a book's `::before` and `::after` rules can change that for a `q`, or generate quotes for any other element.
`quotes: none` hides the marks of an element and its descendants, until `quotes: auto` shows them again.

The stack only reports which quotes an element generates.
The importer counts how deeply quotations are nested, and chooses the marks for the language ([Quotation marks](chapter-import.md#quotation-marks)).

`content: none` or an empty string generates nothing.
The [CSS reader](css.md) drops every `content` that would generate anything except quotation marks.
So if a book declares the marks as a string (`q::before { content: "\00AB" }`), the page shows the marks of the language instead.

## Hidden elements

An element that is not displayed (`StyleDisplay::kNone`) and its descendants leave nothing on the page.
The stack hides an element this way in these cases:

- The book declares `display: none`, or the element has the `hidden` attribute.
- HTML does not display the element's type, such as `head` and `script`.
- The element is mathematics (`math`) or a ruby annotation (`rt`), which Biblionaut cannot show.
  The stack counts these.
  The base text of a `ruby` stays.
- The element has `position: absolute` and a `left` of -100 em, -100 rem, or -2,048 pixels, or a larger negative offset.
  Some books hide fallback text this way, such as a title that an illustration also shows.

Other properties hide only text and pictures.
The element still ends lines, has its margins, and counts as an item of its list.
If its pictures are hidden, the stack also reports no line along its borders.

| Declaration | Hides | Can a descendant show its content? |
|---|---|---|
| `visibility: hidden` or `collapse` | text and pictures | yes, with `visibility: visible` |
| `opacity: 0` | text and pictures | no |
| `font-size: 0` | text | yes, with a size that is not relative to the parent's |

Any opacity above zero shows the content in full.
An element whose text is hidden this way generates no quotation marks, but its quotes still count toward the nesting of quotations.

### Unsupported ways to hide text

A book can hide text in ways that the stack does not recognize, and the page then shows the text:

- text in the color of the page, or in a transparent color;
- `clip`, `clip-path`, `transform`, and `content-visibility`;
- a box without height or width that has `overflow: hidden`;
- a large negative `text-indent`, or an offset other than the `left` above;
- the content of a closed `details` or `dialog`.

`aria-hidden` hides nothing, as in a browser.
Text with an opacity of zero stays hidden even if an animation or a script would show it, because Biblionaut runs neither.

## Differences from a browser

- **Page margins.**
  The stack ignores the margins and the padding that the book sets for `html` and `body`, and counts them, because the reader sets the page's margins.
  It gives `body` no default margin either.
- **Links** have an underline only if the book declares it.
- **Headings** stay on one page with the next element.
- **Line height** in em or as a percentage stays a multiple of the font size for descendants, as a plain number does.
  A browser computes the length once, and the descendants inherit that length.
- **Raised and lowered text** has only one distance.
  A `vertical-align` of one pixel raises text as far as `super` does.
- **Hidden text and pictures** take no space.
  A browser leaves their space empty for `visibility` and `opacity`.
- **The options of a `select`** are blocks, as in a list box, because a page cannot open a drop-down list.

## Memory and limits

The caller provides the memory: `kLanguagesBytes` for the language tags of the document, and `kLevelBytes` for each open element.

An element that is nested deeper than the memory allows inherits from the deepest stored element.
It generates no quotes, because the stack could not remember the close quote until the element ends.

`kMaxLanguages` limits how many languages a document can use, and `kMaxLanguageBytes` the length of a tag.
An element whose language does not fit inherits its parent's language.

`StyleStack` counts everything that it does not apply as written (`StyleLeftOut`).
One call examines each attribute and each stored language at most once, which bounds its work (`MostWorkFor()`).

## Printing the styles

`bn-css cascade --styles` and `bn-css document --styles` print the computed style of each element:

```
./build/host/tools/css/bn-css cascade --styles chapter.xhtml book.css
```

This is part of the output for the style sheet in [Style sheets](css.md) and the document in [The rules table and the cascade](css-cascade.md#running-the-cascade):

```
< h2
C display: block
C size: 1500
C text: bold
C family: serif book
C align: center book
C margin-top: 3em book
...
C break-before
C keep-with-next
>
...
< p
C display: block
C family: serif book
C indent: 0 book
C margin-top: 1em book
...
F first-letter: floated
F size: 3000 book
F family: serif book
```

The tool prints a `C` line for each value that differs from the style of an element that has no parent, declarations, or defaults.
`book` follows each value that the book declared.
`F` lines describe the first letter.
The heading's `margin-top: 2em` becomes 3 em, because lengths are relative to the reader's text size, and an `h2` is 1.5 times as large.

With `--sum`, the tool prints one line, with a checksum of those lines and the counts of what the stack did not apply:

```
styles d122330c elements=8 lines=62 table_bytes=334 nodes=2 level_bytes=2 left_out=0 too_deep=0 too_many_classes=0 too_many_tests=0 most_work=73 languages=0 styles_too_deep=0 page_margins=2 inherits_of_own=0 languages_left_out=0 not_shown=0 nowraps_wrapped=0
```

`tools/check-books.py --css-report` adds up those counts for the books in a folder.

## Tests

```
./build/host/tests/epub_tests --gtest_filter='StyleStack.*'
ctest --preset host -R e2e.Styles
```

The unit tests check each rule on a few elements.
`e2e.Styles` compares the tool with a second implementation in Python (`tests/e2e/reference/styles.py`), which keeps the whole document as a tree and has its own list of HTML's defaults.
`tools/check-books.py` makes the same comparison on [real books](real-books.md).
The fuzz target `css_rules` also runs a `StyleStack` on every document ([Fuzzing](fuzzing.md)).
