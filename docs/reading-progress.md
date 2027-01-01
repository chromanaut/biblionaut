# Saving reading progress

`reader::ReadingProgress` (`reader/reading_progress.h`) decides when the [book viewer](book-viewer.md#where-a-book-was-left) saves the reader's place and settings.
It waits for `kSaveAfterUs` after a page reaches the panel, so that a reader who turns several pages quickly causes only one write to the card.
On a [tour](book-tour.md), the viewer saves nothing.

## Keeping a place

When a page has reached the panel, the viewer calls `Keep()`.
The [displayed page](displayed-page.md) supplies the chapter and the page's first line, and the [page drawer](page-drawer.md) supplies the position in the source.
The [shelf](book-shelf.md) keeps this place in memory, and `Keep()` sets a new deadline for the save.

`Keep()` ignores a note, and a page whose source position the drawer does not know.
The previous place and its deadline then stay.

The device sleeps lightly only after the save.

## Saving

The viewer checks the deadline while it shows a page, a footnote, or the menu, while it [imports a chapter that the reader is waiting for](foreground-import.md), and during [panel recovery](panel-recovery.md).
It saves once the deadline has passed and the panel is idle or has failed.
While the importer commits a chapter, the viewer waits, because nothing else may write to the card.

The viewer does not wait for the deadline before it opens another book, shows the library, or sleeps.
It then also saves [settings](settings.md) that changed without a page turn.

`Save()` works in this order:

1. The shelf saves the place, if it has changed.
2. [`SettingsSession::SaveBook()`](settings.md#when-the-viewer-reads-and-saves-them) saves the open book and the reader's settings, if any have changed.

The viewer then saves the [reading statistics](reading-stats.md#saving-totals) if they are due.

If the card fails to save the place, `Save()` still clears the deadline, so that the device can sleep lightly.
The shelf keeps the place, and tries again at the next save, up to `kMostPlaceTries` times.
When the reader retries the card, the viewer discards the deadline and the place, because they belong to the previous card.

## Tests

The `BookViewer` tests in `tests/unit/reader/book_viewer_places_test.cpp` and `tests/unit/reader/book_viewer_settings_test.cpp` check when the viewer saves, and what it does if the card fails.
