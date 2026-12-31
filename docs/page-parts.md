# The parts of a page

The reader's own pages, such as a menu's lists, a page of controls, and a note, are made of a few parts: tabs, a title bar, headings, rows, sliders, the foot of a long list, and the hints over a row of buttons.
`ui::PageParts` (`ui/page_parts.h`) draws those parts, `ui::PageLook` (`ui/page_look.h`) states every size and gap in them, and the menu drawer stacks them into pages ([Drawing a menu](menus.md#drawing-a-menu)).
A book's page is not made of them: the page drawer draws it ([The page drawer](page-drawer.md)).

## The layers

Each layer uses only those above it in this table.

| Layer | Where | What it does |
|---|---|---|
| Pixels | `GlyphPanel` | Draws glyphs, rectangles of ink, and pictures on the panel ([The glyph panel](glyph-panel.md)) |
| Shapes and text | `ui/shapes.h`, `ScreenText` | Lines, outlines, a minus, and a plus, as rectangles; and lines of text ([The text of a screen](screen-text.md)) |
| Look | `PageLook` | The styles of a page's text, and every size and gap, each with a name |
| Parts | `PageParts` | Tabs, a title bar, a heading, a row with its picture, its bar, and its slider, a foot, the hints |
| Pages | `MenuDrawer` | A list, a page of controls, a note, a caption, a band, the lines around a book's page |

There is no tree of objects that outlives a drawing.
A page is drawn in one call, and again as a whole after each change, so such a tree would only take RAM.

## The look

`PageLook` works out a page's measures once, from the height of a line of the page's text and of its title.
Those two follow from the page's width, so the pages look alike on every panel.
It is the one place that states a measure: `rowPad`, the space above and below a row's text, is the same in a list, on a page of controls, and in the count of rows that fit on a page.

To change a size or a gap everywhere, change its line in `ui/src/page_look.cpp`.
`e2e.DrawnPages` then shows every page that moves, on five devices ([Drawn pages and screens](drawn-pages.md)), and the same change rewrites that baseline.
Two gaps that happen to be equal, such as those above a note's text and above a sample, have a name each, so that one can change without the other.

## Places

Each part has a struct of places: `TabPlaces`, `TitlePlaces` (of a title bar and of a heading), `RowPlaces`, `PicturePlaces`, `BarPlaces`, `SliderPlaces`, `FootPlaces`, and `HintPlaces`.
It works out once where each piece of the part goes, from the look and from where the part itself goes.

- The part's **height** comes from it, such as `RowPlaces::Height()`, by which the drawer divides a list into pages before it has any row's text.
- The part's **drawing** comes from it: `PageParts::PlaceRow()` places the label at `labelTop`, the line under the row at `lineTop`, and so on.
- What a **finger** touches comes from it: a row's touch area runs from `top` to `bottom`, and a slider's from `from` to `to`.

So the three cannot disagree, and a part that grows takes its room and its touch area with it.

## Tabs, titles, and headings

**The tabs** name the screens that a page is one of, across the top of the page, each in an equal part of its width.
The tab of the screen shown is white on black: its name is placed in bold, and the whole tab is then inverted (`GlyphPanel::Invert()`).
All the names are on one baseline, and a name too long for its tab is cut short.
While the reader's mark is on the tabs (`PageTabs::marked`), the tab shown has an outline as thick as a marked row's, twice that thickness in from each of its sides, which is white on the black.
A page has at most 4 tabs (`PartSpots::kMostTabs`).

**A title bar and a heading** are the same part in two sizes: a title in bold, a detail at its right, and a line under both across the page.
The title bar is the title of the page, and a heading begins a group of the rows under it.
A heading can be white on black, as a tab is, down to the line under it (`PageParts::PlaceHeading()`).
It then has the same space above its text as below it, so it is a little less tall than a plain heading.
The title gives way to the detail: it is cut short a line's height before it.

**A detail** is a few words, such as a count, how a list is sorted, or Back.
Its page gives the part of the page that it is (`PageDetail::part`) where a finger acts on it, and it is then underlined.
So a line under a detail always means that a tap on it does something.

## Rows

**A row** has a label, up to two more lines under it, and a value at its right (`PageRow`).
After the value comes the mark `›`, on a row that opens a list or a page (`PageRow::opens`).
A row that a finger chooses (`PageRow::touch`) is at least as high as `PageLook::touchRow`, with everything that it shows in the middle.
It can be as high as a row with more lines than it has (`PageRow::lines`).
Its lines are then next to each other in the middle of that room, whichever of them are missing, and the value is in the middle too.

**A bar** under a row's text shows a percentage, such as how much of a book is read: the part up to it is black, and the rest is light gray.
It runs from the start of the row's text to where a label has to end, before the value.
A row can have room for a bar whose percentage is not known (`PageRow::bar`, `PageRow::percent`), and then has blank paper there.

**A picture** at the start of a row, such as a book's cover, is in the middle of a room as high as the row's content and two thirds as wide.
The text and the bar begin beside that room.
The room does not depend on the picture or on the text, so a picture makes no row higher, and a screen can ask for the size of the room before it makes the picture (`PicturePlaces::RoomIn()`, `MenuDrawer::PictureRoom()`).
A thin light line around the picture shows where a white one ends.
Until the picture is ready (`RowPicture` with no size), the same line goes around the whole room.
A row without a picture can keep the room blank (`RowPicture::blank`), so that its text begins where that of the rows with one does.
The picture is a [bitmap](page-pictures.md#boxes-and-bitmaps) in memory that the screen keeps (`GlyphPanel::UseBitmaps()`), and has the format of a glyph's picture.

**A slider** is below all of that.
It has a minus and a plus beside its track on a device with no row of buttons, unless its track would then be shorter than a line is high (`PageLook::leastTrack`).
Every panel that Biblionaut runs on has room for them.

## Where a finger acts

Each part that a finger acts on adds its areas to the page's `ui::PartSpots` (`ui/part_spots.h`) as it is drawn, each under a name (`PartSpots::Part`) and, where a page has several, a number.
A page has no areas but those that its parts added, wherever on the page they are.

| Name | Area | Number |
|---|---|---|
| `kTab` | The tab, with the line under it | Which tab |
| `kBack` | The right half of the title bar | |
| `kDetail` | The right half of the heading | Which row the heading is over |
| `kEarlier`, `kLater` | The left and the right half of the foot | |
| `kRow` | The row, across the whole page | Which row |

A detail longer than half the page has an area as long as itself.
No two areas of a page overlap.

A finger's place comes in thousandths of the page, from 0 up to and including 1000, since a panel whose coordinates run the other way reports its first pixel as 1000.
`PixelUnder()` turns it into a pixel, and keeps 1000 on the page's last pixel.

A page has room for 24 rows and 8 other areas (`PartSpots::kMostRows`, `kMostAreas`): 4 tabs, Back, Previous, Next, and the detail of one heading.
A detail that comes after the areas are full is drawn as one that a finger does not act on, with no line under it.

## Adding a part

1. Name each of its sizes and gaps in `PageLook`.
2. Give it a struct of places that works out its pieces, its height, and its touch area from the look.
3. Draw it in `PageParts` with the shapes and the text of a screen, at those places.
   Add a shape to `ui/shapes.h` where two parts would place the same rectangles.
4. Test the places in `page_parts_test.cpp`, and draw the part in each of its states on one of the screens that `e2e.DrawnPages` compares ([Drawn pages and screens](drawn-pages.md)).

## Its limits

- **RAM**: none outside a drawing.
  `PageParts` takes 208 bytes of the stack while a page is drawn, 200 of them the look.
  A screen keeps the areas of the page that it shows, 328 bytes.
- **Flash**: about 5.4 KB for the parts, the look, the shapes, and the areas, as compiled for the device.
- **Work**: a part is drawn at once, with no steps.
  Its rectangles are few and small beside the glyphs of a page of text.

## Tests

`tests/unit/ui/page_parts_test.cpp` checks the shapes pixel by pixel, and the look's limits on margins and on the thickness of lines.
It checks that the names of the tabs are as far from the page's top as from their line, and that a detail is on its title's baseline.
It checks that each part ends where its pieces do, that a row is as high wherever it is, that a row for a finger is no lower than its least height, that a row's lines and its value are in the middle of the room for them, whichever lines it has, that a bar is divided at its percentage, that a picture is in the middle of its room, that a slider's knob stays within its track, and that a slider leaves out its buttons where they do not fit.
The menu drawer's tests check the pages made of the parts ([Actions and menus](menus.md#tests)).
`tests/unit/ui/controls_test.cpp` checks the areas by themselves: their edges, an area over a row, a page with more areas than there is room for, and a finger at the page's far edge.
`e2e.DrawnPages` compares every part, in every state, with a baseline on five devices' panels ([Drawn pages and screens](drawn-pages.md)).
