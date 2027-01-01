# The text of a screen

`ui::ScreenText` (`ui/screen_text.h`) measures the text of the reader's own screens, such as labels and notes, and places it in a [glyph panel](glyph-panel.md).
The [menu drawer](menus.md#drawing-a-menu) and the [parts of a page](page-parts.md) use it.

The text of a book goes through the pager and the [page drawer](page-drawer.md), which lay it out in steps.
A screen has only a few short strings, so `ScreenText` lays out each of them in one call.
It uses the same [face setting](face-setting.md) and [line placer](line-placer.md) as a book's page.

## Styles

A style is the face setting's number for a face, the height of a line, and the position of the baseline in the line.
The face setting can later give that number to another face, so a screen must request its styles each time it draws.

| Function | For | Face |
|---|---|---|
| `StyleAt()` | labels and notes, regular or bold, upright or italic | the interface face, or else the default sans, or else the reader's typeface |
| `PageChromeStyle()` | the header and the footer of a book's page | the smallest size of the interface face, or else of the reader's typeface |
| `ReadingStyle()` | a sample of a book's text | the typeface and the size that the reader chose |

`StyleAt()` uses the nearest size in the fonts image, and upright text if the image has no italic.

`ReadingStyle()` follows the reader's choice even if the open book sets its body in a sans.
In such a book, the face setting exchanges the two typefaces for text that names no font.
`ReadingStyle()` therefore describes its text as text in an unknown font, for which the face setting always uses the reader's typeface.

If the interface face lacks some characters of a label, `ScreenText` places them as separate stretches, for which the reading fonts can supply a face.
It passes the words of scripts that need shaping, such as Arabic, to the book shaper if the firmware has one ([Fonts](fonts.md)).

## One line

A line goes in a *room*, the horizontal space between a left and a right edge.
It can begin at the left edge, end at the right edge, or be centered.
`Place()` and `PlaceShortened()` return where the text went, so that the caller can keep other text away from it.

If a line is too long, it begins at the left edge, even if it is centered or right-aligned:

- `Place()` leaves out each glyph that would cross the right edge.
- `PlaceShortened()` ends the text with an ellipsis after as many characters as fit, and removes the spaces before the ellipsis.
  If the ellipsis alone does not fit, it places nothing.

The width of a text ends at the right edge of its last bitmap, and not at the end of the last glyph's advance.
Right-aligned text therefore touches the edge of its room.

## Several lines

`PlaceLines()` breaks a text at its spaces, puts as many words on each line as fit, and stops at the last line that ends above a given row.
It does not hyphenate, and it cuts off a word that is too long for a line.
`CountLines()` returns how many lines a text needs, for text that ends at the bottom of a page.
`LineEnd()` returns where one line ends, for a caller that stores the lines of a long text itself ([Prose](menus.md#prose)).

## A sample of a book

`PlaceParagraph()` lays out a paragraph as a page of a book would, for the sample on the menu's [Text page](book-menu.md#the-text-page).
It uses the [paragraph setter](paragraph-setter.md) that lays out pages.
The sample therefore has the same line breaks, hyphens, line height, and alignment as a paragraph that the book does not style.

The caller provides the setter.
The book viewer borrows it from its page finder, which is idle while the menu is open (`PageFinder::LendSetter()`).
If the viewer has freed the memory for laying out pages, there is no setter, and `PlaceParagraph()` places the sample as `PlaceLines()` does.

If the reading fonts can draw the chosen size on demand, the sample uses a face of exactly that size.
If that face does not cover the whole sample, the sample uses the installed face.

## Limits

- `PlaceShortened()` reads at most `kMostShortenedBytes` of a text, and shortens every longer text, even if it would fit.
  A caller that copies text out of a book must therefore copy at least one byte more than that (`MenuDrawer::kLinePartRoom`).
  Otherwise a text that the copy cuts off would have no ellipsis.
- One call uses one style.
- Each call does all of its work before it returns.
  `PlaceLines()` and `CountLines()` measure a line again for each word on it, and `PlaceShortened()` measures a long text at most ten times, so use them only for short texts.

## Tests

```
./build/host/tests/ui_tests --gtest_filter='ScreenText.*'
```

`tests/unit/ui/screen_text_test.cpp` places text in a generated fonts image, and checks the position of each glyph.
`e2e.DrawnPages` compares the pixels of the screens that use `ScreenText` with a baseline ([Drawn pages and screens](drawn-pages.md)).
