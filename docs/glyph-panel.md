# The glyph panel

`ui::GlyphPanel` (`ui/glyph_panel.h`) keeps a page as a list of its glyphs and shows it on the panel.
Every screen that draws with the fonts image uses it: the [book viewer](book-viewer.md), its [menus](menus.md) and notes, the library, and the [controls viewer](controls.md#the-controls-viewer).
`bn-pages` draws its pictures of pages with it too ([A chapter in pages](pages.md)).

It keeps no picture of the page.
From the list, it makes the page in bands as the panel requests them.

## The list of a page's glyphs

The code that lays out a page places each glyph with the position of its picture (`Place()`).
The list holds at most 3,072 glyphs, at 12 bytes each, or fewer where the owner sets a lower limit before the panel starts (`LimitPlacements()`).
On a page with more, the glyph panel leaves out the rest, and `LeftOut()` returns how many.

Normally the list records each picture's offset in the fonts image, so the glyph's face must stay held until the page is shown ([Reading the image](fonts.md#reading-the-image)).
When measured glyphs share one blank area, an optional glyph source can give the panel a handle at placement time, while the face and shaped glyph index are available.
The handle occupies the same four bytes as the offset.
The source resolves the list before the first band and keeps the pictures available through both passes until the panel clears the list.
During placement the panel reserves the next list entry before the source can borrow unused bytes at the end for extra glyph handles.
During resolution the source can borrow more of the same space for glyph pictures.
Both grow backward from the end and stay in place until the panel clears the page.
Later additions to the list must fit before the borrowed bytes.
If a source cannot supply a picture, the panel draws a hollow box in the measured bounds of the missing glyph.

The book viewer calls `EndPageText()` before adding page chrome or controls.
A glyph source can use `PageTextCount()` during resolution to identify that first part of the list, even after glyphs have been left out of the page (below).
Clearing the list clears the count.

## Rectangles

Besides glyphs, the list holds rectangles, from which the reader's screens and the lines on a book's page are drawn.
`PlaceInk()` fills a rectangle with a level of ink, from light gray to black: a line, a bar, or a block.
`Invert()` turns each pixel of a rectangle into its opposite, as everything placed before it left the pixel, so text placed first shows as paper on black.
What is placed afterward in an inverted rectangle is not inverted, and neither is a picture whose rows its owner supplies.
A rectangle needs no picture and none of its owner's bytes.
The list keeps it in pieces of at most 255 by 255 pixels, each of which takes the room of a glyph.

## Leaving things out of a page

Apart from an inverted rectangle, ink only darkens, so nothing placed on a page shows paper over a glyph.
To show something else across the foot of a page, the caller first calls `LeaveOutFrom()` with a row.
The glyph panel then leaves out every glyph that reaches that row or a row below it, and the rows of each rectangle and each picture from there down.
The book viewer's band does this when the device sleeps ([The book viewer](book-viewer.md#going-to-sleep)).
A caller can also mark glyphs that stop being true while the page stays on the panel (`MarkPassing()`), as the book viewer does with the battery's charge.
`LeaveOutPassing()` then leaves them out, wherever on the page they are.

## Rounded corners

A layout can ask `SafeHorizontalInset(top, height)` how many pixels to leave on each side of a horizontal band in reading orientation.
The glyph panel uses the corner radius that the display reports in `core::DisplaySize` and rounds the clearance up to a whole pixel at the end of the band nearest the top or bottom edge.
It returns zero for square corners and for bands outside the rounded corners.
The query leaves the page dimensions and drawing area unchanged.

## Showing a page

The panel receives the page as a picture with four levels of ink.
The glyph panel makes that picture one band of 16 rows at a time, as the panel requests them, rotated to the orientation in which the device is held for reading.
Where two glyphs overlap, the darker ink shows.

On a panel that shows four levels, as the X4's does, the panel first shows the page with every pixel that has any ink in black.
The panel then requests the bands again and marks the pixels with one level of ink and those with two, and the gray pass turns them light gray and dark gray ([Grays](panel-and-buttons.md#grays)); the drive voltages stay on between the two.
A page with no gray in it has no gray pass.
On a panel with two levels, a pixel with two or three of the three levels of ink is black.

The glyph panel chooses the refresh from how the page follows the one before it:

| The page | Its refresh |
|---|---|
| The first page | Full, or half where the owner says that the panel holds a whole picture (`StartWithHalfRefresh()`) |
| A page turned (`Change::kTurn`) | Fast, and every fifteenth one half (`kHalfEvery`) |
| The same page with more on it (`Change::kMore`) | Fast, and not counted toward the fifteen |
| Anything else, such as another chapter or book (`Change::kAnew`) | Half |

For a fast refresh, the panel writes only the new-image plane and drives only the pixels that change.
A half refresh clears the slight ghosting that each fast refresh leaves.
A fast refresh is correct only if the old-image plane holds what the panel shows, in black and white ([The panel's two planes](panel-and-buttons.md#the-panels-two-planes)).
After the gray pass, the old-image plane holds the pass's marks instead.
On the X4's panel, the firmware cannot always know what either plane holds after the drive voltages switch off (the X3's panel keeps both planes as they are).
So once a page is on the panel, the panel requests its bands once more and writes the page into the old-image plane wherever that plane may not hold it, from the page's list while the list is still there.
Only then is the panel free for the next page.
If the caller must show a page before then, the panel shows it with a half refresh.

A caller that wants something else can abandon a page whose refresh has not begun, by changing the list or with `GiveUp()`, and can have the panel skip the grays of a page that it has already shown (`Tick()` with `hurried`).
Nothing here waits: `Tick()` runs the panel's work until a given time and returns.

## Writing a page ahead

Once the panel has finished showing a page, the glyph panel can pass it a page to write into the new-image plane before the page's refresh (`Prepare()`, through `core::Display::Prepare()`).
When the caller then turns to that page, its refresh starts at once with nothing to write first.
The glyph panel passes the panel nothing to write ahead of the first page.
A page that the cadence shows with a half refresh is written ahead like any other, since a half refresh needs only the new-image plane.

The panel treats a page written ahead as a fixed picture until it shows that page.
If the list changes before then, the glyph panel passes the panel the new list as another picture, which the panel writes like any other, so the panel never shows what it wrote ahead for a different page.
If the caller requests a page while the panel writes it ahead, as a page turned or anew, the panel continues the writing from the band it had reached, starts the refresh after the last band, and writes no band twice.
The panel shows nothing while it writes a page ahead (`WritingAhead()`), so a request made meanwhile does not have to wait for the writing.
When the list changes, the glyph panel stops the writing (`core::Display::Abandon()`), and the panel accepts the next page at once.

## Its memory

`Start()` allocates about 40 KB for the X4's panel, most of it for the list.
`GiveBackMemory()` frees the list, its bands, and a picture's row, once the caller has waited until the panel is not writing a page from them.
A page whose refresh has already started finishes without them.
`TakeMemoryBack()` allocates them again.
The book viewer uses this pair to make room for the importer on a device without PSRAM.

## After the panel fails

After the panel fails (`core::Display::Failed()`), the glyph panel shows nothing until `StartAgain()` starts the panel again.
It keeps its memory and the list, and shows the next page with a full refresh, because the panel may show part of a page.

## Tests

The glyph panel's tests (`tests/unit/ui/glyph_panel_test.cpp`) run its refreshes through `hw::PlanePanel`, on a simulated panel that keeps its planes as the X4's panel does and that, like the X4, shows a wrong picture wherever a plane holds the wrong contents.
They check that:

- on panels of four levels and of two, rotated each of the four ways, every pixel shows the level of its ink, and the darker ink where two glyphs overlap;
- rectangles are filled and inverted where they were placed, and pictures drawn where they were placed, whichever way the panel is rotated, and the panel requests each row of a picture once per pass, in order;
- `LeaveOutFrom()` and `LeaveOutPassing()` leave out what they should and nothing else;
- only bands that reach a rounded corner need an inset;
- a glyph source resolves a page's glyphs once for both passes, and its borrowed bytes stay in place until the panel clears the page;
- a fast refresh turns a page after writing only the new-image plane;
- a half refresh shows a page anew, and every fifteenth page turned, after writing only the new-image plane;
- turning a page leaves no trace of the previous page after a gray pass, after the drive voltages switch off at the end of a fast refresh, and after a page whose grays were skipped;
- a half refresh shows a page correctly when the old-image plane was emptied before the panel wrote it again;
- the panel reports the times measured from a button press;
- a page written ahead starts its refresh first, with nothing written before it;
- a page turned to before the panel has written any of it ahead, part way through, or after its last band, is written once, into the new-image plane alone, and the panel times only the bands it writes after the request;
- a page requested anew part way through writing it ahead is written once too, into the new-image plane alone;
- the panel writes ahead the page turn that the cadence shows with a half refresh, and starts that refresh first;
- when the list changes after a page was written ahead, the panel writes the page again and shows the list as it now is;
- when the list changes while the panel writes a page ahead, the panel writes no more of that page;
- `GiveBackMemory()` frees the memory once a page's refresh has started, the page finishes without it, and `TakeMemoryBack()` allocates it again to show another page;
- the panel writes nothing ahead of the first page, or while another page is being shown;
- after the panel fails, it starts again with the same list and shows the next page with a full refresh.

`e2e.BookViewer` adds up the ink in the pictures that the simulated panel saves: a page of text must hold exactly the ink that `bn-font info` reports for each of its letters.
