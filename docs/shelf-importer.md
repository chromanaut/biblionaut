# The shelf importer

The [book shelf](book-shelf.md) opens a book's [bundle](bundle.md), and the [book importer](book-importer.md) writes chapters into it.
`ShelfImporter` (`books/shelf_importer.h`) connects the two.
It does one of two things for the [book viewer](book-viewer.md), in steps:

- **Import a chapter** into the bundle that the shelf has open.
- **Make a bundle** for a book that has none, or whose bundle the viewer cannot use (`BookShelf::ToBeMade()`).

The viewer has one `ShelfImporter`.
[`ForegroundImport`](foreground-import.md) uses it when the reader is waiting, and [`ImportAhead`](import-ahead.md) uses it when the reader is not.
These two classes decide when to import, and the viewer shows the notes and manages its memory.

## Importing a chapter

1. `ShelfImporter` checks the EPUB size at the path the shelf listed.
   It fails if an importer with other import rules (`kImportTextRules`, `kImportVersion`) made the bundle, because a bundle must not mix chapters imported under different rules.
   The viewer makes such a bundle again only when it opens the book again.
2. In the next step, the importer opens the EPUB and checks that it matches the bundle ([Adding chapters to an existing bundle](book-importer.md#adding-chapters-to-an-existing-bundle)).
   The viewer can handle input after each file open and each step of the directory search.
   If the shelf has already compared the checksum of the EPUB's directory, the importer compares only the length.
   The viewer must therefore not start storage again while a book is open.
3. `Step()` returns `kLending`.
   In the next step, the shelf opens the bundle's file for update, and lends the file to the importer.
   In a foreground import, the viewer first closes the [page finder](page-finder.md), which reads the same bundle.
   The viewer can handle input before the importer reads the language from the file.
   It can resume with the same file or return it without reading.
4. The importer reads the paths, then yields before it reads the spine entry.
   It imports the chapter and commits it.
5. `ShelfImporter` updates the [book progress](book-progress.md), and [saves the locations of contents entries](contents-places.md) in the chapter.
   If something interrupts this step, the chapter stays committed.
   After closing the contents cache, the importer yields so the viewer can check for input and time before reopening the bundle.

`ImportNext()` queues another chapter with the same open EPUB and bundle, skipping steps 1 to 3.
The next `Step()` reads the spine entry so the search cannot start another read after its slice ends.

If the reader is waiting for a page, the caller can pass a `WantedStart`, which states how much of the chapter that page needs.
The importer then imports only [the start of a long chapter](chapter-import.md#the-start-of-a-chapter).
The chapter still counts as not imported, and an import ahead later imports all of it.
`StopAfter()` shortens an import of a whole chapter that has already begun.
It does nothing if the `WantedStart` counts from an element's id, because the importer may have passed that element already.

### Reading the bundle during an import

Other code can read the bundle through the shelf between two steps, except while `Committing()` returns true.
Until the commit, the importer only appends the chapter's segment behind the committed data, and no record in the bundle refers to the segment.
The page finder reads the bundle in this way during an import ahead.

## Making a bundle

`ShelfImporter` opens the EPUB, reads its package, and makes the bundle at the path that the shelf expects ([Naming a bundle](book-shelf.md#naming-a-bundle)).
It creates the bundle folder if necessary.
The viewer can check for input and elapsed time after parsing the package, preparing the folder, and creating the empty file.
If the viewer cancels before creation or creation fails, `End()` leaves any previous bundle in place.
The new bundle has no chapters, and the viewer then opens the book in the usual way.

## Allocating the importer

The caller allocates the importer with `Allocate()`, because it may first have to free its own memory ([Sharing page memory with the importer](import-memory.md)).
The import of a chapter needs the importer from its first step.
The making of a bundle needs it only after `ShelfImporter` has found the EPUB.
If the importer is missing, `Step()` returns `kNeedsImporter`.

## Ending the work

`End()` frees the importer and returns the file to the shelf.
The result for the bundle depends on the commits:

- **The importer finished every commit that it began**: the shelf opens the file for reading again, and the bundle stays open.
  This includes an import that the caller abandoned before its commit.
- **A commit was interrupted or failed**: the bundle may have changed on the card in a way that the shelf has not read.
  The shelf closes the bundle, `End()` returns true, and the caller must call `BookShelf::BeginReopen()`.
- **A new bundle is not finished**: `End()` removes the file.

## Failures

After a failure, `Why()` returns the reason:

| Reason | Cause |
|---|---|
| `kNoEpub` | The EPUB is not on the card, or another file is at its path. |
| `kOtherRules` | An importer with other import rules made the bundle. |
| `kNoMemory` | The importer does not fit in the free memory. The caller reports this with `Fail()`. |
| `kTooLarge` | The book needs more memory than the importer has. |
| `kCardFull` | The card has no room for the bundle. |
| `kCardFailed` | There is no card, or it failed a read. Importing a chapter fails only after a second failed read. |
| `kFailed` | Any other failure. |

`kCardFailed` is separate from `kNoEpub` because a failed read may succeed the next time, but every import needs the EPUB.
After `kCardFailed`, [`ImportAheadChooser`](import-ahead-chooser.md#chapters-that-could-not-be-imported) skips only the chapter that failed.
After `kNoEpub`, it chooses no more chapters of the book.

`ShelfImporter` logs the EPUB, the result, and the duration of each import.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='ShelfImporter.*'
```

`tests/unit/reader/shelf_importer_test.cpp` makes bundles on a simulated card with the real book importer, and steps `ShelfImporter` as the viewer does.
It checks that the viewer can cancel or resume before the first read without borrowing the file twice.
