# Saving reading progress

The [book viewer](book-viewer.md#where-a-book-was-left) tells `reader::ReadingProgress` when a page has reached the panel.
A tour leaves the reader's place and settings alone.

## Keeping a place

The [displayed page](displayed-page.md) supplies the chapter and its first line.
The drawer supplies the position in the source.
Only a page of text in an open bundle with a known source can replace a pending place.
A note or a page whose first block the drawer could not read leaves the previous place and deadline alone.

The [shelf](book-shelf.md) keeps that position in memory.
Each eligible page sets a new deadline half a second ahead.
Until then a pending save keeps the device awake without requiring the viewer to run continuously.

## Saving

When the viewer can save, it checks the same deadline during ordinary reading and while waiting for [panel recovery](panel-recovery.md).
Changing books, leaving for the library and going to sleep can force a save before the deadline.
A forced save also checks for changes to the [settings](settings.md) when there is no pending place.

The shelf saves the reading position first.
The settings keeper then considers the current book, size, typeface, alignment and the choices it keeps itself.
Each decides whether it needs to write.
When the reader retries the card, the viewer discards the old deadline along with the shelf and keeper's old card state.

## Checks

The `BookViewer` place and settings tests exercise delayed and forced saves, tours and card failures.
The panel failure test checks both files after the next page fails to appear and checks that the same save does not repeat.
