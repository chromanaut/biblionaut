# Sleep in the book viewer

The [book viewer](book-viewer.md#going-to-sleep) finishes pending work that must reach the panel, abandons any import ahead, and saves the reading position and settings.
It drops queued presses so that the page on the panel remains the page to resume.
`reader::ViewerSleep` remembers the request through the final refresh and power-down.
A second request leaves the current step in progress.

## Choosing the screen

The [sleep drawer](sleep-drawer.md) draws the chosen screen.

- For a band, the list of glyphs must still hold the page shown.
  A menu, an import note, or work on another page can replace that list.
  Holding too many font faces can also prevent the drawer from adding the band safely.
  In either case the viewer tries to draw the page again once.
  A missing page or a failed redraw leads to a plain screen.
- For a cover, the drawer works over successive turns.
  The viewer logs the picture before the drawer places it.
  If the drawer cannot make or place the cover, it uses the plain screen.
- For a cover with the battery empty, `ViewerSleep` uses the plain screen and logs that.
  The message for an empty battery takes more lines than the usual one, so a cover above it would often have a size that the [picture cache](picture-cache.md) does not hold.
  The drawer would then decode the cover from the EPUB and write it to the card, which is no work to begin on an empty battery.
- For the plain screen, the finder releases any faces the drawer needs room for.

## Finishing the refresh

The band uses the panel's page turn refresh.
The cover and plain screen each start a fresh page.
`ViewerSleep` waits for the glyph panel to finish showing the screen before asking the display to sleep.
If power-down takes several turns, it continues without drawing the screen again.
The viewer handles panel failures and reports when the display has gone to sleep.
