# Computed element styles

The cascade reports what a book's rules declare for an element, exactly as the style sheets wrote it: `1.5em`, `larger`, `inherit`, and nothing at all for most properties of most elements ([The rules table and the cascade](css-cascade.md)).
`epub/style_stack.h` computes the rest.
A `StyleStack` walks a document alongside the cascade and, as each element opens, reports that element's computed style:

- **what the element inherits from its parent**: the size of its text and how the text is styled, its language, how its lines are aligned and spaced, how far its first line is indented, what becomes of its white space, and the marker before the items of a list;
- **what HTML's user-agent style sheet sets for its element type**: an `h1` is large and bold, a `blockquote` is indented on both sides, `i` is italic, a `pre` preserves its white space;
- **the book's values resolved to amounts**: a font size as thousandths of the reader's own text size, and a length as the sum of three amounts, so that lengths in different units can be added together.
  The three amounts are a fraction of the reader's text size (in 64ths), a number of pixels (in 8ths), and a fraction of the page's text width (in 64ths of a percent).

Each value carries a flag that records whether the book declared it or the element type supplied it, so that the reader's own settings can override the book's styles without reading the book again.
`DocumentBlocks` walks a document alongside the stack and turns these computed styles into blocks of text ([A document's blocks](document-blocks.md)).
It decides which elements' text goes into which paragraph, and the space between one paragraph and the next.

**The rules the stack follows.**

- **Block, inline, or `display: none`.**
  The book's `display` decides when its value is `block`, `inline`, `list-item`, or `none`.
  Otherwise the element type decides, as HTML's user-agent style sheet lists it.
  `inline-block` changes nothing, and `initial` means inline, which is the property's initial value.
  The stack also hides an absolutely positioned element whose `left` offset is at or beyond 100 em, 100 rem, or 2,048 CSS pixels to the left.
  Some books put fallback text there so it does not repeat the title and author in an illustration.
  Smaller offsets, percentages, and relative positioning do not trigger this rule.
  An element with the `hidden` attribute is `display: none`, and so is everything inside an element that is `display: none`.
  `head`, `script`, `style`, and similar elements that HTML does not display are `display: none` too.
  Mathematics (`math`) and ruby annotations (`rt`) are `display: none` as well, because a page of text cannot show them, and the stack counts each one.
  The stack keeps the base text of a `ruby`.
  The options of a `select` (`option`) and their groups (`optgroup`) are blocks, so each option is on a line of its own, as a list box shows them: a page cannot open the drop-down list that a browser shows by default.
  The stack treats a drawing embedded in a document (`svg`) as it treats any other element, because the pictures inside a drawing are shown; `DocumentBlocks` leaves out the rest of the drawing ([A document's blocks](document-blocks.md)).
- **Text and pictures that a book hides in other ways.**
  The element stays in the document, where it still ends lines, has its margins, takes its number in a list, and has its place in a table, and `DocumentBlocks` leaves out the text and the pictures in it ([A document's blocks](document-blocks.md)).
  - `visibility: hidden` and `collapse` hide the text and the pictures of the element and of everything inside it, up to an element that declares `visible`, which shows its own again.
  - `opacity: 0` hides those of the element and of everything inside it, and nothing inside can show them again.
    Any larger opacity shows them, however faint a browser would draw them.
  - A font size of zero hides text, and no picture.
    An em, a percentage, `smaller`, and `larger` inside it are zero too, and an element with a size in other units, or a named one, shows its text.

  A hidden element generates no quotation mark, though its quotes still count toward how deeply quotations are nested, and the stack reports no line along the top or the bottom of one that shows no picture.
- **Font sizes.**
  An em and a percentage are relative to the parent's font size, a rem to the font size of the document's root element, and a pixel is a sixteenth of the reader's text size.
  `smaller` and `larger` scale by a factor of 1.2.
  The named sizes are CSS's, with `medium` equal to the reader's text size: `small` is 813 thousandths, and `x-large` is 1,500.
  The user-agent sizes of a heading and of `small`, `big`, `sup`, and `sub` are relative to the parent's font size, and so is a size that the book declares for such an element.
- **Text styles.**
  Bold is a weight of 600 or more, or `bolder`.
  Underline and line-through accumulate through the elements that contain a piece of text, and no descendant can remove a line that an ancestor draws.
  Figures are old-style where the book declares `font-variant-numeric: oldstyle-nums`, as Standard Ebooks does on a book's `body`.
  Descendants inherit old-style figures until another declaration overrides them.
  `font` and `font-variant` override them, as in CSS.
  `vertical-align` on an inline element raises or lowers its text: `super`, `top`, `text-top`, or a positive length raise it, and `sub`, `bottom`, `text-bottom`, or a negative length lower it.
  Any other value, such as `baseline`, `middle`, or a length of zero, leaves the text where the text around the element is: CSS aligns an element with the baseline of its parent, not of the line, so a link in a `sup` stays raised.
  `position: relative` on an inline element then moves its text a step, as its `top` says, or its `bottom` where `top` is `auto`: up raises text that is not lowered, and brings lowered text back to the baseline, and down does the reverse.
  That is how normalize.css, which some books include, raises a `sup` and lowers a `sub`: it sets their `vertical-align` to `baseline` and moves them with `top` and `bottom`.
  A percentage of `top` or `bottom` counts as `auto`, as in a browser, because it is of the height of the block that holds the line, which the block's content decides.
  So with `top: 10%; bottom: 1em`, `bottom` moves the text up.
  The text inside stays raised or lowered up to the next block.
  The font family class is the book's ([Font family classes](css-families.md)) or the element type's: `pre`, `code`, `kbd`, `samp`, and `tt` are monospace.
- **Language.**
  An element's language is the one declared by the nearest element, itself included, that declares one.
  On a single element, `xml:lang` takes precedence over `lang`.
  The elements of one document may name at most 15 languages between them, with tags of at most 23 bytes each.
- **The lines of a block.**
  The alignment is the book's, from a rule or from the `align` attribute.
  `center` and `caption` are centered by default.
  So is a `th`, but only where the alignment around it is the initial one (`start`), as HTML's user-agent style sheet specifies: in a table or a row that the book aligns, a header cell has that alignment.
  Once a rule declares a first-line indent, the stack resolves it to an amount, and descendants inherit that amount.
  A `table` does not inherit it, by HTML's default (`text-indent: initial`), so nothing in a table has the indent of the text around the table.
  The line height is a multiple of the font size (given as a plain number, an em, or a percentage) or a length.
- **White space** (`white-space`) is inherited.
  `pre`, `listing`, `plaintext`, and `xmp` keep their white space as written until the book declares otherwise.
  `pre`, `pre-wrap`, and `break-spaces` keep white space as written, and `pre-line` keeps only line ends and collapses each run of other white space.
  `normal` collapses all of it, and so does `nowrap`, which the stack counts: a page is too narrow for lines that do not wrap, so the lines of every value wrap.
  The importer applies this to the text ([Importing a chapter](chapter-import.md)).
- **The case of letters** (`text-transform`) is inherited, and `none` stops it.
  The importer writes the text in the case that it names: `uppercase`, `lowercase`, or `capitalize` for the first letter of each word ([Casing text](text-caser.md)).
  The stack computes a first letter's own `text-transform`, but the importer cases a first letter as the text of its element.
- **The space between letters** (`letter-spacing`) is an amount of the reader's text size, in thousandths of it, positive or negative.
  An em is the element's own font size, a rem the root element's, and a pixel a sixteenth of the reader's text size.
  Descendants inherit the amount, as CSS specifies, whatever their own font size is, until another declaration overrides it; `normal` is none.
  The stack limits the amount only to what its two bytes hold: the face setting limits what a page shows ([The face setting](face-setting.md#letter-spacing)).
- **Lists.**
  The list sets the marker before each item: a disc, a circle, or a square for a `ul`, according to how deeply it is nested among lists, and a number for an `ol`.
  The `type` attribute overrides that, and the book's `list-style-type` overrides both.
- **Margins and padding** are not inherited.
  The stack converts the book's lengths into the three amounts, resolving an em against the element's own font size.
  The defaults are those of HTML's user-agent style sheet: a paragraph has 1em above and below, a heading has its own margins, a `blockquote` has 40 pixels on each side, a `ul`, an `ol`, and the other lists except `dl` have 40 pixels of padding on the left, and a list inside a list, including a `dl`, has no margin above or below.
- **The lines along the top and bottom of an element.**
  The stack reports a line along a side where the element's border on that side has a style that shows (not `none` or `hidden`) and a width greater than zero, as in CSS.
  An `hr` has a one-pixel `inset` line along both, as HTML's user-agent style sheet specifies, until the book removes it.
  That line distinguishes a horizontal rule from blank space.
  The stack does not read a border's color, the left and right borders, or a line drawn as a box's background.
- **Page breaks.**
  The stack reports a break before or after an element as such.
  "avoid" before an element becomes "keep with what precedes it", "avoid" after it "keep with the next element", and "avoid" inside it "keep together".
  `DocumentBlocks` works out which blocks that keeps on one page ([A document's blocks](document-blocks.md)).
- **A first letter** (`p::first-letter`).
  The stack reports the text style of that letter, computed from its element's text style, and whether the rule floats it, which is how a book specifies a drop cap.
- **Quotations** (`q`).
  A `q` generates an open quote before its content and a close quote after it, as HTML's user-agent style sheet specifies (`q::before { content: open-quote }`).
  The book's rules for the `::before` and `::after` of any element override that.
  `content: none`, or an empty string, generates nothing, which is how Standard Ebooks' books keep a browser from adding marks to the ones they write in the text.
  `quotes: none` makes the quotes of the element and of everything inside it show no marks, and `quotes: auto` shows them again.
  The stack reports what each element generates before and after its content, and whether its quotes show marks; the importer turns that into quotation marks ([Importing a chapter](chapter-import.md#quotation-marks)).
  An element that is not shown generates nothing.
  A `::before` or an `::after` generates only quotation marks, never text, a counter, or a picture, because the CSS reader drops every other value of `content` ([Style sheets](css.md)).
  So a `q` for which a book declares its own marks as a string (`q::before { content: "\00AB" }`) shows the marks of its language instead.
- **`inherit`** uses the parent's value for the properties that are inherited.
  For a property that is not inherited (margins and padding, width and height, borders, `display`, `float`, `opacity`, page breaks, `position`, `top`, `bottom`, and `left`, what a `::before` or an `::after` generates), the stack treats `inherit` as if nothing were declared, and counts it.
  `initial` is the property's initial value.

**Where this differs from a browser.**
Besides the treatment of mathematics, ruby annotations, and `inherit` described above, there are these differences, each deliberate:

- `body` has no default margin, where a browser sets 8 pixels.
- The stack ignores the margins and padding that the book sets for `html` and `body`, and counts them.
  They are the book's page margins, and the reader sets a page's margins.
- The stack does not underline a link because it is a link.
  It keeps an underline that the book declares, flagged as the book's.
- The stack keeps a heading with the element that follows it.
- A line height given in em or as a percentage stays a multiple of the font size for descendants, as a plain number does.
  A browser instead computes it to a length at the element and passes that length down.
- Text is raised, lowered, or on the baseline, and nowhere in between, because its style records only whether it is raised or lowered.
  So only the direction of a `vertical-align` length or of a `position: relative` move counts.
  A move of a pixel raises text as far as `super` does, and a `sub` moved up half an em comes to the baseline, not above it.
- Text and pictures that `visibility` and `opacity` hide take no space.
  A browser leaves the space they would fill, both in a line and down the page.
  A hidden space between two words that are shown is not shown either, so the two words meet.

**What it does not hide.**
A book can hide text in ways that the stack does not know, and that text is shown: text in the color of the page or in a transparent color, `clip` and `clip-path`, a box of no height or no width with `overflow: hidden`, `transform`, `text-indent` or an offset other than the ones above, `content-visibility`, and the content of a closed `details` or `dialog`.
Text whose opacity is zero is hidden even where an animation or a script of the book would show it later, because Biblionaut runs neither.
A size, a visibility, or an opacity that a `::first-letter` rule declares does not hide the letter, and does not show the first letter of an element whose text is hidden.
`aria-hidden` hides nothing, as in a browser: it is for programs that read a page aloud.

**The stack counts what it does not apply as written**, by kind:

- an element nested deeper than the stack has room for;
- a margin or padding of the page;
- `inherit` on a property that is not inherited;
- a language that there was no room to keep;
- mathematics or a ruby annotation;
- `white-space: nowrap`, whose lines still wrap.

**Memory.**
The stack works in memory that its caller provides: 360 bytes for the language tags, then 34 bytes for each open element.
An element nested deeper than there is room for receives the styles that the deepest stored element passes down, as if it were a direct child of that element.
Such an element generates nothing before or after its content, because the stack keeps what an element generates after its content with the element, until the element closes (`After()`), and has no room to keep it.
One call loops once over the element's attributes, and once over the stored languages if the element names a language, and does a fixed amount of other work.
`MostWorkFor()` returns the most work one call can do, and nothing in a document or a style sheet can increase it.

`bn-css cascade --styles` and `bn-css document --styles` print each element's computed style instead of the declarations that the rules make for it:

```
./build/host/tools/css/bn-css cascade --styles chapter.xhtml book.css
```

For the style sheet in [Style sheets](css.md) and the document in [The rules table and the cascade](css-cascade.md), from the heading onward:

```
< h2
C display: block
C size: 1500
C text: bold
C family: serif book
C align: center book
C margin-top: 3em book
C margin-right: 0 book
C margin-bottom: 1.5em book
C margin-left: 0 book
C break-before
C keep-with-next
>
< p
C display: block
C family: serif book
C indent: 0 book
C margin-top: 0 book
C margin-right: 0 book
C margin-bottom: 0 book
C margin-left: 0 book
>
< p
C display: block
C family: serif book
C indent: 0 book
C margin-top: 1em book
C margin-right: 0 book
C margin-bottom: 0 book
C margin-left: 0 book
F first-letter: floated
F size: 3000 book
F family: serif book
< i
C text: italic
C family: serif book
C indent: 0 book
>
>
```

The tool prints a line for each value that differs from what an element would have with no parent, no declarations, and no defaults for its element type, and adds `book` after each value the book declared.
The heading's size is 1,500 thousandths of the reader's text size because it is an `h2`, so its `margin-top: 2em` resolves to 3 em of the reader's text size.
The font family class is the book's at every level, inherited from the `body`.
The stack ignores the `body`'s own side margins, 5% each.
`F` lines describe a first letter: here, three times its paragraph's font size.
`C break-before`, `C break-after`, `C keep-with-previous`, `C keep-with-next`, and `C keep-together` are where a page may break.
`C invisible` marks an element whose text and pictures `visibility` hides, and `C transparent` one that an `opacity` of zero hides.
`C before` and `C after` lines name what an element generates before and after its content, and `C quotes: none` marks an element whose quotes show no marks.
`C spaces-as-written` marks an element whose white space is kept as written, and `C line-ends-as-written` one whose line ends are kept.
`C transform: uppercase` names the case that an element's letters are written in, and so do `lowercase` and `capitalize`.
`C letter-spacing: 120` is the space after each character, in thousandths of the reader's text size.
For `<p>She said <q>go</q>.</p>`, the `q` prints:

```
< q
C before: open-quote
C after: close-quote
>
```

With `--sum` the tool prints one line, with the checksum of those lines and the counts of what was ignored:

```
styles d122330c elements=8 lines=62 table_bytes=334 nodes=2 level_bytes=2 left_out=0 too_deep=0 too_many_classes=0 too_many_tests=0 most_work=73 languages=0 styles_too_deep=0 page_margins=2 inherits_of_own=0 languages_left_out=0 not_shown=0 nowraps_wrapped=0
```

`tools/check-books.py --css-report` totals what the stack reports over the first documents of each book in a folder.
Over `corpus/`:

```
Computed element styles, in the 141 documents that the script compared: 15299 elements, with 80745 lines of computed values:
  languages a document's elements name between them: 1 at the median, 2 for nine in ten, 3 at the most
  left out:    408  in    7 books  white-space nowrap
  left out:    140  in   14 books  page margin or padding
  left out:     72  in    1 books  mathematics or ruby annotation
```

**Tests.**
The unit tests have a test for each rule above, which checks the computed styles of a few elements written for that rule.
An end-to-end test (`tests/e2e/styles_tool.py`) compares them with a second computation of the same styles in Python, by a different method (`tests/e2e/reference/styles.py`).
That computation reads the declarations for each element from the Python implementation of the cascade, keeps the whole document as a tree, has its own list of HTML's user-agent defaults, and walks down the tree.
The two must agree line for line on a document written to exercise every rule, and on 160 randomly generated documents and style sheets, some of them nested deeper than the stack keeps and naming more languages than it has room for.
`tools/check-books.py` compares them on the first documents of real books.
The fuzz target of the rule table and the cascade also runs a `StyleStack` over every document ([Fuzzing](fuzzing.md)).
