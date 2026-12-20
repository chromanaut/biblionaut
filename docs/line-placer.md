# The line placer

The paragraph setter reports which part of a paragraph's text is on a line and how wide the measure found it ([The paragraph setter](paragraph-setter.md)), but not where each letter goes.
`layout/line_placer.h` does that.
The caller that draws a line passes `LinePlacer` the line's text again, in the styles that the setter laid it out in.
`LinePlacer` reports each glyph that is drawn, the pen position for it, and how far above the baseline it stands.
The text viewer draws its lines with it ([The text viewer](text-viewer.md)).
The book viewer draws its pages and its menus with it ([The book viewer](book-viewer.md), [The page drawer](page-drawer.md), [The text of a screen](screen-text.md)), and `bn-pages --image` draws a page with the book viewer's code ([A chapter in pages](pages.md)).

## What it does

- **It draws what the measure counted.**
  The placer reads the text one stretch at a time.
  A stretch is the text between two spaces in one style, which the paragraph setter measured as one unit ([the measure](fonts.md#reading-the-image)).
  The placer draws a stretch in the glyphs the measure counted it in, with the measure's own `GlyphRun`.
  The stretch's letters form ligatures where its face has them, each glyph is drawn at the pen position, and the pen moves on by the step that the measure computes for the glyph (`FaceMeasure::PenStep()`): the glyph's advance and its kerning with the next glyph in the stretch, added together and then rounded once to a whole pixel, plus the style's letter spacing.
  Everything is in whole pixels.
  So two letters are the same distance apart here as anywhere else, and a line of words ends where the measure told the setter it would end.
- **Nothing is kerned across** a space, a change of style, or a character that is not drawn, just as the measure kerns nothing across them.
- **A space, a tab or a carriage return** advances the pen by the width of a space in its own style, and a run of them is one place between words, as the setter counts it.
- **Text with letter spacing** (`FaceMeasure::SetLetterSpacing()`) has it after each character, each space and the hyphen, as the measure counts it ([The face setting](face-setting.md#letter-spacing)).
  The last character of a line has it too, so a justified line of such text ends that far short of the right edge.
- **The extra width that justifies a line goes to those places.**
  Each place receives the same amount, and as many places as there are pixels still left over receive one more pixel each.
  The placer spreads those extra pixels evenly along the line, so that a single leftover pixel goes to the middle of the line and not to one end.
  The caller passes the amount: for a justified line, its block's width minus the line's width.
- **A line that ends inside a word with a hyphen shown** has the hyphen after its last glyph, kerned with that glyph and in the style of the text before it.
  A line that ends inside a word with nothing shown, after a dash or inside an address, ends with its last glyph's own step, kerned with nothing.
  The setter counts that step, or the step kerned with the next glyph where that is wider, so such a line ends where the setter computed or a little short of it ([The paragraph setter](paragraph-setter.md)).
- **A picture among the words** reaches the placer as a byte in a style that stands for the picture and states its width (`PictureStyle()`, [The paragraph setter](paragraph-setter.md)).
  The placer reports each such picture at once (`GlyphSink::OnPicture()`), with the pen where its left edge goes, and moves the pen past it, as the measure counted it.
  The text before a picture is drawn first and is not kerned with it, and a line that ends with a picture shows no hyphen.
  A byte that continues a character straight after a picture has no width, whatever style it comes in, as the setter counts it.
  So has such a byte in a picture's style that continues nothing, and a line that ends with one shows no hyphen either.
  The page drawer draws the picture there ([The page drawer](page-drawer.md)).
- **Each glyph stands where its style does**: as far above or below the line's baseline as the measure reports for text in that style (`FaceMeasure::RiseOf()`).
  That is where the face setting places raised and lowered text, such as superscript and subscript ([The face setting](face-setting.md)).
  The pen advances for a raised or lowered glyph as for any other glyph, so raising or lowering text moves nothing along the line.
- **The text arrives in pieces**, as a chapter's text does from a card, and a stretch may span several pieces.
  The placer keeps a piece's bytes only until the call that passed them returns.
  A byte that continues a character is in the style its character began in.
- **The placer reports every pen movement** (`GlyphSink::OnStep()`), from the line's start to its end, each starting where the one before ended.
  A movement over a glyph covers the glyph's step and is reported after the glyph itself.
  A movement over a space covers the space's width plus that place's share of the justification.
  A movement over the hyphen is reported too, and one over a picture after the picture.
  Each movement comes with its text's style and how far that style stands above the baseline, which for a picture is not at all.
- **The caller may set two marks on text, with meanings that it chooses.**
  The placer keeps the marks with each byte and reports them with each movement.
  A glyph has the marks of the first byte it stands for, and the hyphen has those of the last byte of text before it.
  The book viewer's page drawer marks the text a book underlines and the text it strikes through.
  So the page drawer knows how far each marked span extends, including its spaces and its kerning, and which movements were over spaces ([The book viewer](book-viewer.md)).
  The marks do not change where any glyph goes, and the placer does not split a stretch where the marks change: a stretch whose letters are marked differently is kerned and forms ligatures as one stretch.

## Its limits

- **A stretch longer than 252 bytes** (the most the setter accepts as one word) is drawn in parts of 252 bytes, with a character in progress finished first, and nothing is kerned from one part to the next.
  The setter also splits such a long word into parts, and measures a word wider than a line one character at a time, with no kerning.
  So such a word may be drawn a few pixels narrower or wider than the setter counted it.
- **Memory**: 396 bytes on the device, most of it the stretch being collected and the marks of its bytes, and none of the caller's memory.
- **Flash**: 1.8 KB, as compiled for the device.
- **One call's work**: a call reads the bytes passed to it once, and looks up a glyph for each of their characters at most once more.

## Tests

The unit tests pass the placer faces written for them, with letters that are kerned and that form ligatures.
They check that the pen goes where the faces put it:
- for each glyph;
- across spaces, styles and characters that are not drawn;
- with the text in pieces;
- with a hyphen;
- with every amount of justification spread over every number of places;
- in text with letter spacing, positive and negative;
- in a stretch too long to be one;
- past a picture among the words, alone, two side by side, after letters it is not kerned with, with justification before it, with marks, at a line's end with no hyphen, and with bytes after it that continue a character.

They also check that the movements the placer reports match where the pen goes, with their styles, rises and marks, including a ligature's movements and the hyphen's.
One test lays out four hundred paragraphs of words that are kerned, form ligatures and are hyphenated, in two styles, half of them with letter spacing and with pictures among the words, with the paragraph setter, and checks that every line's glyphs and pictures end where the setter computed that the line would end.
Some of the words have a hyphen-minus that the face kerns with the letter after it, so that some lines end after it with nothing shown.
The fuzz target `line_placer` ([Fuzzing](fuzzing.md)) checks the placer against the measure for any bytes at all.
