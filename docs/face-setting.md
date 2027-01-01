# The face setting

The pager ([The chapter pager](chapter-pager.md)) does not deal with lengths or faces.
The caller that creates a pager passes it an object that answers the pager's questions about what a block's record measures on a page.
`layout/face_setting.h` provides that object for a page laid out in the faces of a fonts image ([Fonts](fonts.md)).
`FaceSetting` accepts the reader's choices and reports how wide and how high each block's lines are and where they are placed.
It also assigns each run of a block's text one of the measure's style numbers, and assigns that number the run's face.
`bn-pages --fonts` ([A chapter in pages](pages.md)) lays out a chapter with it, and the book viewer ([The book viewer](book-viewer.md)) shows a chapter laid out with it.
The choices themselves (`ReadingChoices`, and the types of its members) are declared in `layout/reading_choices.h`, which does not include `layout/face_setting.h`.
So code that only records a choice, such as the reader's settings ([Settings](settings.md)), does not include the setting.

## File-backed families

With the [built-in partition](fonts.md#built-in-font-partition), a reading family can have no installed bitmap sizes.
The setting uses the chosen body size in pixels, applies the document's relative sizes and asks the run source for the resolved family, style and size.
The emergency face held by the measure supplies missing stretches.
Its nominal size does not change the CSS calculation.
The interface keeps its own installed faces.
The [pagination key](pagination-key.md) identifies both sources.

## What it does

- **The reader chooses** a serif or sans family, a text size in pixels, and the page: the width and height of the page's text, and how much room the panel has beside the text.
  The caller passes the book's body class in with these choices.
  `Choose()` uses the family number in the reading choices, zero by default, within the chosen role in the [font catalog](fonts.md#reading-the-image).
  `Family()` reports the selected family.
  `Choices()` reports its role, the body size, and width the setting actually uses along with the other choices.
- **The hyphenator of a run's language breaks the run's words**, and no hyphenator ever breaks a heading's words.
  The code that opens a chapter (the book viewer, the pages check, or `bn-pages`) works out which hyphenator, if any, serves each of the chapter's languages and the book's language, and passes that to the setting (`HyphenateIn()`).
  The setting assigns no hyphenator to a run in a language that no hyphenator serves ([Choosing a table by language](hyphenation.md#choosing-a-table-by-language)).
  A setting has no hyphenator for any language until that code passes it a chapter's hyphenators, and the setting keeps them when the reader makes new choices.
  `Hyphenators()` exposes this selection to the [pagination key](pagination-key.md).
- **Installed sizes come from the image.**
  The setting uses the 16 smallest sizes at which the chosen family has a regular face, or all of them if it has fewer.
  By default the reader's size is the step nearest to the size the reader chose.
  A runtime paragraph or [run source](#measuring-and-placing-a-run-with-a-runtime-face) attached before `Choose()` can return an inclusive pixel range from `BodySizes()` for the chosen family.
  For a paragraph source, after forgetting its old styles the setting calls `ChooseBody()` with the effective size.
  A repeated choice of the same size keeps the same measured faces and fallback decisions.
  The setting limits the requested body size to that range without expanding the list of installed sizes.
  It uses the resulting body size for CSS scaling and lengths, and still selects the nearest installed step for ordinary runs and fallback.
  A run's target size is the reader's size, multiplied by the proportion of it that the block's record specifies as the block's size, multiplied by the proportion of the block's size that the run's style specifies as the run's size.
  The setting chooses for the run's text the step nearest to that target size, and the smaller of two equally near steps.
  So a footnote whose target size is below the lowest step is laid out at the lowest step, and a heading whose target size is above the top step is laid out at the top step.
- **The class of a run's family decides its built-in face, and the family's name does not.**
  `ResolveRun()` in `layout/font_resolver.h` maps the run's [family class](css-families.md) to the reader's family or a contrasting family, so two names in the same class resolve alike.
  Where a book sets text apart, [a font of the book](fonts.md#the-font-for-each-word) can draw its words instead.
  The table shows the resulting classes.

  | The book's body | The reader chose | Text in no face named, or a serif | Text in a sans |
  |---|---|---|---|
  | serif | serif | serif | sans |
  | serif | sans | sans | serif |
  | sans | sans | serif | sans |
  | sans | serif | sans | serif |

  The body class is the family class that most of the book's text is in (`BodyClassOf()`: sans where more of the text is in a sans face than in a serif face and in no named face together, headings left out).
  `BodyClassOf()` counts the text of the chapters that have been imported.
  While a chapter has not been imported, the class is undetermined until the imported chapters hold 5,000 characters in those three kinds of face (`kBodyClassCharacters`), and meanwhile all of this text is in the family the reader chose.
  A book often sets its title page and its contents page in the face of its headings, and that much text keeps those pages from deciding the class.
  A class that the count gives before every chapter is imported can still change: a book whose body is serif can open with a long part in a sans.
  The caller reads the class again as chapters are imported, as the [book viewer](book-viewer.md) does.
  Text in a monospace face is in the monospace face.
  Text in a face drawn to imitate handwriting is in the family the reader chose, with italic and upright swapped.
  Text in a face that nothing is known about is in the family the reader chose.
- **A run is bold or italic as its style specifies.**
  `ResolveFace()` tries the nearest style in the requested family at that step.
  For bold italic it tries bold before italic, then regular.
  If none applies, it tries the reader's family at the same step.
  Each number's fallback is the image's fallback face at the same step, where the image has one and the setting can hold it.
- **A run that the book sets in small capitals uses its face's small capitals**, where the fonts image has them ([Fonts](fonts.md)).
  `FaceMeasure` measures the run's lowercase letters a to z as the face's small capitals and supplies those glyphs for drawing, and leaves its capitals, figures, and other letters as they are written.
  In a face that has small capitals of other letters, a letter without one stays as it is written, because a font leaves out the small capital of a letter that its small capitals do not change.
  In a face with no small capitals at all, such as a monospace face or IBM Plex, `FaceMeasure` draws the run's lowercase letters a to z as their capitals, from the face or else from its fallback, and never uses the fallback face's small capitals.
  Capitals are the nearest form to small capitals that such a face has, and a book that lowercases a name to set it in small capitals (CSS `text-transform`, [Element styles](element-styles.md)) then shows the name in capitals, not in lowercase.
  So the run's lines and pages are laid out with the widths of its small capitals, which are wider than its lowercase letters.
- **A run that the book sets with old-style figures uses its face's old-style figures**, where the fonts image has them.
  `FaceMeasure` measures the run's figures 0 to 9 as the face's old-style figures and supplies those glyphs for drawing, as it does for small capitals, and leaves them as they are written in a face without them, such as a monospace face.
- **A run whose letters the book spaces** (`letter-spacing`) has the space after each of its characters, in whole pixels, as described [below](#letter-spacing).
- **An optional paragraph face** can replace the regular face for a complete paragraph with normal line height.
  The [pager](chapter-pager.md) and [drawer](page-drawer.md) offer consecutive plain text items together, with no style changes, links, pictures, marker, table, drop cap, or continuation.
  By default, the source multiplies the reading size by the block's CSS scale and rounds once to the nearest whole pixel, rounding a half up.
  It can choose a fixed size for a particular scale or decline a scale with zero.
  It must supply a held regular face of the chosen family class at the requested pixel size.
  If the size is unavailable or its fixed selection cannot cover the text, the entire paragraph uses the installed faces.
  The setting limits the experiment to the default family of that class.
  The extra face supplies the line height, baseline, widths, and size for hyphen costs.
  Margins and paragraph spacing still use the reading size.
  The setting distinguishes the extra face from an installed face at the same size and keeps it out of the catalog and the size steps.
- **A line of screen text** such as a menu label names its own family, style, and size (`LineIn()`).
  The catalog selects the nearest size in that family with an applicable style, preferring the smaller size on a tie.
  Only if the family has no such face does the setting try the reader's family at the nearest reading step.
  If the image cannot hold the face, the setting uses the face and line height of a book's unstyled text.
  It takes one of the numbers below, as a run does, and reports how high the face's lines are and where the baseline is ([The text of a screen](screen-text.md)).
- **A block uses at most eight faces**, because the measure has eight numbers and one word may be in at most eight styles.
  A run receives the number of a face that already has one only where everything about the face matches the run: its family, style, and size, how far it is raised or lowered (see below), its letter spacing in pixels, and whether it uses small capitals and old-style figures.
  The setting assigns any other run a number that no run of the block holds yet, the least recently used one, so that the faces most of a book uses keep their numbers from block to block.
  A run that would be the block's ninth face is laid out in the block's own face, which is the face of the block's text whose style specifies nothing, and the setting counts it (`RunsGivenUp()`).
- **The setting holds a face when it first assigns the face a number** (`draw::FontImage::Hold()`), as an image that is read one face at a time requires.
  A run whose face the setting cannot hold is laid out in the block's own face, and the setting counts it (`RunsNotHeld()`).
  If the setting cannot hold the block's own face either, the run is laid out in whichever face was used last.
  With no face at all, the run's text occupies no room and is not drawn.
  The setting never releases a face: the code that owns the image, such as the book viewer's page finder, releases faces between one page and the next and reports that to the setting (`Forget()`).
- **Lengths are whole pixels.**
  An em is the reader's size.
  A pixel, as a book writes one, is a sixteenth of the reader's size: a book that specifies 16 pixels specifies the size the text is read in, whatever that size is on the panel.
  A percentage is a percentage of the width of the page's text.
  The setting adds the three and rounds the sum to the nearest pixel.
- **A block's lines** are as wide as the page's text minus the block's margins, and the first line is also narrower by its indent; the setting limits the margins and the indent as described below.
- **A block that the book centers** has a width and `auto` for both side margins on its own element, which is how CSS centers a block.
  The setting divides the room that the block's width leaves between its margins, half to each margin, with any odd pixel on the right (`CenteredMargins()`), and then limits the margins as it limits any others (below).
  So at the default limit of 15% on each side, a centered block is never narrower than 70% of the page's text.
  A block that is wider than the room keeps the margins it has.
  Only a block's own element counts: the blocks inside a centered `div` have the `div`'s column in their own margins, where its width is a percentage ([A document's blocks](document-blocks.md)).
- **A row of a table** that the pager lays out side by side ([The chapter pager](chapter-pager.md)) has a gap of half the reader's size between its columns.
  If even columns would be narrower than twice the reader's size, the pager lays out the table in order.
  A character of a block in a cell counts as wide as the average advance of `etaoinshrdlu`, the most used letters in English, in the reader's face at the reader's size, or as half that size where the face has none of those letters or the image cannot hold the face.
  The block's own size does not count, so that a row whose text is smaller or larger has the same columns as the rows around it.
  The setting works the width out at the first block in a cell after `Choose()`, for which it holds the face, and keeps it until the next `Choose()`, so that the width does not depend on which faces are held.
  The pager works out the widths of a table's columns from that width and the characters in their cells.
- **A line's height is what its block specifies**: a multiple of the step at which the block's text is laid out, or a length, limited as described below.
  Where the block specifies nothing, or `line-height: normal`, the line height is the distance from one baseline to the next in the regular face of the family the reader chose at that step, so that a paragraph that the book sets in the other family class has lines as far apart as the rest.
- **The space above a block and the space after it** are the lengths that the block's record specifies, never negative, and limited as described below.
- **A block that is a picture** has lines as high as the document declares the picture, or as high as its declared width makes it, in proportion to the picture's own size.
  Where the document declares both, the picture keeps its own shape and fits within both.
  Where it declares neither, the lines are as high as the picture's own pixels.
  A picture wider than its line is scaled down to that width.
  The same rule applies to a large inline picture on a line of its own, so the indent affects its size only when it stands on the first line.
  A length in CSS pixels counts as that many of the panel's pixels, as the picture's own pixels do, so that a picture that the document declares at its own size is drawn as one that declares nothing.
  So where the reader's size is above 16 pixels, a picture is smaller beside the text than a browser shows it, whether the document declares its size or not.
  A percentage of the width is of the width of the block's lines, and a percentage of the height counts for nothing, as in CSS, where the block that holds the picture has no height of its own.
  In a row of a table that the pager lays out side by side, the pager can also pass the width of the picture's cell (`DeclaredPicture::cellRoom`).
  The setting computes the width the [page drawer](page-drawer.md) would draw at the final line height, rounded to the nearest pixel and limited to the line's width on the page.
  A percentage width still refers to the block's lines on the page.
  If the picture is wider than the cell after the first line's indent, the [pager](chapter-pager.md) lays out the row in order.
  So a picture in a row laid out side by side is as high in its cell as on the page.
  Where the picture's size is not known, its lines are as high as the document declares the picture, and where neither is known, they are 100 pixels high.
  In every case they are at least one pixel high and no higher than the page.
  A large inline picture, which the pager gives a line of its own ([The chapter pager](chapter-pager.md)), has that line sized in the same way.
- **A small inline picture is as large beside its text as the book shows it beside a text of 16 pixels** (`MeasureInline()`).
  The setting scales the size at which the book shows the picture by the size of the face that the text around it is in: a CSS pixel is a sixteenth of that size, so a cross that a book shows 14 pixels high beside its 16 is 26 high beside text of 30.
  It keeps the picture's shape, and holds it to the block's line height and to the narrower of the block's first line and its other lines, or, in a row of a table laid out side by side, to its cell's room less the first line's indent; where the picture is larger, the setting scales it down.
  A drop cap replaces the first line's indent.
  The room beside it limits the width of every inline picture of the block, because the setter receives each picture's width before it chooses the picture's line.
  The picture stands on the line's baseline where it is no higher than the line is above the baseline, and otherwise reaches down from the line's top (`FitInline()`).
  The setting returns the picture's size, how far its foot is below the baseline, and a style number that stands for its width ([The paragraph setter](paragraph-setter.md)), which the pager passes to the setter with the picture's byte.
  A picture whose size the chapter does not record is a character of the text around it, which the face draws as a character it lacks.

- **Where a block's lines are placed**, for the page drawer that draws them.
  A line begins the block's left margin away from the left edge of the page's text.
  The first line begins further in by its indent, or further out by a negative indent, but never beyond that edge.
  In a block read from right to left, the indent is at the first line's right, and the first line's left is where the other lines begin.
  Lines are aligned left, aligned right, centered, or justified as the block's record specifies.
  Where the record specifies the start side, or nothing, lines are aligned left, or right in a block read from right to left.
- **The reader chooses how lines are justified** (`ReadingChoices::justification`), with three options.
  "As in the book" keeps the book's alignment.
  "Ragged" aligns to the start side a block that the book justifies.
  "Justified" justifies a block that is aligned to the start side, whether the book specifies that side or specifies nothing.
  Under all three options, a block that the book centers, or aligns to its end side (the right, or the left in a block read from right to left), keeps that alignment, and the reader's choice never justifies a heading, because a two-line heading justified to both sides shows wide gaps.
  The setting charges hyphens differently in justified lines ([What hyphens cost](#what-hyphens-cost)), so changing the option can change where a block's lines break, and so the pages.
- **A line's baseline** is where the regular face of the family the reader chose, at the block's step, would put it in a line of that height: the face's ascent below the line's top, plus half of the amount by which the line is taller than the face's ascent and descent together, with any odd pixel below.
  Where a line is shorter than the face's ascent and descent together, that half is negative, and letters reach above their line's top by half of the shortfall.
- **Raised and lowered text**: raised text stands a third of its block's step plus one pixel above the baseline, and lowered text stands a fifth of the step plus one pixel below it, with each third or fifth rounded to the nearest pixel.
  At a step of 30, that is 11 pixels up or 7 down.
  Text that is both raised and lowered, such as lowered text inside raised text, moves by the sum of the two.
  Blink, Chromium's engine, moves `vertical-align: super` and `sub` by these amounts of the size of the text that contains the run.
  Here they are amounts of the block's step, because a run's record does not record which text contains the run.
  The run is laid out at the step nearest its own size.
  Its number stands for its face, how far it is raised or lowered (`FaceMeasure::SetRise()`), whether it is in small capitals (`FaceMeasure::SetSmallCapitals()`), whether it has old-style figures (`FaceMeasure::SetOldstyleFigures()`), and its letter spacing (`FaceMeasure::SetLetterSpacing()`).
  So raised text, and text in small capitals, with old-style figures, or with letter spacing, has its own number even where it uses the same face as the text beside it, and is never kerned against that text or joined with it.
  Raised and lowered text leaves the height and spacing of lines as they would be without it.
  The line placer reports to its caller how far up each glyph stands ([The line placer](line-placer.md)).

The setting does not make up small capitals that the fonts image does not have from a smaller size's capitals, as a browser does: it draws full-size capitals instead.
It does not center a block that is narrower than the space it is placed in, and it does not reorder text that is read from right to left.
The setting assigns a heading's runs no hyphenator: a line of a heading ends only where a word ends, except for a word wider than the line, which is broken as any such word is.

## Measuring and placing a run with a runtime face

On a device, the firmware gives the book viewer a `RunFaceSource`, through which the setting measures text in font files and draws drop caps from them ([Mixed reading families on X4](render-check.md#mixed-reading-families-on-x4)).
`FaceSetting` resolves the reader's preference and the book's CSS and keeps the installed step for fallback.
It multiplies the body size by both the block and run scales before rounding once to a whole pixel.
The body can be 22 through 38 px for either serif or sans.
The [built-in files](fonts.md#built-in-font-partition) supply line metrics at 18 through 47 px, including sizes with no installed rasters.
The block uses the reader's family at the block scale for its baseline, line height, hyphen costs, and vertical shifts.
The run uses its own family, style, and size for space width, letter spacing, and decoration metrics.
With bitmap controls a missing row leaves the installed step in use.
Without reading bitmaps the setting takes its style and size range directly from the run source.
It clamps CSS sizes to that range after rounding and uses the file metrics for spaces, decorations, estimated character width and the room below drop caps.
For a picture on its own line the pager's marker needs only glyph zero's advance and right-side movement.
The reader gets them from the file's packed base measurements without evicting a run table or opening the TrueType file.
The emergency face supplies neither the requested identity nor the size of a supported run.
The first family of each kind can supply runtime faces for book text.
The file must match the resolved style and cover the requested forms, including small capitals and old-style figures where applicable.
Interface labels stay on the installed path.

Both width measurement and line placement call `FaceMeasure::ForText` for a stretch in one style.
The source supplies the requested face and may lend a second face at the same pixel size for missing symbols.
Together they must cover the whole stretch, including its ligatures and requested forms.
Otherwise the measure uses the installed control or the emergency fallback for that stretch.
Both views last until the next request, which clears any previous fallback.
When the source succeeds, its temporary measure borrows the face and copies the rise and letter spacing without taking a second style number.
The line placer uses that measure through the last kerning pair and any final hyphen.
The next request can replace the temporary view, so placed glyphs use stable picture handles.

The pager offers the measure a preview of each text item.
The drawer repeats the preview from the first visible text in each chunk because later runs may have replaced the [measurement slots](render-check.md#page-pictures-across-four-sizes-on-x4).
With a preview, the source can measure several words each time it opens a font file.
The measure shortens a long preview (`FaceMeasure::Prefetch()`), which bounds the work that one preview can cause.
The measure sends this preview to the source separately from requests for a usable face.
When a preview exceeds the layout table, the source can [measure the missing glyphs together](render-check.md#batching-measurements-on-x4) and leave the current face in place.
A declined preview still allows shorter stretches to use the source.

## Letter spacing

A book spaces the letters of a title or of text in capitals (`letter-spacing: 0.12em`), or moves letters closer together (`letter-spacing: -0.02em`).
A run's record holds the amount as a proportion of the reader's size ([Segments](segment.md)).

- **The amount is in proportion to the step that the run is laid out at**, not to the size that the book asks for.
  A heading at three times the reader's size is laid out at the top step, which may be half of that, and its letters then have half the space between them.
- **The amount is a whole number of pixels**, rounded to the nearest, with halves rounded up.
  So any two letters are the same distance apart wherever they appear in the run.
  An amount of less than half a pixel comes to nothing, and the run then has the number, the kerning, and the ligatures of text with no letter spacing.
- **The amount is limited** by two of the reader's limits ([below](#a-books-spacing-on-a-small-page)), because a book may space a few words by several ems, and letters moved closer together by more than a few hundredths of an em touch.
- **The space comes after each character**, the last one of a word, of a run, and of a line included, as in browsers, and after each space and a hyphen at a line's end (`FaceMeasure::PenStep()`).
  So the paragraph setter can measure a word in parts, and the parts add up to the word.
  A centered line therefore stands half of the space to the left of the center, and a line aligned to the right, or justified, ends that space short of the edge.
- **A letter and the mark drawn on it have no space between them.**
  The space comes after the mark, which is any character whose glyph has no advance width of its own.
- **A run of blank characters is one gap**, such as several no-break spaces between two words.
  The letter spacing comes after the run's last character only, so it widens the gap once, however many characters the book makes the gap with.
  A browser adds it after each of them.
- **The ornaments that a block begins with have none**, such as a row of asterisks between two scenes.
  The importer leaves the amount out of their record ([Importing a chapter](chapter-import.md#how-text-is-styled)).
- **Letters with space between them form no ligatures**, as CSS specifies, because the letters of a ligature cannot be spaced.
  Such letters are kerned as any others are.
- **The pen never moves back**, however far a book moves letters together.
- **A word that its letter spacing makes wider than the line** is broken as any word wider than the line is, with no hyphen in a heading.
  A browser would let it run past the edge.

A list item's marker, and a drop cap of several characters, have no letter spacing.
The marker is in the number of the block's own face, and the setting places each character of a drop cap by the previous character's advance width.
The made-up rules ([A chapter in pages](pages.md)) ignore letter spacing.

## What hyphens cost

The line breaker charges each line the square of the gap at its end, and it charges more for lines that end with hyphens ([The line breaker](line-breaker.md)).
The setting tells the breaker how much more, from the reader's choices (`ReadingChoices::raggedHyphens` and `justifiedHyphens`, each a `layout::HyphenGaps`).
It states each cost as the gap at a line's end that costs as much, in thousandths of the block's step.
So a hyphen weighs the same against the gaps it saves at every text size.
`GapCost()` converts a gap into the breaker's cost: the square of the gap, in quarters of a pixel.
There are three costs:

- **a hyphen** at the end of a line, or a line that ends inside an address;
- **a hyphen on the line after a hyphen**, in addition;
- **a hyphen on the line before a paragraph's last line**, or before a line that the text forces to end, in addition.

The setting uses the costs for justified lines in a block whose lines it justifies (`PlaceOf()`), and the costs for ragged lines in every other block.
The reader's defaults are `kRaggedHyphens` and `kJustifiedHyphens` in `layout/reading_choices.h`, and no other code states them:

| Lines | A hyphen | A hyphen in a row | A hyphen before a last line |
|---|---|---|---|
| Ragged | 0.917 em | 0 | 0 |
| Justified | 0.917 em | 0 | 0 |

A hyphen costs as much as a gap of about 0.92 em, 27.5 pixels at the initial size of 30 pixels, in ragged and justified lines alike.
Because the costs are stated in ems, a hyphen weighs the same against the gaps it saves at every size of text.
The defaults charge nothing more for a hyphen in a row or for one before a last line.
A device can set any of the six costs through `ReadingChoices` without changing the code that uses them.
The made-up rules charge nothing for hyphens ([A chapter in pages](pages.md)).

## A book's spacing on a small page

A book's style sheets are written for screens wider and taller than a reader's page.
With text of 30 pixels, a quotation that a browser indents by 40 pixels on each side is indented by 75 panel pixels on each side of the X4's 432, and quotations or lists nested inside one another leave only a few words on a line.
A chapter that begins 10 ems down the page begins 300 pixels down at that size, two fifths of the X4's page.
And a book that spaces lines three times their text size apart, or closer together than their letters are high, chose that spacing for a face that the book itself chose.
So the setting limits a block's record to what a small page can accommodate, by limits that the reader chooses (`ReadingChoices::spacing`, a `layout::SpacingLimits` in `layout/spacing_limits.h`).
Every setting, including the made-up rules ([A chapter in pages](pages.md)), limits a book's spacing with the same arithmetic (`CenteredMargins()`, `HeldSides()`, `HeldSpace()`, `HeldLineHeight()` in `layout/block_setting.h`), and each setting receives its limits when its caller creates it or passes it the reader's choices.

- **Each margin** is between zero and its limit, which is a fraction of the page's text width.
  A block's margins are the sums of the margins of every block that contains it, so the limit applies to nested blocks together: a list nested three deep is indented no further than one list whose margin is at the limit.
  A negative margin becomes zero, and takes no width from the other side.
- **The first line's indent** has its own limit, in either direction, and is measured from the margin as limited, on the start side (the right, in a block read from right to left).
  So a paragraph in a quotation whose margin is at its limit keeps its indent, and a hanging indent reaches back at most to the edge of the page's text.
- **The space above a block, and the space after it**, are each limited to a fraction of the page's text height.
- **A line** is no closer to the next line than its lower limit and no further from it than its upper limit, both multiples of the step at which the block's text is laid out; where the lower limit is greater than the upper limit, the lower limit applies.
  A record that specifies a line height of zero means `line-height: normal`, which is how the importer writes it, and its lines are as far apart as the reader's face spaces them, as when the record specifies nothing; neither case is limited.
  A picture's line is as high as the picture, as described above, and is not limited.
- **[Letter spacing](#letter-spacing)** has one limit on how far it moves letters apart and another on how far it moves them together, both fractions of the step at which the run is laid out.
- **Whatever the limits**, no line is narrower than a tenth of the page's text: the setting keeps the left margin, and the first line's margin on its start side, as far as that allows.

The reader can change the limits and can switch each one off (`kNoSpacingLimit`, or 0 for the lower limit on how close lines are; `kNoSpacingLimits` switches them all off).
The defaults are choices, and no code depends on them:

| Limit | By default |
|---|---|
| A margin, each side | 15% of the page's text width |
| An indent, either way | 10% of it |
| The space above a block, and below it | a quarter of the page's text height |
| How close lines are | the size their text is laid out at, so that they do not overlap |
| How far apart | twice that size |
| How far `letter-spacing` moves letters apart | half the size their text is laid out at |
| How far it moves them together | a twentieth of it, beyond which letters run into one another |

The setting limits nothing else in a book: text is laid out at the image's sizes, a picture is limited to the page, a table too narrow for its columns is laid out in order, and the importer drops the book's own page margins ([Computed element styles](element-styles.md)).
The setting uses a width that a book specifies for text only to center a block, as described above.

## A list's marker

The record of the first block of a list item holds the item's number and the marker that stands before the item, which the importer reads from the book's `list-style-type` or an `ol`'s `type`.
Where the block is also the first block of items around the item, as in a list nested directly in an item, the record holds their markers and numbers too ([A document's blocks](document-blocks.md)).
`Markers()` returns what each of the block's markers is and where it goes, and the book viewer draws them ([The book viewer](book-viewer.md)).
`bn-pages lines` prints their text ([A chapter in pages](pages.md)).

- **Its text** (`layout/list_marker.h`, `MarkerText()`) is what CSS's predefined counter styles write (CSS Counter Styles Level 3):
  - `disc`, `circle`, and `square` write the characters •, ◦, and ▪.
  - `decimal` writes the number in digits, and `decimal-leading-zero` writes it in at least two digits.
  - `lower-alpha` and `upper-alpha` write letters, starting from 1, with z followed by aa.
  - `lower-roman` and `upper-roman` write roman numerals from 1 to 3999.
  - Where a style has no way to write the number, such as 0 in letters or 4000 in roman numerals, `MarkerText()` writes the number in digits.

  A number is followed by a period.
  The setting returns no marker for a record with no marker, or with a marker that is none of these.
- **It stands outside the item**, as a CSS marker does by default: it ends one space of the block's own face before the start of the item's first line, or, in a block read from right to left, it begins one space after the end of that line.
  So numbers of different lengths line up on their periods.
  Where the item begins with a drop cap, the capital takes the place of the first line's indent and stands where the item's later lines begin, and the marker is one space outside the capital instead.
  The code that draws the page tells `Markers()` whether the capital is dropped.
- **The markers of outer items stand on the same line**, as a browser draws them, each outside its own item.
  Each ends one space before its item's start side, which is as far out from the block's start side as the record says, with the item's margin limited as the block's is ([A book's spacing on a small page](#a-books-spacing-on-a-small-page)).
  Where the marker inside it reaches further out than that, it ends one space before that marker instead, so that no two markers overlap.
  In a block read from right to left, each begins one space after its item's end side, or after the marker inside it.
- **A marker wider than the room the block leaves to its left** extends past the page's text into the room that the panel has beside it (`ReadingChoices::pageMargin`), and no further.
  Where that room is too small for the marker that reaches furthest, the setting moves all of the lines of the item's first block in by the shortfall, from the left, or from the right in a block read from right to left, but not so far that they are narrower than a tenth of the page's text.
  So on a panel with a narrow margin, the item's text moves in and its marker begins at the panel's edge.
  Only that block moves: the item's other blocks and the items beside it keep their places.
  So the first item of a list nested directly in an item with a long number can begin further in than the items after it.
  The setting works this out when the pager requests the block's record (`MeasureBlock()`).
  It measures the marker in the block's own face, and assigns that face its number at that point, one step before the run whose style specifies nothing would.
  It does not know yet whether the block's drop cap can be dropped, so where the record marks one, it moves the lines in far enough for the marker both beside the capital and before the first line.
  The block's line positions (`PlaceOf()`), its drop cap, and its marker then reflect the move.
  A page that does not specify the room beside it, such as a page that `bn-pages --fonts` lays out, has room for any marker, and an item's lines stay where the book puts them.
- **It is drawn as its text** in the block's own face, which is the face of the block's text whose style specifies nothing: a number or letters, and a disc, a circle, or a square where that face itself has the character.
  Noto Serif, Noto Sans, Noto Sans Mono, and Courier Prime have the bullet; of them only Noto Sans Mono has ◦ and ▪.
- **A shape that the face has no character for is drawn** (`draw/marker.h`, `PaintMarker()`), even where the face's fallback has the character, so that the shape is as large as the face's bullet and not as large as another font drew it.
  The shape goes in the box of the face's bullet: a disc or a circle as large as the bullet, the circle a ring a fifth of its width thick, and the square seven eighths of the bullet's size, centered in the box.
  Each advances as far as the bullet does.
  The fallback face of the build's presets has ◦ and ▪ ([The presets](fonts.md#the-presets)): text that contains them is laid out with the fallback's glyphs, but a list's marker is not.
  The edge of a disc or a circle is antialiased: each pixel is inked in proportion to how much of it the shape covers, to the nearest third, sampled at sixteen points in the pixel.
- **For a face with no bullet**, the box is that of a disc half the face's x-height plus one pixel across, centered half the x-height above the baseline, with a quarter of the disc's width on either side.

## A rule's line

A rule's record states whether the book shows the rule as a line or as space ([A document's blocks](document-blocks.md)), and either way the pager lays out the rule as its own empty line.
`Rule()` returns where the line goes, and the book viewer draws it ([The book viewer](book-viewer.md)).

- **It is drawn as a scene break is**: across the middle of the rule's line, between the block's sides, with no first-line indent.
- **Its width is the one the book centers it at**, where the rule has a width and `auto` margins on either side, but it is no wider than the block's lines; otherwise it is a quarter as wide as the block's lines, centered on them.
- **In a row of a table laid out side by side**, the cell's columns, which the pager passes with the line, take the place of the block's lines: the rule's line is a quarter as wide as the columns, or the width the book centers it at and no wider, centered on them.
- **It is a CSS pixel thick**: a sixteenth of the reader's size, rounded to the nearest pixel, and at least one pixel.
- **A rule that the book shows as space** is its empty line, and nothing more.

## Lines under and through text

A run's style records whether the book underlines the run's text and whether it strikes the text through ([Segments](segment.md)).
`Lines()` returns, for a run's number, where those lines go, and the book viewer draws them ([The book viewer](book-viewer.md)).

- **They are the face's own**: where the fonts image records where the face's font draws an underline and a strike-through ([Fonts](fonts.md)), the image records the top of each, in pixels from the baseline, and its thickness.
- **Where the image records nothing for a line**, the setting works the line out from the face.
  An underline is a tenth of the face's size below the baseline, and a strike-through line is at three fifths of its x-height, which is where all the presets' fonts put theirs.
  Each is a CSS pixel thick: a sixteenth of the size, rounded to the nearest pixel.
  An image that has no line records holds none of these lines, and no face whose font does not define one has them.
- **The setting limits each line** to at least one pixel and at most a quarter of the size thick, and to no further from the baseline than the size, because it does not trust the image.

## Drop caps

A [drop cap](chapter-pager.md) is several times as large as the text beside it.
Where the setting reads font files, it measures the glyphs at that size in the file of the capital's own face.
Otherwise it uses the [outlines](fonts.md#outlines-for-letters-larger-than-text) in the fonts image.
`Dropped()` returns its measurements and where its glyphs go, and `MeasureDropped()`, which the pager calls, returns the same answer to the pager.
Both take the drop cap as one type (`Capital`), which is either the block's first characters and the style they stand under, or a picture.
`Dropped()` describes either kind in the same terms (`DroppedCapital`): how many lines stand beside it, how much narrower it makes them, how wide it is, and how far below the first line's baseline it stands.

For letters:

- **How many lines tall it is** depends on its size relative to its block's size (`DroppedLines()`, which the made-up rules use as well).
  Under 1.8 times, it is an enlarged first letter and is not dropped; up to four times, it is two lines tall; above that, three.
  A book chose that size for its own face and its own line spacing, which the reader's choices replace, so the setting reads the size as a count of lines and not as a size.
- **How large it is**: its capitals are as tall as (that number of lines, less one) times the block's line height, plus the height of the text's capitals, which are those of the regular face in the family the reader chose, at the block's step.
  So its top is level with the tops of the first line's capitals, and it stands on the baseline of the last of those lines, whatever the size and the spacing of the lines.
- **How many lines it stands beside**: the lines that its size calls for, and more where it has a tail, as a Q or a J has.
  Its ink may reach below its baseline as far as the next line's text leaves room: the line height less the ascent of the text's face, which is where `Baseline()` puts that text, and at least that face's descent, which the text's own descenders reach.
  Where the ink reaches further, one more line stands beside the capital for each line that the ink reaches into.
  So the pager lays out no text over the tail, and the capital itself stays the size and in the place that its size calls for.
- **Its face** has the family and the style of its run.
  On a device, if the run names a font that the book has, the capital comes from that font.
  Where that font lacks one of its characters, the capital comes from the built-in face instead.
  A capital in a script that the reading faces lack can also come from another font of the book or the card, or from the built-in font for its script.
- **How wide it is**: its ink begins at the block's start side, as a book's floated first letter does.
  It has at most three characters, such as an opening quotation mark and a letter, and each begins a whole number of pixels after the one before it, by the previous character's advance.
  The lines beside it, including the block's first line, are as wide as the block's lines after them, minus the width of its ink and a gap of a third of the block's step, in whole pixels.
  The first line loses its indent, and the capital stands where that line would have begun.
- **It is not dropped** where it has more than three characters or is not valid UTF-8, where a character of it has no outline, where the setting cannot open its face or the text's, where a glyph of it would be more than 255 pixels wide or tall, or where the lines beside it would be narrower than a tenth of the page's text.
  It is then laid out in its line at the step nearest its size, which for most such capitals is the top step.

A drop cap that is a picture, a decorated initial that the block begins with, stands where a letter would, at a letter's height:

- **How many lines tall it is** depends on the size at which the book shows it (`DroppedPictureLines()`, [The chapter pager](chapter-pager.md)), which the setting reads as a count of lines, as it reads a letter's size.
  A picture as high as a letter of two lines or three stands beside that many lines.
  A smaller picture, a picture wider than a drop cap is, and a picture whose size the chapter does not record are not dropped.
- **How large it is**: as tall as a letter's capitals beside those lines, which is (that number of lines, less one) times the block's line height, plus the height of the text's capitals, and as wide as its own shape makes it at that height, to the nearest pixel.
  So its top is level with the tops of the first line's capitals, and it stands on the baseline of the last line beside it, at whatever size the reader reads.
  Where neither a font file nor an outline face gives the height of the text's capitals, the setting uses the ascent of the text's face instead.
- **How wide the lines beside it are**: as wide as the block's lines after them, minus the picture's width and the same gap of a third of the block's step.
- **It is not dropped** where the lines beside it would be narrower than a tenth of the page's text.
  The pager then lays it out as any other picture.

`Dropped()` does not use the measure's numbers, so it can be called at any time: by the pager as it lays out the block, and again by the page drawer as it draws the page.

## Its limits

- **Memory** for the setting occupies 352 bytes on the X4, including 64 bytes for the chapter's hyphenators.
  The setting allocates nothing.
  If the caller supplies a family table, it also keeps one byte per bitmap and outline record alive.
  The measure whose faces it sets belongs to the caller, and occupies about 0.9 KB on the device.
- **Flash**: about 16 KB, as compiled for the device, plus about 1 KB for a list marker's text (`layout/list_marker`) and about 0.3 KB for its shapes (`draw/marker`).
- **Work per lookup** depends on the number of faces in the image.
  The catalog examines at most 1,024 records per style it tries and at most four styles per family.
  Choosing the reader's size steps scans the records once for each size it looks for.
  Finding the nearest screen size takes one scan.
  The setting checks each style number once when it looks for a match.
  Measuring a drop cap reads the outline of each of its characters, at most three: from the image, where each has at most 1,024 points, or from a font file, which the [font worker](fonts.md#built-in-font-partition) opens.
  The setting keeps the height of the text's capitals at the size that it measured last, until the reader's choices change.
  So a drop cap beside text of that size does not open the file of the text's face again.
- **The setting relies on the pager's order.**
  The pager requests a block's record before it queries any of the block's runs, queries the run whose style specifies nothing first, and queries no other block until it has laid out the block (it may request the previous block's record first, for the space after that block).
  So a block's runs receive the same numbers each time a caller reads the block from its start, as the pager does to lay the block out and the page drawer does to draw it.
- **A book can do nothing to it** except put text in the wrong face, where a block has more than eight faces.
  In the 28 books of `corpus/`, laid out in the default image at 30 pixels, no block has more than eight: `bn-pages walk` counts no run laid out in its block's own face for lack of a number, in 53,669 blocks.

## Tests

Its unit tests pass it fonts images written for them, with a serif in four styles at three sizes, a sans in two styles, and a monospace face at two of the sizes.
Each face draws a letter at its own width, so the measured width of text shows which face the setting assigned a run.
A separate image has two serifs at the same size and tests that the setting keeps their widths, styles, and size steps separate.
The tests check each behavior described above:

- the steps, and choosing the nearest one
- an item whose marker would reach past the room beside the page, moved in by the shortfall, from the left and from the right, and not so far that its lines are narrower than a tenth of the page
- the markers of outer items on the item's first line, each a space outside its own item or outside the marker inside it, with an outer item's margin limited as a block's is, from the left and from the right, and the item moved in for the marker that reaches furthest
- the marker of an item with a drop cap, a space outside the capital whether the first line is indented or reaches out, and the item moved in so that its marker has room whether the capital is dropped or not
- each row of the table of family classes, and the body class from a book's counts
- the nearest style, and the family the reader chose in place of a family that the catalog lacks at a step
- a number kept from block to block, the least recently used number given up, and a ninth face in a block
- an image read one face at a time, with room for one face, for none, and for a face without its fallback
- lengths at their largest and below zero
- the hyphenator of a run's language given to the run, none to a run in a language that no hyphenator serves, and none to a heading
- the widths, heights, spaces, and pictures of blocks
- the width of a character for a block in a cell, the same for blocks of two sizes, whichever faces are held, and with no room to hold one
- a picture's declared width and height in each unit, alone and together, larger and smaller than the picture, and in a block with margins and an indent
- a small inline picture, sized by the face of the text around it, standing on the baseline or reaching down from the line's top, held to the line's height, to the narrower of the block's first line and its other lines, and to its cell's room less the indent
- each margin, an indent, a hanging indent, the margins of nested blocks, the spaces, and a line's height limited to their limits, or not limited, in a block read from either side, and a line height of zero taken as normal
- letter spacing in proportion to a run's step, rounded, limited, and with a number of its own only where it comes to a pixel

For a drop cap, they add outlines of boxes to the image, and check the number of lines that its size calls for, the lines that a tail of each depth adds, its height against the lines and the text's capitals, its ink and the space after it, the pen position of each character, its face, each reason for it not to be dropped, and that the measure's numbers stay unchanged.
For a drop cap that is a picture, they check its lines, its height and width in blocks of two sizes and in an image with no outlines, and each reason for it not to be dropped.

`e2e.PagesInFaces` (`tests/e2e/pages_in_faces.py`) has `bn-pages --fonts` lay out chapters that the test makes up, in an image that `bn-font` builds from three real fonts, and compares the output with an independent calculation in Python of the face each run is in, each block's measurements, and the pages ([A chapter in pages](pages.md)).
The image has no small capitals, so the calculation measures the letters of a run in small capitals as their capitals; such a run is written in letters whose capitals the image does not kern, because the calculation adds up characters one at a time.

Its fuzz target (`fuzz_face_setting`, [Fuzzing](fuzzing.md)) queries the setting with records and styles of arbitrary contents, in the pager's order, in four images.
It passes the setting a chapter's languages and the languages of two hyphenators as tags of arbitrary bytes.
It uses a page with room beside it for any marker, for none, or for 8 or 24 pixels, and checks every answer against a plain calculation of the rules.
It also has the setting measure capitals made of arbitrary bytes, in an image with outlines for a few of them, and checks the lines, ink, and glyphs that `Dropped()` reports for each drop cap against the rules, and that `MeasureDropped()` returns the same to the pager.
It asks whether the setting drops each picture that it passes, and checks the lines, the size, and the width that `Dropped()` reports for one against the rules.
