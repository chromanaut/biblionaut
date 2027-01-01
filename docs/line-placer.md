# The line placer

The paragraph setter reports which part of a paragraph's text is on a line and how wide the measure found it ([The paragraph setter](paragraph-setter.md)), but not where each letter goes.
`layout/line_placer.h` does that.
The caller that draws a line passes `LinePlacer` the line's text again, in the styles that the setter laid it out in.
`LinePlacer` reports each glyph that is drawn, the pen position for it, and how far above the baseline it stands.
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
- **A space, a tab, or a carriage return** advances the pen by the width of a space in its own style, and a run of them is one place between words, as the setter counts it.
- **Text with letter spacing** (`FaceMeasure::SetLetterSpacing()`) has it after each character, each space, and the hyphen, as the measure counts it ([The face setting](face-setting.md#letter-spacing)).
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
- **A combining mark is drawn on its letter.**
  The importer composes a letter and its marks into one character where Unicode has one ([The mark composer](mark-composer.md)); any other mark is a glyph of its own, with no advance.
  A font draws most of its marks around the pen or a little before it, and states in its own tables where each mark goes on each letter, which the fonts image does not hold ([Fonts](fonts.md)).
  So the placer puts a mark on the glyph before it in the stretch, by where the columns and rows of the two pictures are:
  - A mark above, below, or through its letter is centered on the letter's columns.
    After a ligature, it is centered on the last letter's share of the ligature's columns, and after a letter with no picture, such as a no-break space, on the letter's advance.
  - In an italic face, the center moves with the slant of the strokes, a pixel for each five rows between the middle of the letter and the middle of the mark: to the right for a mark above, and to the left for one below.
  - A mark above that would touch the letter's rows, or reach into them, moves up, to stand as far above the letter as the font has it above an x.
    Such a mark below moves down by as much as the letter reaches below the baseline.
  - The rows of a mark count as its letter's for the marks after it, so two marks above a letter stand one on the other.
  - A mark through its letter, such as a long solidus, never moves up or down, and a cedilla or an ogonek stays joined to its letter.
  - A mark over or under two letters, such as a tie, stays at the pen, which is between the two, and only moves up or down, clear of the first.

  Unicode's canonical combining class (`unicode::CombiningClass()`) states which of these a mark is.
  Every other glyph with no advance is drawn at the pen, where the font has it: a mark that belongs at its letter's upper right, a mark around its letter, and a tie that is punctuation (U+203F).
  A mark in a face that gives it an advance, as a monospace face may, is a glyph like any other.
  Moving a mark moves no other glyph and changes no width, so it changes no line and no page.
  The glyphs of a line therefore do not come in the order of their columns: a mark's pen position may be before its letter's.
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
- **A mark goes on its letter by the letter's picture alone**, not by the place that the font's designer chose for the pair.
  In Noto's faces at size 30, marks above and below are on average about a pixel from that place, and on a few letters, such as an italic f, up to about ten.
- **A mark with no letter before it in its stretch** is drawn at the pen: at a line's start, and after a space, a picture, a character that is not drawn, or a change of style, such as a tag between a letter and its mark.
  The mark of a drop cap is one of these: the drop cap is the letter alone, and its mark begins the text beside it.
- **A mark moved clear of a tall letter may reach into the line above**, as the raised marks of capital letters do in any font, and nothing makes room for it.
- **Memory**: 428 bytes on the device, most of it the stretch being collected and the marks of its bytes, and none of the caller's memory.
- **Flash**: 2.7 KB, as compiled for the device.
- **One call's work**: a call reads the bytes passed to it once, and looks up a glyph for each of their characters at most once more.
  For a combining mark it also looks up the mark's class once, in a binary search of about nine steps, and it reads nothing from the card.

## Tests

The unit tests pass the placer faces written for them, with letters that are kerned and that form ligatures.
They check that the pen goes where the faces put it:
- for each glyph;
- across spaces, styles, and characters that are not drawn;
- with the text in pieces;
- with a hyphen;
- with every amount of justification spread over every number of places;
- in text with letter spacing, positive and negative;
- in a stretch too long to be one;
- past a picture among the words, alone, two side by side, after letters it is not kerned with, with justification before it, with marks, at a line's end with no hyphen, and with bytes after it that continue a character.

For combining marks, they check the columns and rows that a mark covers:
- above, below, and through letters that are short, tall, wide, or below the baseline;
- two on one letter;
- in italics, on a ligature, on a no-break space, from the fallback face, and in raised text;
- across kerning, letter spacing, justification, and a hyphen, none of which a mark changes;
- with no letter before it;
- of the kinds that stay at the pen.

They also check that the movements the placer reports match where the pen goes, with their styles, rises, and marks, including a ligature's movements and the hyphen's.
One test lays out four hundred paragraphs of words that are kerned, form ligatures, and are hyphenated, in two styles, half of them with letter spacing and with pictures among the words, with the paragraph setter, and checks that every line's glyphs and pictures end where the setter computed that the line would end.
Some of the words have a hyphen-minus that the face kerns with the letter after it, so that some lines end after it with nothing shown.
The fuzz target `line_placer` ([Fuzzing](fuzzing.md)) checks the placer against the measure for any bytes at all.
