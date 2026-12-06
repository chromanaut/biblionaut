# Where a line's glyphs go

The paragraph setter says which of a paragraph's text is on a line and how wide the measure found it ([Setting a paragraph's text in lines](paragraph-setter.md)); it does not say where a letter goes.
`layout/line_placer.h` does: whoever draws a line gives `LinePlacer` the line's text again, in the styles it was set in, and is told each glyph that is drawn, where the pen is for it, and how far above the baseline it stands.
It is what both viewers draw with ([Trying faces on the panel](text-viewer.md), [A book on the panel](book-viewer.md)), and what the reader of a book will.

## What it does

- **It draws what was counted.**
  The text is gone through a stretch at a time: what lies between two spaces in one style, which is what the measure was given as one ([the measure](fonts.md#reading-the-image)).
  A stretch is drawn in the glyphs the measure counted it in, with the measure's own `GlyphRun`: its letters joined where its face joins them, a glyph drawn where the pen is, and the pen moved on by the step the measure gave the glyph, kerned with the glyph after it in the stretch.
  Everything is in whole pixels.
  So two letters are as far apart here as anywhere else, and a line of words ends where the setter was told it would.
- **Nothing is kerned across** a space, a change of style, or a character that is not drawn, as the measure kerns nothing across them.
- **A space, a tab or a carriage return** moves the pen by the width of a space in its own style, and a run of them is one place between words, as the setter has it.
- **What a line is spread by goes to those places**: the same to each, and a pixel more to as many of them as there are pixels still left over, taken evenly along the line, so that one pixel over goes to the middle of a line and not to an end of it.
  Whoever draws the line says how much: for a line set to both sides, what its block's width has over the line's.
- **A line that ends inside a word where a hyphen is shown** has the hyphen after its last glyph, which is kerned with it, and is in its style.
- **Each glyph stands where its style does**: as far above the line's baseline as the measure says text in the style is drawn, or below it (`FaceMeasure::RiseOf()`), which is where the face setting has raised and lowered text stand ([A book's blocks in an image's faces](face-setting.md)).
  The pen moves for it as for any other glyph, so nothing raised or lowered moves anything along the line.
- **The text comes in pieces**, as a chapter's does from a card, and a stretch may lie across several: a piece's bytes are kept only until the call that gave them returns.
  A byte that goes on with a character is in the style its character began in.
- **Every move of the pen is told** (`GlyphSink::OnStep()`), from the line's start to its end, each from where the one before ended: over a glyph, as far as its step, after the glyph itself; over a space, by its width and the share of the spread its place has; and over the hyphen.
  Each is told with its text's style and how far that stands above the baseline.
- **Text may be given two marks of the caller's own**, which are kept with each of its bytes and told with each move: a glyph has the marks of the first byte it stands for, and the hyphen those of the last byte of text before it.
  The book viewer marks the text a book underlines and the text it strikes through, and so knows how far each goes, its spaces and its kerning among it, and which moves were over spaces ([A book on the panel](book-viewer.md)).
  The marks change nothing of where a glyph goes, and a stretch is not cut where they change: a stretch whose letters are marked two ways is kerned and joined as one.

## Its limits

- **A stretch longer than 252 bytes** (as much as the setter takes as one word) is drawn in parts of that many, a character under way being finished first, and nothing is kerned from one part to the next.
  The setter takes so long a word in parts too, and one wider than a line a character at a time, where it kerns nothing: so such a word may be drawn a few pixels narrower or wider than it was counted.
- **Memory**: 396 bytes on the device, most of it the stretch being gathered and the marks of its bytes; and none of the caller's.
- **Flash**: 1.4 KB, as compiled for the device.
- **One call's work**: a call goes through the bytes it is given once, and looks up a glyph for each character of them at the most once more.

## Checked

Its unit tests give it faces written for them, with letters that are kerned and joined, and hold the pen to where the faces put it: for each glyph, across spaces, styles and what is not drawn, in pieces, with a hyphen, spread by every amount over every number of places, and in a stretch too long to be one; and the moves it tells to where the pen goes, with their styles, rises and marks, a joined glyph's and the hyphen's among them.
One sets two hundred paragraphs of words that are kerned, joined and broken, in two styles, with the paragraph setter, and has every line's glyphs end where the setter said the line would.
The fuzz target `line_placer` ([Fuzzing](fuzzing.md)) holds it to the measure for any bytes at all.
