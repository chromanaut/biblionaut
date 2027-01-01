# The sleep drawer

`reader::SleepDrawer` (`reader/sleep_drawer.h`) draws the screen that the device shows while it sleeps.
It draws into the list of the [glyph panel](glyph-panel.md).
[`ViewerSleep`](viewer-sleep.md) chooses the screen, and shows it on the panel.

## The screens

Each screen tells the reader how to wake the device.
If the application [switches the device off because its battery is empty](power.md#switching-off-when-the-battery-is-low), the screen states this, and tells the reader to charge the device.
`settings/asleep_line.h` contains these messages for the book viewer and the library, with different wording for a device that wakes at a short press ([The panel and the buttons](panel-and-buttons.md#sleep)).

- **The book's cover**, with the message in a line below it.
  The drawer makes the cover as large as the room between the page's margins and the line allows, enlarges a small cover, and keeps its proportions.
- **A band over the page**, with the message in bold.
  The drawer leaves out the parts of the page that the band would touch.
  It also leaves out the battery's charge above the page, because that would soon be wrong.
- **A plain page**: a [note](menus.md#drawing-a-menu) with the title of the book, the number of the chapter, and the message.

## Drawing the cover

The cover can take many turns, so the viewer calls `Step()` in each turn:

1. `CoverSearch` looks for the cover in the bundle's records of pictures, a few records in each step ([Covers in the library](library-cover.md#the-source-of-a-cover)).
2. The drawer places the line at the bottom of the page.
3. [`PagePictures`](page-pictures.md) makes the cover.

`PagePictures` stores the cover in the [picture cache](picture-cache.md), so at the next sleep it does not open the EPUB.
The size of the cover depends on the margin, so each margin needs a cover in the cache.

When the cover is ready, the viewer logs how long it took, and calls `PlaceCover()`.

If the book has no cover, or if the cover cannot be made or does not fit, the drawer logs the reason and draws the plain page instead.
If no book with pictures is open, `BeginCover()` returns false, and the caller draws the plain page.

## Memory

To make a cover from the EPUB, `PagePictures` needs the same memory as for any other picture ([Page pictures](page-pictures.md#memory)).
A cover from the cache needs much less.

## Tests

- `tests/unit/reader/sleep_drawer_test.cpp` draws each screen from bundles and EPUBs that the test writes.
- `tests/unit/reader/empty_battery_test.cpp` tests the messages for an empty battery ([An empty battery](screens.md#an-empty-battery)).
- `tests/unit/reader/book_viewer_sleep_test.cpp` tests which screen the viewer shows, and with which refresh.
