# The parts of a page

The reader's own pages, such as a menu's lists, a page of controls and a note, are made of a few parts: a title bar, rows, sliders, the foot of a long list, and the hints over a row of buttons.
`reader::PageParts` (`reader/page_parts.h`) draws those parts, `reader::PageLook` (`reader/page_look.h`) states every size and gap in them, and the menu drawer stacks them into pages ([Drawing a menu](menus.md#drawing-a-menu)).
A book's page is not made of them: the page drawer draws it ([The page drawer](page-drawer.md)).

## The layers

Each layer uses only those above it in this table.

| Layer | Where | What it does |
|---|---|---|
| Pixels | `GlyphPanel` | Draws glyphs, rectangles of ink and pictures on the panel ([The text viewer](text-viewer.md)) |
| Shapes and text | `reader/shapes.h`, `ScreenText` | Lines, outlines, a minus and a plus, as rectangles; and lines of text ([The text of a screen](screen-text.md)) |
| Look | `PageLook` | The styles of a page's text, and every size and gap, each with a name |
| Parts | `PageParts` | A title bar, a row with its slider, a foot, the hints |
| Pages | `MenuDrawer` | A list, a page of controls, a note, a caption, a band, the lines around a book's page |

There is no tree of objects that outlives a drawing.
A page is drawn in one call, and again as a whole after each change, so such a tree would only take RAM.

## The look

`PageLook` works out a page's measures once, from the height of a line of the page's text and of its title.
Those two follow from the page's width, so the pages look alike on every panel.
It is the one place that states a measure: `rowPad`, the space above and below a row's text, is the same in a list, on a page of controls and in the count of rows that fit on a page.

To change a size or a gap everywhere, change its line in `reader/src/page_look.cpp`.
`e2e.DrawnPages` then shows every page that moves, on five devices ([Drawn pages and screens](drawn-pages.md)), and the same change rewrites that baseline.
Two gaps that happen to be equal, such as those above a note's text and above a sample, have a name each, so that one can change without the other.

## Places

Each part has a struct of places: `TitleBarPlaces`, `RowPlaces`, `SliderPlaces`, `FootPlaces` and `HintPlaces`.
It works out once where each piece of the part goes, from the look and from where the part itself goes.

- The part's **height** comes from it, such as `RowPlaces::Height()`, by which the drawer divides a list into pages before it has any row's text.
- The part's **drawing** comes from it: `PageParts::PlaceRow()` places the label at `labelTop`, the line under the row at `lineTop`, and so on.
- What a **finger** touches comes from it: a row's touch area runs from `top` to `bottom`, and a slider's from `from` to `to`.

So the three cannot disagree, and a part that grows takes its room and its touch area with it.

A slider has a minus and a plus beside its track on a device with no row of buttons, unless its track would then be shorter than a line is high (`PageLook::leastTrack`).
Every panel that Biblionaut runs on has room for them.

## Adding a part

1. Name each of its sizes and gaps in `PageLook`.
2. Give it a struct of places that works out its pieces, its height and its touch area from the look.
3. Draw it in `PageParts` with the shapes and the text of a screen, at those places.
   Add a shape to `reader/shapes.h` where two parts would place the same rectangles.
4. Test the places in `page_parts_test.cpp`, and draw the part in each of its states on one of the screens that `e2e.DrawnPages` compares ([Drawn pages and screens](drawn-pages.md)).

## Its limits

- **RAM**: none outside a drawing.
  `PageParts` takes 180 bytes of the stack while a page is drawn, 172 of them the look.
- **Flash**: about 3.4 KB for the parts, the look and the shapes, as compiled for the device.
- **Work**: a part is drawn at once, with no steps.
  Its rectangles are few and small beside the glyphs of a page of text.

## Tests

`tests/unit/reader/page_parts_test.cpp` checks the shapes pixel by pixel, and the look's limits on margins and on the thickness of lines.
It checks that each part ends where its pieces do, that a row is as high wherever it is, that a label and a value are in the middle of a row with room for two lines, that a slider's knob stays within its track, and that a slider leaves out its buttons where they do not fit.
The menu drawer's tests check the pages made of the parts ([Actions and menus](menus.md#tests)).
`e2e.DrawnPages` compares every part, in every state, with a baseline on five devices' panels ([Drawn pages and screens](drawn-pages.md)).
