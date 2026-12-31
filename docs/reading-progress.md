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

The viewer checks the deadline while a page or the menu is up, while it [imports a chapter at a press](foreground-import.md), and while it waits for [panel recovery](panel-recovery.md).
It saves once the deadline has passed and the panel is at rest or has failed.
While the importer commits a chapter, the viewer writes nothing else to the card, and saves after the commit.
Changing books, leaving for the library, and going to sleep can force a save before the deadline.
A forced save also checks for changes to the [settings](settings.md) when there is no pending place.
A save that the card fails clears the deadline, so the device may rest, and the shelf keeps the place for the next forced save, a stated number of times ([The book shelf](book-shelf.md)).

The viewer checks for a [statistics save](reading-stats.md#saving-totals) after the reading position and settings.

The shelf saves the reading position first.
Reading progress passes the book path, layout, family name, and available sizes to `SettingsSession::SaveBook()`.
The session maps the displayed size to a step, preserves any temporary overrides separately, and collects the device choices.
The session saves the family name only after the reader has chosen a typeface, and otherwise keeps the saved role and name.
So it preserves a preference for a family that the fonts image lacks, and does not save the image's default family as a choice.
The shelf and settings keeper each decide whether to write.
When the reader retries the card, the viewer discards the old deadline along with the old card state in the shelf and settings session.

## Checks

The `BookViewer` place and settings tests exercise delayed and forced saves, saves while the menu is open and during an import, tours, and card failures.
The panel failure test checks both files after the next page fails to appear and checks that the same save does not repeat.
