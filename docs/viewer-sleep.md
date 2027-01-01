# Sleep in the book viewer

`reader::ViewerSleep` (`reader/viewer_sleep.h`) shows the *sleep screen*, which stays on the panel until the device wakes, and then puts the panel to sleep.
It controls each step from the request for sleep until the panel's controller is asleep.

When the application requests sleep, the [book viewer](book-viewer.md#going-to-sleep) first shows the page that it is preparing, or cancels the import for it.
It then abandons an import ahead, and saves the reading position and the settings.
It also drops the waiting presses, so that none of them can replace the page that the reader sees.
Then it calls `ViewerSleep::Begin()`.

## Choosing the screen

In the settings, the reader chooses the book's cover, a band over the page shown, or a plain page.
The [sleep drawer](sleep-drawer.md) draws the screen.
In some cases `ViewerSleep` needs another step, or shows the plain page instead:

- **The band** needs the glyphs of the page shown.
  The panel's list may hold something else, such as the menu or the next page.
  To make room for the band's typeface, the [page finder](page-finder.md) may also have to release typefaces that the page uses.
  In both cases the viewer first draws the page again.
  If that fails, or if no page of text is open, `ViewerSleep` shows the plain page.
- **The cover** can need many turns of the loop.
  If the drawer cannot make it, `ViewerSleep` shows the plain page.
- **The cover with an empty battery**: `ViewerSleep` always shows the plain page.
  The message for an empty battery can need more lines than the usual message, so the cover could need a size that the [picture cache](picture-cache.md) does not hold.
  The drawer would then decode the cover and write it to the card, and the battery could fail during the write.

Before the drawer draws the cover or the plain page, the finder releases all the typefaces if the fonts image holds more than `PageFinder::kKeptFaces`.

## The refresh

The band uses the refresh of a page turn, because most of the page does not change.
The cover and the plain page use the refresh for a new page.
`ViewerSleep` waits until the glyph panel has also added the grays, because the screen stays on the panel until the device wakes.
It then calls `core::Display::Sleep()` in each turn of the loop until the controller is asleep.

If the panel fails, `Step()` returns `kPanelFailed`, and the device sleeps without restarting the panel ([Panel recovery](panel-recovery.md#restarting)).

## Tests

```
./build/host/tests/reader_tests --gtest_filter='SleepDrawer.*:BookViewer.*Sleep*'
```
