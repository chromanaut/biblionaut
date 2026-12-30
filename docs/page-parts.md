# The parts of a page

The reader's own pages, such as menus, pages of controls, and notes, consist of a few parts: tabs, a title bar, headings, rows, sliders, a foot, and button hints.
`ui::PageParts` (`ui/page_parts.h`) draws the parts, and `ui::PageLook` (`ui/page_look.h`) states every size and gap in them.
The menu drawer arranges the parts on a page ([Drawing a menu](menus.md#drawing-a-menu)).
The [page drawer](page-drawer.md) draws the pages of a book, which do not use these parts.

## The layers

Each layer uses only the layers above it in this table.

| Layer | Code | Responsibility |
|---|---|---|
| Pixels | `GlyphPanel` | Draws glyphs, rectangles, and pictures on the panel ([The glyph panel](glyph-panel.md)) |
| Shapes and text | `ui/shapes.h`, `ScreenText` | Draws lines, outlines, and the signs minus and plus as rectangles, and lines of text ([The text of a screen](screen-text.md)) |
| Look | `PageLook` | Names the styles of a page's text, and every size and gap |
| Parts | `PageParts` | Draws one part |
| Pages | `MenuDrawer` | Draws a list, a page of controls, a note, a caption, a band, or the header and footer of a book's page |

There is no tree of widgets.
A screen draws its whole page again after each change, so a tree would only use RAM.

## The look

`PageLook` calculates every measure from the height of a line of the page's text and of its title.
Those heights follow from the width of the page, so a page has the same proportions on every panel.

To change a size or a gap everywhere, change its line in `ui/src/page_look.cpp`.
`e2e.DrawnPages` then lists the pages that changed, and you rewrite its baseline in the same change ([Drawn pages and screens](drawn-pages.md)).
Two gaps that happen to be equal, such as `aboveNoteText` and `aboveSample`, have separate names, so that you can change one of them alone.

## Places

Each part has a struct of places, such as `TitlePlaces` or `RowPlaces`.
The struct calculates the position of every piece of the part from the look and the position of the part.
Three things use the result:

- **The height of the part**, such as `RowPlaces::Height()`.
  The menu drawer uses it to divide a list into pages before it has the text of any row.
- **The drawing**: `PageParts::PlaceRow()` places the label at `labelTop`, and the line under the row at `lineTop`.
- **The touch area**: a row's area extends from `top` to `bottom`, and a slider's track from `from` to `to`.

The three therefore always agree.
If you make a part higher there, its drawing and its touch area follow.

## Tabs, titles, and headings

**Tabs** are across the top of the page, and name the screens between which the reader can switch.
Each has an equal part of the width, and a page has at most `PartSpots::kMostTabs`.
The tab of the screen shown is white on black, because `PlaceTabs()` draws its name in black and then inverts the tab (`GlyphPanel::Invert()`).
If the [mark](menus.md#a-menu) is on the tabs (`PageTabs::marked`), that tab also has an outline inside its edges.

**A title bar and a heading** have the same pieces: a bold title, a detail at the right, and a line below.
The title bar names the page, and a heading names the group of rows below it.
A heading can be white on black, and is then slightly less tall, because it has the same space above its text as below it.
If the title is too long, `ScreenText` shortens it to leave room for the detail.
A title bar can also have a detail at its left (`PageTitle::before`), such as Back.
The title is then in the middle of the page, or between the two details if it does not fit there.

**A detail** is a few words, such as a count, the order of a list, or Back.
If a tap on the detail does something, the page sets `PageDetail::part`, and `PageParts` underlines the detail.
An underlined detail therefore always responds to a tap.

## Rows

**A row** (`PageRow`) has a label, up to two more lines below it, and a value at the right.
If the row opens a list or a page (`opens`), the mark `›` follows the value.
A row that a finger chooses (`touch`) is at least as high as `PageLook::touchRow`, or twice as high if it is `tall`.
A row can also have the height of more lines than it has (`lines`), so that all rows of a list are equally high.
In both cases, the content is in the middle of the row.

**A switch** at the right end of a row shows whether a setting is on (`switchOn`).
An on switch has a black track and a white knob at the right.
An off switch has an outlined track and a black knob at the left.
A switch does not change the height of its row.
If the row also opens a list or a page, the switch has its own touch area on a page for a finger, so that a tap on the switch does not open anything.
A thin gray line separates the area from the rest of the row.
In any other row, a tap on the switch selects the row.

**A bar** below the text shows a percentage, such as how much of a book the reader has read.
If the percentage is not known, `bar` is true and `percent` is empty, and the row leaves the space blank.

**A picture** at the start of a row, such as the cover of a book, is in the middle of a space that is as high as the row's content.
The width of the space is two thirds of its height.
The size of the space does not depend on the picture, so a picture never makes a row higher.
A screen can get the size of the space before it makes the picture (`PicturePlaces::RoomIn()`, `MenuDrawer::PictureRoom()`).
A thin gray line surrounds the picture, because the edges of a picture can be as white as the page.
While a picture is not ready (`RowPicture` without a size), the line surrounds the empty space.
A row without a picture can leave the space blank (`RowPicture::blank`), so that its text lines up with the other rows.
The picture is a [bitmap](page-pictures.md#boxes-and-bitmaps) in memory that the screen provides (`GlyphPanel::UseBitmaps()`).

**A slider** is below everything else in the row.
On a page for a finger, it has a minus and a plus beside its track, unless the track would then be shorter than `PageLook::leastTrack`.

## Touch areas

When `PageParts` draws a part that a finger can act on, it adds the part's touch area to the page's `ui::PartSpots` (`ui/part_spots.h`).
Each area has the kind of the part and a number:

| `PartSpots::Part` | Area | Number |
|---|---|---|
| `kTab` | the tab and the line below it | the tab |
| `kBack` | the left half of the title bar | |
| `kTitleDetail` | the detail at the right of the title bar, with a small margin | |
| `kDetail` | the right half of the heading | the row below the heading |
| `kEarlier`, `kLater` | the left and the right half of the foot | |
| `kRow` | the row, across the whole page | the row |
| `kSwitch` | the right end of the row, from the line beside the switch | the row |

If a detail is wider than half the page, its area is as wide as the detail.

`PartSpots` has room for `kMostRows` rows and `kMostAreas` other areas, which is enough for all tabs, Back, the title bar's detail, Previous, Next, one heading's detail, and one row's switch.
If the areas are full, `PageParts` draws a detail without the underline, because a tap on the detail does nothing.
It draws a switch without the gray line, because a tap on the switch acts on the row.

The input reports the position of a finger in thousandths of the page, from 0 to 1000.
`PixelUnder()` converts it to a pixel, and converts 1000 to the last pixel of the page.

## Adding a part

1. Name each of its sizes and gaps in `PageLook`.
2. Add a struct of places that calculates its pieces, its height, and its touch area from the look.
3. Draw the part in `PageParts` at those places.
   Add a function to `ui/shapes.h` if two parts would draw the same rectangles.
4. Test the places in `page_parts_test.cpp`.
   Draw the part in each of its states on one of the screens that `e2e.DrawnPages` compares.

## Tests

```
./build/host/tests/ui_tests --gtest_filter='Shapes.*:PageLook.*:PageParts.*'
```

`tests/unit/ui/page_parts_test.cpp` tests the shapes, the look, and the places.
`tests/unit/ui/controls_test.cpp` tests the touch areas, and the [menu drawer's tests](menus.md#tests) test whole pages.
`e2e.DrawnPages` compares screens made of the parts with a baseline, on several devices' panels.
