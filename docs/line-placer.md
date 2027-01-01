# The line placer

The [paragraph setter](paragraph-setter.md) divides a paragraph into lines.
It reports which part of the text is on each line and how wide the line is, but not where each glyph goes.
`LinePlacer` (`layout/line_placer.h`) computes the positions of the glyphs.

The caller passes `LinePlacer` the text of one line again, in the styles in which the setter laid it out.
`LinePlacer` reports each glyph, the pen position at which to draw it, and its distance above the baseline.
The [page drawer](page-drawer.md) uses it for a book's text, and [screen text](screen-text.md) uses it for the menus.
`bn-pages --image` also uses it, because that tool draws a page with the book viewer's code ([A chapter in pages](pages.md)).

## Widths that match the measure

Each line must end at the position that the setter computed.
Otherwise, a justified line would not end at the margin.
So the placer and the setter's [measure](fonts.md#reading-the-image) share the code that chooses the glyphs (`GlyphRun`) and the code that computes the distance between them (`FaceMeasure::PenStep()`).
All distances are whole pixels.

The placer draws one *stretch* at a time: the part of a word that is in one style.

- **Within a stretch**, letters form the ligatures of their face.
  After each glyph, the pen moves by the glyph's advance plus its kerning with the next glyph, rounded once, plus the style's [letter spacing](face-setting.md#letter-spacing).
  So the same two letters are the same distance apart on every line.
- **The placer does not kern or join glyphs** across a space, a change of style, or a character that is not drawn, such as a soft hyphen.
- **A space, a tab, or a carriage return** moves the pen by the width of a space in its style.
  Several in a row are one gap between words, as in the setter.
- **If a line ends inside a word with a hyphen**, the placer kerns the hyphen with the last glyph, and draws it in the style of the text before it.
- **If a line ends inside a word without a hyphen**, for example after a dash, the last glyph moves the pen by its own step, without kerning.
  The setter counts the wider of this step and the step kerned with the next glyph, so the line can end slightly before the position that the setter computed.
- **Letter spacing** also follows the last character of a line.
  A justified line in a style with letter spacing therefore ends before the right edge by the amount of the spacing.

In the book viewer, HarfBuzz *shapes* the words in [embedded fonts and script fonts](fonts.md#embedded-fonts-in-the-book-viewer): it chooses and positions their glyphs (`FaceMeasure::Shape()`).
The placer draws the glyphs of such a word at the positions that HarfBuzz computed.
If the viewer could not make the word's bitmaps, for example because the page has no memory left for them, the placer draws one U+FFFD and keeps the word's width.

## Justification

For a justified line, the caller passes the number of pixels to add, which is the block's width minus the line's width, and the number of gaps between words.
The placer adds the same number of whole pixels to each gap.
If pixels remain, it adds one more to some of the gaps, and chooses these gaps evenly along the line.
A single remaining pixel therefore goes to the middle of the line, and not to one end.

## The order of words

The text of a book is in *logical order*, the order in which a person reads it.
The placer moves from the left edge of a line to the right edge, so it needs the words of Hebrew or Arabic text in *visual order*.
In a line that runs from right to left, the first word of the text is then the last word that the placer draws.

The page drawer calls `OrderLine()` for each line of a book's text.
The placer then only collects the line's text, in the measure's `BookShaper`, the class that shapes words.
In `End()`, the shaper puts the words in visual order with SheenBidi, and the placer draws them from left to right.
HarfBuzz returns the glyphs within a word in visual order.

The placer keeps the words in logical order in these cases:

- The measure has no shaper, or the shaper has no fonts.
- The line has an inline picture.
- `End()` adds a hyphen.
- The line has more text than the shaper can hold, or its text is not valid UTF-8.

[The order of words on a line](fonts.md#the-order-of-words-on-a-line) explains the effect on a page.
`OrderLine()` is optional because the shaper holds only one line at a time.
Screen text does not call it, and orders the words of a label with `BookShaper::InterfaceLine()` instead.

## Inline pictures

The pager and the page drawer pass an inline picture as one byte of text in a style that states the picture's width (`PictureStyle()`).
The placer reports the picture with the pen at its left edge (`GlyphSink::OnPicture()`), and moves the pen past it.
It does not kern text with a picture, and adds no hyphen after one.

A UTF-8 continuation byte has no width if it follows a picture, or if it is in a picture's style and continues no character.
The setter counts such bytes the same way.

## Raised and lowered text

The [face setting](face-setting.md) gives superscript and subscript a style with a *rise*, the distance from the line's baseline to the baseline of that text.
The placer reports the rise with each glyph (`FaceMeasure::RiseOf()`).
The rise does not affect the pen.

## Combining marks

The placer draws a combining mark, such as an accent, on its letter: the glyph before the mark in the stretch.
If Unicode has one character for a letter and its marks, the importer writes that character ([The mark composer](mark-composer.md)).
Any other mark is a separate glyph, usually with no advance.
A font's tables state where each mark goes on each letter, but neither the raster image nor a built-in font's plan holds those positions ([Fonts](fonts.md#making-the-image)).
The placer therefore computes the position from the bitmaps of the letter and the mark:

- It centers a mark above, below, or through a letter on the letter's columns.
  After a ligature, it uses the last letter's share of the columns, and after a letter with no bitmap, such as a no-break space, the letter's advance.
- In an italic face, it shifts the center along the slant of the strokes, to the right for a mark above and to the left for a mark below (`kItalicRowsToAPixel`).
- If a mark above would touch or overlap the letter, the placer raises it until the gap equals the font's gap above an x.
  If a mark below would touch or overlap the letter, the placer lowers it by the distance that the letter extends below the baseline, so that a cedilla or an ogonek stays joined to its letter.
- It counts a mark's rows as part of the letter, so that a second mark on the same side clears the first.
- It never raises or lowers a mark through a letter, such as a long solidus.
- It does not center a mark over or under two letters, such as a tie, because the pen is already between them.
  It raises or lowers such a mark only to clear the first letter.

Unicode's canonical combining class (`unicode::CombiningClass()`) tells the placer which of these a mark is.
The placer draws every other glyph with no advance at the pen, where the font draws it: a mark at a letter's upper right, a mark around a letter, and U+203F, a tie that Unicode classes as punctuation.
If a face gives a mark an advance, the placer treats the mark as an ordinary glyph.
The position of a mark moves no letter and changes no width, so it changes no line break and no page.
HarfBuzz, not the placer, positions the marks of a [shaped word](fonts.md#embedded-fonts-in-the-book-viewer).

## Lines under and through text

The page drawer must know where underlined text begins and ends, including its spaces.
The placer therefore reports every movement of the pen (`GlyphSink::OnStep()`), with the style and the rise of the text.
Each movement starts where the previous one ended, and the movement over a space includes the space's share of the justification.

The caller can also set two flags on the text that it passes, which the code calls *marks* (they are not combining marks).
The page drawer sets one on underlined text and the other on struck-out text.
The placer returns these flags with each movement.
A glyph has the flags of the first byte that it represents, and a hyphen has the flags of the last byte of text before it.
The flags do not divide a stretch, so letters with different flags still kern and form ligatures.

## Limits

- **The placer divides a very long stretch.**
  If a stretch is longer than `kMostStretchBytes`, the setter's limit for one word, the placer draws it in parts, and does not kern between them.
  The setter also measures a word that is wider than a line one character at a time, without kerning.
  Such a word can therefore be a few pixels narrower or wider than the setter counted.
- **A line that begins inside a shaped word can be narrower or wider than the setter counted.**
  The measure shapes the text before each possible break, and subtracts its width from the width of the whole word.
  The placer shapes the rest of the word by itself, and its first glyphs can then differ.
- **The computed position of a mark is an approximation** of the position that the font's designer chose.
  In Noto's faces at size 30, the two differ by about a pixel on average for marks above and below, and by up to about ten pixels for a few letters, such as an italic f.
- **The placer draws a mark at the pen if no letter comes directly before it in the stretch**: at the start of a line, and after a space, an inline picture, a character that is not drawn, or a change of style.
  The mark of a drop cap is an example: the drop cap holds only the letter, and the mark begins the text beside it.
- **A raised mark can extend into the line above**, because the height of a line does not depend on its glyphs.
- **Memory**: the placer allocates nothing.
  Most of the object holds the current stretch.
- **Work**: the placer looks up the glyph of each character, and the combining class of each mark, at most once.
  If the shaper collects the line, `End()` does this work for the whole line.

## Tests

```
./build/host/tests/layout_tests --gtest_filter='LinePlacerTest.*:MarkPlacerTest.*'
```

The unit tests use small faces made for them.
One test lays out several hundred random paragraphs with the real setter, and checks that each line ends where the setter computed.
The fuzz target `line_placer` ([Fuzzing](fuzzing.md)) compares the placer with the measure for arbitrary text.
The drawn page `marks` shows combining marks in real fonts ([Drawn pages and screens](drawn-pages.md)).
The [shaping check](fonts.md#multilingual-shaping-check) places a line of Hebrew in visual order.
