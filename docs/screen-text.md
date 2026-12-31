# The text of a screen

`ui::ScreenText` (`ui/screen_text.h`) measures and places the text of the reader's own screens, such as a menu's labels and a note's lines, in a [glyph panel](glyph-panel.md).
A book's text goes through the pager and the page drawer ([The page drawer](page-drawer.md)); a screen's text is a few short strings, or a sample of a book's text, and needs neither.
Both are laid out by the same face setting and the same line placer ([The face setting](face-setting.md), [The line placer](line-placer.md)).

The [menu drawer](menus.md#drawing-a-menu) and the [parts of a page](page-parts.md) that it stacks place their text with it.

## What it does

- **It styles a screen's own text** in a weight, regular or bold, and a slant, upright or italic, at the size nearest a number of pixels that the fonts image has (`StyleAt()`).
  `ScreenText::kInterface` selects the image's dedicated `ui` face when present.
  Otherwise the screen uses the default sans family, falling back to the reader's typeface if necessary.
  Where the image has no italic for the text, the text is upright.
  A style is the number that the face setting gave the text's face, the height of a line, and where the baseline is in it.
  The setting may give the number to another face later, so a screen asks for its styles each time it is drawn.
- **It styles the lines above and below a book's page** with `PageChromeStyle()`.
  They use the smallest interface size when available, otherwise the smallest size of the reader's typeface.
- **It styles a sample of the book** at the size that the reader chose (`ReadingStyle()`).
  That text is in the serif or the sans as the reader chose, whatever typeface the open book's body is in.
  To the face setting, it is in a face that nothing is known about, which is always in the typeface the reader chose.
  Text that names no face would be in the other typeface in a book whose body is in a sans.
- **It places a line in a room**, the part of the page from a left edge to a right edge: from the left edge, from the right edge, or centered.
  It returns where the text went, so that the caller can keep other text away from it.
- **A line too long for its room** begins at the room's left edge.
  `Place()` cuts it off where its next glyph would cross the right edge.
  `PlaceShortened()` cuts it short at a character, leaves out the spaces before the cut, and ends it with an ellipsis; it places nothing where not even the ellipsis fits.
- **It breaks a text into lines at its spaces** (`PlaceLines()`), with as many words on a line as fit in the room, and as many lines as end above a given row.
  `CountLines()` returns how many lines that takes, for text that stands on the page's foot.
  It cuts a word that is too long for a line by itself off at the room's right edge.
  `LineEnd()` returns where one line ends, for a caller that keeps a long text's lines itself ([Prose](menus.md#prose)).
- **It lays out a paragraph as a page of a book has it** (`PlaceParagraph()`), for a sample of a book's text, such as the one on the menu's [Text page](book-menu.md#the-text-page).
  The paragraph setter that lays out the pages breaks its lines and its words ([The paragraph setter](paragraph-setter.md)), and the face setting answers what it answers for a paragraph about which the book says nothing: how its lines are aligned, as the reader chose, how high they are, and what a hyphen costs.
  Its caller lends the setter: the book viewer's page finder has one, which does nothing while the menu is open (`PageFinder::LendSetter()`).
  For a family with a runtime range the sample asks the paragraph source for the chosen size, using its line height and baseline when available.
  A sample outside the source's coverage falls back as a whole to the installed reading face.
  The labels and controls still use the screen faces.
  With no setter, as while the viewer has given up the memory that it lays out pages in, the paragraph has plain lines, as `PlaceLines()` places them.

A text's width counts its glyphs' pictures from its first glyph's pen to the end of its last picture, so a text placed from the right edge touches that edge.

## Its limits

- **A text to shorten**: `PlaceShortened()` reads at most 160 bytes of a text, and shortens a longer one whether or not it fits.
  A caller that reads a text out of a book provides one byte more than that (`MenuDrawer::kLinePartRoom`), so that a text that the room cuts short still ends with an ellipsis.
- **Breaking lines**: except in a paragraph laid out as a page's, it breaks lines only at spaces, with no hyphens.
  One style covers a whole call.
- **Work**: each call does its work at once, with no steps.
  It measures a line again for each word on it, and a text to shorten at most ten times, so it is for a screen's few short texts and not for a book's.
- **Flash**: about 3.3 KB, as compiled for the device.

## Tests

`tests/unit/ui/screen_text_test.cpp` places text in a made-up fonts image and checks where each glyph goes.
It covers a line from either edge of its room and centered in it, a line and a word too long for their room, a text shortened to the pixel and at a whole character, the lines that end above a row, and each weight at each size.
It checks the dedicated interface styles and the page chrome's style separately from the reading sample.
Without an interface face it checks that a screen's own text is in the sans, and a book's text in the typeface that the reader chose, in a book whose body is in a serif, in a sans, or not yet known, and that an image with no sans has all of it in the reader's typeface.
It lays out paragraphs with a setter, and checks that their lines are aligned as the reader chose, with a paragraph's last line never widened, that a word is broken where the hyphenation table breaks it, that a glyph that reaches past its line is not cut off, and where the lines stop.
`e2e.DrawnPages` draws the screens that use it and compares their pixels with a baseline ([Drawn pages and screens](drawn-pages.md)).
