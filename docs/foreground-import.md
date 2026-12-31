# Foreground imports

A reader may be waiting for a chapter or for a new bundle.
`reader::ForegroundImport` coordinates that wait and shares one [shelf importer](shelf-importer.md) with [imports ahead](import-ahead.md).
The [viewer](book-viewer.md) keeps control of the display and the page to visit next.

## Starting and making room

The viewer passes on how much of the chapter the page needs, as the [page finder](page-finder.md#the-start-of-a-chapter) works it out, so for the first page of a long chapter the reader waits only for [its start](chapter-import.md#the-start-of-a-chapter).
Taking over a chapter in progress starts the wait timer at the press and keeps the work already done.
The importer then stops as soon as it has enough of the chapter for the page.
A new chapter needs the importer straight away.
A bundle needs it only after the shelf importer finds the EPUB.
Before the shelf lends the bundle for update, the viewer closes the finder.

If allocation fails beside the panel, the viewer shows a note before giving up the remaining page buffers.
The viewer [retries allocation](import-memory.md) once the panel has finished reading the note.
Otherwise a note is due only if the wait reaches the threshold and the viewer has yet to draw one.

If the place of the page shown falls due during a chapter's import, the viewer [saves it](reading-progress.md#saving) between the import's steps, once the panel is at rest.
The save has at most one file open at a time beside the importer's.
It waits while the importer commits the chapter.
A card that rejects this write also [finishes the bundle's file](storage.md#writes-that-the-card-rejects), if the importer has written to it since the last sync, so the import then fails as it does where the card rejects a write of its own.
The viewer shows the note for that failure, and imports the chapter once the reader has opened and closed the menu.

## Returning the bundle

Both kinds of import call `ShelfImporter::EndAndRestore()`.
The importer releases the file and its memory first.
The viewer then restores any borrowed page memory.
Failure here stops the viewer before it can use missing buffers.

An interrupted commit can leave the chapter records uncertain.
The shelf reopens the bundle in steps before the viewer uses it again.
Cancellation at this point changes what happens after recovery and lets the reopen finish.
The viewer decides whether to resume the search, return to a skipped or displayed page, show a failure note, or sleep.
A newly made bundle follows the usual book opening path.

## Checks

The `ForegroundImport` tests in `tests/unit/reader/shelf_importer_test.cpp` interrupt a failed commit during recovery and simulate a failed restoration after cancellation.
The viewer's import tests exercise real page turns, bundle creation, and notes.
