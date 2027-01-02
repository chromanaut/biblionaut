# The face setting

The [chapter pager](chapter-pager.md) lays out a chapter in lines and pages, but knows nothing about lengths or typefaces.
It requests the width and the height of a block's lines, and the face for each piece of text, from a `layout::BlockSetting`.
A *face* is a typeface in one style, such as bold.

`layout::FaceSetting` (`layout/face_setting.h`) answers for text in real fonts.
It combines what the book requests with what the reader chose (`layout::ReadingChoices`), and with what fits a small page.
It assigns the faces to `FaceMeasure`, the class that [measures text](fonts.md#reading-the-image), called *the measure* below.
It also tells the [page drawer](page-drawer.md) where to draw lines, drop caps, list markers, and rules.
The [book viewer](book-viewer.md) and [`bn-pages --fonts`](pages.md) lay out pages with it, and the [screens](screen-text.md) use it for their labels.

## Font files and bitmap faces

The fonts come from one of two sources:

- **Font files.**
  A device has a [partition with font files](fonts.md#built-in-font-partition), from which a separate task, the *font worker*, measures and draws each glyph at the size that the page needs.
  The setting uses the files through a `layout::RunFaceSource`.
- **Bitmap faces.**
  The desktop and `bn-pages` use a [fonts image](fonts.md#reading-the-image), which has the glyphs of each face at a few sizes.
  The *steps* are the sizes at which the image has a regular face of the reader's typeface.
  The setting uses at most `kMostSteps` of them, from the smallest up.

The setting reads font files if it has a source for them and the fonts image has no face in the reader's typeface.
The image on a device has only Barlow, the typeface of the menus.
Barlow is also the *emergency face*: the measure uses it for a piece of text that the font files cannot supply.

[Trials of fonts](render-check.md) combine the two.
With a `RunFaceSource` and an image that has the reader's typeface, the setting uses a bitmap face if the source cannot supply a size or a word.
With a `ParagraphFace`, it uses another face for a whole paragraph of plain text, and bitmap faces for everything else.

## The face of a run

A *run* is a piece of a block's text in one style.

**Typeface.**
The book names a font family, and the setting uses only the [class](css-families.md) of that family: serif, sans, monospace, and so on.
Many books set their text in a serif, and some parts, such as headings, in a sans.
If the reader chooses a sans, those parts must still differ from the rest.
So the setting first decides the *body class*, which is the class of most of the book's text, and gives the reader's typeface to that class:

| The book's body | The reader chose | Text in a serif, or with no family | Text in a sans |
|---|---|---|---|
| serif | serif | serif | sans |
| serif | sans | sans | serif |
| sans | sans | serif | sans |
| sans | serif | sans | serif |

Monospace text is in the monospace typeface.
Any other text is in the reader's typeface.
If the book sets it in a handwriting typeface, the setting swaps italic and upright.
On a device, [a font of the book](fonts.md#the-font-for-each-word) can draw headings, handwriting, and text that is not in the reader's typeface.

`BodyClassOf()` decides the body class from the text that the importer has imported so far, without the headings.
A book often begins with a title page and a contents page in the typeface of its headings.
The class is therefore undetermined until the importer has imported `kBodyClassCharacters` of text, or every chapter.
Until then, serif and sans text are both in the reader's typeface.
The class can still change until the importer has imported every chapter, so the [viewer](text-choices.md#the-body-class) checks it again.

**Style.**
A run is bold or italic as the book requests.
If a typeface has no bitmap face in that style, the setting uses the nearest one: for bold italic it tries bold, then italic, and then regular.
If the typeface has none of them at the run's step, the setting tries the reader's typeface.
The monospace font files have no italic, so the setting uses upright instead.

**Size.**
The book requests the reader's size, multiplied by the relative sizes of the block and of the run.
For font files, the setting rounds this size to a pixel, and limits it to the range of the files.
For bitmap faces, it uses the nearest step, and the smaller one if two steps are equally near.
A footnote can therefore be larger than the book requests, and a large heading smaller.
Below, *the size of the text* means this result, and not the size that the book requests.

**Small capitals and old-style figures.**
The measure uses the face's [own glyphs](fonts.md) for them.
It cannot make small capitals from a smaller size, as a browser does.
If the face does not have the glyphs:

- A bitmap face draws figures as the book writes them.
  If it has no small capitals at all, it draws full capitals, because some books write a name in lowercase only to set it in small capitals ([The text caser](text-caser.md)).
  If it lacks only some of them, it draws those letters in lowercase.
- If a font file lacks a glyph that a word needs, the emergency face draws the whole word, by the rules for a bitmap face.
  The image has no small capitals of Barlow, so a word in small capitals becomes full capitals.

**Raised and lowered text** moves by a fraction of the size of the block's text: up by a third and a pixel, or down by a fifth and a pixel.
Text that is both raised and lowered moves by the sum.
Blink, the engine of Chromium, uses the same fractions for `vertical-align: super` and `sub`, but of the size of the element around the run.
A run's record does not have that size.
The movement does not change the height of the line.

**Hyphenation.**
The code that opens a chapter passes the hyphenators for the chapter's languages to `HyphenateIn()` ([Choosing a table by language](hyphenation.md#choosing-a-table-by-language)).
The setting then gives each run the hyphenator of its language.
Before that call, no run has a hyphenator.
A heading never has one, so a line of a heading ends inside a word only if the word is wider than the line.

## Style numbers

The [paragraph setter](paragraph-setter.md) identifies each style by a number, and the measure keeps a face for each of `kMostFaces` numbers.
The setting gives two runs the same number only if everything that affects their glyphs or positions is equal: the face, the font of the book, the size, the rise, the letter spacing, and the use of small capitals and old-style figures.
The measure does not kern or join glyphs with different numbers.

If no number has the run's face, the setting assigns the face to a free number, or else to the number that it used least recently.
It never reassigns a number that the current block uses.
Common faces therefore keep their numbers from block to block.

- If the block already uses all the numbers, the run gets the block's *own face*, which is the face of the block's unstyled text.
  `RunsGivenUp()` counts these runs.
- Before the measure can use a face, the image must *hold* it, which means to keep its tables readable (`FontImage::Hold()`).
  If the image cannot hold the run's face, the run also gets the block's own face.
  `RunsNotHeld()` counts these runs.
  If the image cannot hold the own face either, the run gets the face that the setting used last.
  If there is no such face, the text has no width, and the page does not show it.

The setting never releases a face.
The code that owns the image, such as the page finder, releases faces between two pages, and then calls `Forget()`.

The numbers depend on the order of the calls.
The page drawer therefore reads a block from its start, and makes the same calls as the pager.

## A block's lines

**Lengths.**
A length in a block's record is the sum of an amount in ems, an amount in CSS pixels, and a percentage (`epub::StyleLength`).
An em is the reader's size.
A CSS pixel is a sixteenth of the reader's size, because browsers show ordinary text at 16 pixels.
A percentage is of the width of the page's text.
The setting adds the three amounts, and rounds only the sum to a pixel.

**Width.**
A line is as wide as the page's text, less the block's margins.
The indent makes the first line narrower, or wider if the indent is negative.
A book centers a block with a CSS width and `auto` margins, and the setting then divides the remaining space between the two margins (`CenteredMargins()`).
It ignores the width of any other block of text.
The [limits](#a-books-spacing-on-a-small-page) then apply to the margins.

**Alignment.**
The reader chooses between ragged lines, justified lines, and the book's alignment (`Justification`).
The choice affects only blocks that the book justifies or aligns to the start side, which is the left, or the right in a block read from right to left.
The setting justifies a heading only if the book does, because the few words of a heading would have wide gaps.

**Height.**
If the book specifies a line height, the setting uses it, within the limits.
Otherwise it uses the line height of the reader's typeface at the size of the block's text, even for a block in another typeface.
The ascent and the descent of the reader's typeface also determine the baseline, with half of any extra space above the text.
If the typeface needs more height than the line has, the letters extend above the line by half of the difference.

**Tables.**
The pager can lay out the cells of a row side by side ([The chapter pager](chapter-pager.md)).
To divide such a row, it needs the gap between columns, the width of the narrowest column, and the width of an average character.
The setting supplies all three.
They depend only on the reader's choices, so every row of a table has the same columns.

## Pictures

**A picture on a separate line** has the size that the book declares.
If the book declares only the width or only the height, the setting calculates the other from the picture's shape.
If the book declares both, the picture fits within both.
If it declares neither, the setting uses the size of the picture's file, in pixels.

Here the setting counts a CSS pixel as one pixel of the panel, like a pixel of the picture.
A picture therefore has the same size if the book declares the size of the file and if it declares nothing.
Beside large text, however, the picture looks smaller than in a browser.
As in CSS, a height in percent has no effect, because the block around the picture has no declared height.

The setting reduces a picture that is wider than its line or higher than the page.
If the chapter does not record the size of the picture's file, the line has the declared height, or else `kUnknownPicture`.
In a table, the setting also reports whether the picture is wider than its cell.
If it is, the pager lays out the cells of the row one below the other, and not side by side.

**A small inline picture** is as large, compared with the text around it, as in a browser with text of 16 pixels (`MeasureInline()`).
It is no higher than the line.
It is no wider than the block's narrowest line, because the paragraph setter needs the width before it chooses the line.
The picture is on the baseline if there is enough height above, and otherwise extends down from the top of the line (`FitInline()`).
If the chapter does not record the size of the picture's file, the face's glyph for a missing character takes its place.

## Letter spacing

Books space the letters of titles and capitals (`letter-spacing: 0.12em`), or move letters closer together.

- **The amount is in proportion to the size of the run's text**, and not to the size that the book requests.
  If a heading is smaller than the book requests, the space between its letters is also smaller.
- **The amount is a whole number of pixels**, so that the same two letters have the same distance everywhere in the run.
  Less than half a pixel has no effect.
- **The amount has limits** ([below](#a-books-spacing-on-a-small-page)), because some books request several ems, and others move letters so close that they would touch.
- **The space follows each character**, including the last character of a line, as in browsers.
  The widths of a word's parts therefore add up to the width of the word.
- **An accent or another mark** stays with its letter: the space follows the mark.
- **Several blank characters in a row**, such as no-break spaces, get the space only once.
  A browser adds it after each of them.
- **Spaced letters form no ligatures**, as CSS requires, but keep their kerning.

List markers and drop caps have no letter spacing.
The importer also removes letter spacing from the ornaments at the start of a block ([Importing a chapter](chapter-import.md#how-text-is-styled)).

## The cost of a hyphen

The [line breaker](line-breaker.md) charges each line the square of the gap at its end.
A hyphen must cost something too, or the breaker would divide a word whenever that makes a gap smaller.
`layout::HyphenGaps` states the cost of a hyphen as the gap with the same cost, in thousandths of the size of the text.
A hyphen therefore has the same weight at every size.
`GapCost()` converts such a gap to the breaker's unit.

`HyphenGaps` has three costs:

- for a line that ends with a hyphen, or inside a web address;
- in addition, if the previous line also ends with a hyphen;
- in addition, if the next line is the paragraph's last, or ends at a forced line break.

`ReadingChoices` has one set of costs for blocks with justified lines and another set for all other blocks, so a change of alignment can change the line breaks.
By default, a hyphen costs as much as a gap of a little less than one em, and the other two costs are 0 (`kJustifiedHyphens`, `kRaggedHyphens`).

## A book's spacing on a small page

The style sheets of most books assume a larger page than these devices have.
With text of 30 pixels, a quotation that a browser indents by 40 pixels has margins of 75 pixels, on a panel that is 480 pixels wide.
A few nested lists or quotations would leave space for only a few words on each line.
Some books also specify a line height that suits only their own typeface.

So the setting limits a book's spacing (`SpacingLimits` in `layout/spacing_limits.h`, which has the defaults):

| Limit | Applies to |
|---|---|
| `mostMargin` | The margin on each side, as a fraction of the page's width |
| `mostIndent` | The indent of the first line, positive or negative, as a fraction of the page's width |
| `mostSpace` | The space above a block and the space below it, each as a fraction of the page's height |
| `leastLineHeight`, `mostLineHeight` | The line height that a book specifies, in proportion to the size of the text |
| `mostLetterSpacing`, `mostLetterTightening` | The space that `letter-spacing` adds or removes, in proportion to the size of the text |

- The page's width and height here are those of the page's text, not of the panel.
- The record of a block holds the sum of the margins of all the blocks around it, so `mostMargin` limits nested blocks together.
- The setting applies the indent to the margin that is already limited.
  A paragraph in a deeply nested quotation therefore keeps its indent.
  A negative indent reaches at most the edge of the page's text.
- A negative margin or space counts as zero.
- Every line keeps at least a tenth of the page's width, even without limits.

The functions in `layout/block_setting.h` apply the limits, both for this setting and for the [made-up rules](pages.md) that `bn-pages` uses without fonts.
The made-up rules ignore letter spacing.
The caller can change each limit or switch it off.

## A list's marker

The importer records the marker of a list item, and the item's number, with the item's first block ([A document's blocks](document-blocks.md)).
`Markers()` returns each marker of a block, and its position.
The marker of a numbered item is the number in the style that CSS defines, and a period (`MarkerText()` in `layout/list_marker.h`).

**Position.**
A marker ends one space before the first line of its item, so the periods of a list are in one column.
In a block read from right to left, it begins one space after the line's end.
If the item begins with a drop cap, the marker is one space outside the capital.

If a list begins directly inside an item of another list, the markers of both items are on the same line, each outside its own item.
The setting moves the outer marker further out if it would otherwise overlap the inner marker.

**Space.**
A marker can extend into the margin beside the page's text (`ReadingChoices::pageMargin`).
If the margin is too narrow, `MeasureBlock()` moves the lines of the block in by the missing amount, but only as far as they keep a tenth of the page's width.
`PlaceOf()`, `Dropped()`, and `Markers()` include this movement, so call them only for the block that `MeasureBlock()` measured last.
Only the item's first block moves, and the rest of the item stays in its place.

**Shape.**
Noto Serif and Noto Sans, for example, have the bullet (•), but not the circle (◦) and the square (▪).
In a fallback font, these characters could be much larger or smaller than that bullet.
So if the block's own face lacks the marker's character, the page drawer draws the shape itself (`draw/marker.h`).
The shape is as large as the face's bullet, and a square is a little smaller.
If the face has no bullet either, the setting derives the size from the height of an x.

## A rule's line

The pager gives a rule (`<hr>`) an empty line.
If the book shows the rule as a line and not as space, `Rule()` returns where to draw it: across the middle of the empty line, one CSS pixel thick.
If the book centers the rule and specifies its width, the line has that width, but is no wider than the block.
Otherwise it is a quarter as wide as the block, as in a scene break, and centered.
In a row of a table laid out side by side, the cell replaces the block in these rules.

## Lines under and through text

`Lines()` returns where to draw the underline and the strike-through of a run.
The font defines both, and the [fonts image](fonts.md) or the font file's metrics record them.
If the font does not define a line, its thickness is a sixteenth of the size of the text.
An underline is then a tenth of the size of the text below the baseline, and a strike-through is at three fifths of the height of an x.
The setting limits the thickness and the distance from the baseline, because a damaged image can hold any numbers.

## Drop caps

A [drop cap](chapter-pager.md) is the first letter of a chapter, set several lines high, with the first lines of text beside it.
Some books use a picture of a decorated letter.
`Dropped()` measures either kind, and returns where its glyphs or its picture go.
It assigns no style numbers, so the pager and the page drawer can call it at any time after `MeasureBlock()`.

**Lines.**
The size that a book gives the capital suits the book's own typeface and line spacing, which the reader's choices replace.
The setting therefore only converts this size to a number of lines (`DroppedLines()`): two, three, or none if the letter is not much larger than the text.

**Size.**
The setting chooses the size at which the capital's top is level with the capitals of the first line, and its foot is on the baseline of the last of its two or three lines.
A picture has the same height, and its shape determines its width.

**The text beside it.**
The capital begins at the block's start side, and the first line has no indent.
The lines beside the capital are narrower by the width of its ink and a gap of a third of the size of the text.
Some capitals, such as Q or J, have a tail that extends below the baseline.
If the tail would touch the text of the next lines, those lines are also beside the capital (`DroppedCapital::lines`).

**Accents.**
If Unicode has no character for a letter with its accent, such as a stressed О in Russian, the accent is a separate [combining mark](line-placer.md#combining-marks).
The setting puts each mark on its letter by the same rules as the line placer (`MarkPlacer`).
A mark changes neither the capital's size nor its baseline, so an accent above a capital rises above the first line, as the accent of an É does.
If a mark is wider than its letter, the capital moves away from the edge, so that the mark begins there.
A mark below the letter counts as a tail.

**The font.**
A drop cap is usually larger than any bitmap face.
The font worker draws it from the font file of its run, which can be [a font of the book](fonts.md#the-font-for-each-word).
Without font files, the setting uses the [outlines](fonts.md#outlines-for-letters-larger-than-text) in the fonts image.

**Exceptions.**
`Dropped()` returns false, and the pager lays out the capital in its line, if:

- the font lacks one of the capital's characters or combining marks, or the setting cannot read the font;
- a glyph would be more than 255 pixels wide or high, the most that a bitmap can be;
- the lines beside the capital would be narrower than a tenth of the page's width;
- the capital is a picture that is too small or too wide, or whose size the chapter does not record (`DroppedPictureLines()`).

## Text from font files

The font worker takes much longer to open a font file than the measure takes to find a glyph in memory.
So the measure requests whole pieces of text:

- **Stretches.**
  A *stretch* is a piece of text in one style that the measure measures or places.
  For each stretch, the measure requests a face with all the glyphs from the source (`RunFaceSource::ForRun()`).
  The source may add a second font at the same size for symbols that the first lacks.
  If both fonts lack a glyph, the measure uses the emergency face for the whole stretch, or the bitmap face in a trial.
  The source's faces are valid only until the next request.
- **Previews.**
  Before the pager passes text to the setter, it passes the text to `FaceMeasure::Prefetch()`.
  The source can then measure the glyphs of several words while it has the file open.
  The page drawer also sends previews, through `FaceSetting::Prefetch()`, because other text may have replaced the measurements from the layout.
  A preview has a limited length, and the source may ignore it.

The height of lines, the width of spaces, and the position of underlines need only the metrics that the partition stores beside each file.
For these, the worker does not open the file.
A space in a font from the book is an exception: the shaper measures it.

## Limits

- The setting allocates no memory.
- It relies on the order of calls that `BlockSetting` describes (`layout/block_setting.h`).
  The pager measures a block, then a run without any style, and then the block's other runs, before it measures a run of another block.
- The setting does not reorder text that is read from right to left.
  The [line placer](line-placer.md) orders the words of a line.

## Tests

```
./build/host/tests/layout_tests --gtest_filter='FaceSettingTest.*:MarkerTest.*:DroppedCapitalTest.*'
ctest --preset host -R 'e2e.PagesInFaces|fuzz.FaceSetting'
```

- The unit tests use fonts images in which each face has a different glyph width, so that the width of a text shows its face.
- `e2e.PagesInFaces` compares the output of `bn-pages --fonts` with a separate calculation in Python, for made-up chapters in three real fonts.
- The [fuzz target](fuzzing.md) `face_setting` passes records and styles of arbitrary bytes, and compares each answer with a plain calculation of the rules.
