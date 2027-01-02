# Foreground imports

`ForegroundImport` (`books/foreground_import.h`) runs an import for which the reader is waiting: a chapter that the next page needs, or the bundle of a new book.
It steps the same [shelf importer](shelf-importer.md) as an [import ahead](import-ahead.md).
Its results tell the [book viewer](book-viewer.md) when to allocate memory, when to stop reading the [bundle](bundle.md), and when the import is over.
The viewer controls the panel, and chooses the page to show afterward.

## Starting

The [page finder](page-finder.md#the-start-of-a-chapter) computes how much of a chapter the page needs.
For the first page of a long chapter, the reader therefore waits only for [its start](chapter-import.md#the-start-of-a-chapter).

If an import ahead is already importing the chapter, `TakeOver()` continues that import, and stops it when it has imported enough for the page.
If the page is at an element's id, the import continues to the end of the chapter, because the importer may have passed that element already.
`ForegroundImport` then measures the reader's wait from the press, not from the start of the import ahead.

## Memory and the note

For a chapter, the viewer allocates the importer immediately.
For a bundle, it waits until the shelf importer has found the EPUB (`Work::kAllocate`).
The viewer first tries to allocate the importer while it keeps the panel's buffers.
If that fails, it shows a note, and calls `NeedRoom()`.
It [frees the panel's buffers and tries again](import-memory.md) when the panel has received the note.

If the allocation succeeds, the viewer shows the note only after the reader has waited for a while (`NoteDue()`).
A note needs a separate refresh of the panel, so the viewer shows none for a short import.

Before the shelf lends the bundle's file (`Work::kLend`), the viewer closes the page finder, which reads the bundle.

## Saving the place during an import

If the reader's place is [due to be saved](reading-progress.md#saving), the viewer saves it between two steps of the import, when the panel is idle.
It does not save while the importer commits a chapter.

If the card rejects this write, the importer's next access to the bundle's file [can fail too](storage.md#writes-that-the-card-rejects).
The import then fails, and the viewer shows a note.
The viewer tries the import again when the reader opens and closes the menu.

## Ending

`End()` frees the importer, and then calls the viewer's function that allocates the memory of the pages again.
If that allocation fails, the viewer stops, because it cannot show a page without the memory.

If a commit was interrupted or failed, the shelf then opens the bundle again, in steps.
`Cancel()` does not stop these steps, because the viewer needs the bundle for any page that it shows next.

After that, the viewer looks for the page again, returns to an earlier page, shows a note about the failure, or sleeps.
If the import made a bundle, the viewer then opens the book in the usual way.

## Tests

The `ForegroundImport` tests in `tests/unit/reader/shelf_importer_test.cpp` cancel an import while the shelf opens the bundle again after a failed commit, and make the allocation of the pages' memory fail.
They also exhaust a slice during the final cache write and queue a press while the file closes.
The book viewer's tests cover the notes, the new bundles, and the page after an import.
