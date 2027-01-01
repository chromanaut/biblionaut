# The sleep drawer

`reader::SleepDrawer` (`reader/sleep_drawer.h`) draws the screen that the device shows while it sleeps, for the [book viewer](book-viewer.md).
The viewer decides which screen to show, has the panel show what the drawer drew, and puts the panel to sleep ([Going to sleep](book-viewer.md#going-to-sleep)).

## The screens

Each screen tells the reader how to wake the device.
The cover and the band show the line `Asleep. Hold the power button to wake.` across the bottom.
The library and its other tabs show the same line when the device sleeps there, so the line is in a file of its own (`settings/asleep_line.h`).
The plain page has `Asleep` as its title and ends with the same instruction.
On the PaperS3, a short press wakes the device, so all three screens say `Press the power button to wake.` ([The panel and the buttons](panel-and-buttons.md#sleep)).

When the application [switches the device off because its battery is empty](power.md#switching-off-when-the-battery-is-low), the line is `Battery empty. Charge the device, then hold the power button to start.`, with `press` in place of `hold` on the PaperS3.
The plain page then has `Battery empty` as its title.
The viewer then shows the plain page in place of the cover ([Choosing the screen](viewer-sleep.md#choosing-the-screen)).

- **The book's cover**: the picture that the book's package names as its cover (the bundle records it, [The bundle](bundle.md)), as large as fits above the line at the page's foot, with its own proportions, centered across the page and in the height above the line.
  A cover smaller than the room is enlarged, each new pixel a blend of the two nearest old ones ([Pictures](pictures.md#scaling)), so that every cover fills the width of the page's text or the room above the line.
  A gap of a thirty-second of the room above the line keeps the cover off the line.
- **A band over the page**: a band across the foot of the page that the panel's list holds, in which the line stands, in bold and centered.
  The drawer leaves out of the page whatever reaches the band.
  It also leaves out the battery's charge above the page, which would soon be wrong, and keeps the book's title.
- **A plain page**: "Asleep" as its title, then the book's title, which chapter is open and how many the book has, and how to wake the device, drawn as a note is ([Drawing a menu](menus.md#drawing-a-menu)).

## Drawing the cover

The cover takes many turns, and the viewer calls the drawer once in each (`Step()`).
The drawer gives the deadline to [PagePictures](page-pictures.md#memory-and-work), which can return earlier while it waits for a worker.

The drawer first reads the bundle's records of the book's pictures to find the cover, 32 in a step (`kCoverRecordsPerStep`), with the same `CoverSearch` as the library ([Covers in the library](library-cover.md#where-it-comes-from)).
It then draws the line, and has `PagePictures` fit the cover to the room ([Page pictures](page-pictures.md)).
The first time, that makes the cover from the EPUB and stores it in the [picture cache](picture-cache.md).
At a later sleep the cover comes from the cache, and the EPUB stays closed.
Another margin gives the cover another size, so the drawer makes the cover once for each margin at which the device sleeps, and the cache keeps them all.
Once the cover is made, the viewer logs how, as it does for a page's pictures, and the drawer places the cover above the line (`PlaceCover()`).

It draws the plain page instead, and logs why, where no book with pictures is open, the book has no cover, the page has no room for the cover, or the cover cannot be made.

## Its limits

- **Making the cover** takes the memory for making a picture, about 106 KB ([Page pictures](page-pictures.md)).
  A cover from the cache takes about 4.5 KB.
- **Flash**: about 6 KB, as compiled for the device.

## Tests

`tests/unit/reader/sleep_drawer_test.cpp` draws each screen into a glyph panel, from bundles and EPUBs that the test writes.
It checks that:

- the drawer makes the cover as wide as the page's text, and places it and the line and nothing else;
- on the panel, a wide cover and a tall one are each centered across the page and in the height above the line, and the tall one ends the gap's height above the line;
- a step reads no more than 32 pictures' records, and the drawer finds a cover after them;
- making the cover takes many steps with no time to spare, and one with enough time;
- the drawer finds the cover of an earlier sleep, at each of two margins, and reads nothing of the EPUB for it;
- the drawer begins no cover where no book is open or the book has no pictures;
- it draws the plain page, and logs why, for a book with no cover, a cover that is not a picture, and a page with no room;
- it looks for the cover from the first picture again at the next sleep, where another book is open;
- the plain page is, glyph for glyph, the note that names the book and the chapter that are open, and neither where no book is open;
- the band adds its line to the page and leaves the page's glyphs above it.

`tests/unit/reader/empty_battery_test.cpp` checks what the screens say when the battery is empty ([Screens](screens.md#an-empty-battery)).

`tests/unit/ui/menu_drawer_test.cpp` checks that the band leaves out the battery's charge and keeps the book's title.

The book viewer's tests check which screen the viewer shows, when, and with which refresh, and the pixels of the cover ([The book viewer](book-viewer.md#tests)).
