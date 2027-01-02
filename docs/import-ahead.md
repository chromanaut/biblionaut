# Importing chapters ahead

The [book viewer](book-viewer.md) can show a chapter only after the importer has written the chapter into the book's [bundle](bundle.md).
A long chapter takes an X4 several seconds to import, and a reader who turns to a chapter that is not imported yet has to wait at least for its start.
So the viewer imports the other chapters of the book while the reader reads a page.

`ImportAhead` (`books/import_ahead.h`) does this work in *runs*.
A run begins when the viewer allocates the importer, and imports one chapter after another.
It ends when the viewer frees the importer, or takes the importer over because the reader is waiting for a chapter.

The chooser examines one chapter record per step.
The viewer can [yield to input](architecture.md#time-budgets) between steps as it searches, imports, reopens the bundle, and finds the chapter on screen.

Four classes share the work:

- **The viewer** decides when to import, and manages the screen and its own memory.
- **[`ImportAheadChooser`](import-ahead-chooser.md)** chooses the chapters.
  First comes the *chapter shown*, the chapter of the page on the panel, which needs an import if only [its start](chapter-import.md#the-start-of-a-chapter) is imported.
  Then come the chapters after it, and then the chapters before it.
- **[`ShelfImporter`](shelf-importer.md)** imports a chapter in steps.
  The viewer has only one, and also uses it for a chapter that the reader is waiting for ([Foreground imports](foreground-import.md)).
- **`ImportAhead`** connects the other three, and decides how a press affects the run.

## Constraints

A run must delay the reader's next press as little as possible.
Two things make that difficult:

- **Memory.**
  A device without PSRAM, such as the X4, has too little memory for both the importer and the buffers with which the viewer lays out and draws pages ([Sharing page memory with the importer](import-memory.md)).
  During a run on such a device, the importer has that memory, and the viewer can show only one other page, the *kept page*.
  This is the next page, if the viewer has already drawn it and written it into the memory of the panel's controller ([Writing a page ahead](glyph-panel.md#writing-a-page-ahead)).
  A page with a [picture box](page-pictures.md#boxes-and-bitmaps) cannot be the kept page, because the viewer has to read the rows of a box again while the panel shows the page, through buffers that the importer now has.
  A device with PSRAM has enough memory for both, so the viewer can show any page during a run.
- **The bundle.**
  The importer adds chapters to the bundle from which the viewer reads the pages.
  The viewer can read the bundle between two steps of the importer, except while the importer commits a chapter, which takes a few steps for most books ([Adding a chapter](bundle.md#adding-a-chapter)).

## How a run proceeds

The viewer imports ahead while the panel is idle, no press is waiting, and the viewer has finished [preparing the next page](page-preparation.md).
If the next press could end the import, the viewer also waits until the reader has stayed on the page for a while ([Imports that wait](import-ahead-chooser.md#imports-that-wait)).
The viewer then calls `Step()` in each turn of its loop, and does what the result requires:

| Result | The viewer |
|---|---|
| `kMore` | does its other work |
| `kAllocate` | allocates the importer, after it frees the memory of the pages on a device without PSRAM. If the importer does not fit, the viewer records the failure (`Failed()`) and calls `End()` |
| `kImported` | passes the bundle to the page finder, which may have been waiting for the chapter just imported |
| `kEnd` | calls `End()` |
| `kReopened`, `kUnreadable`, `kReseat` | goes on after a run ([Ending a run](#ending-a-run)) |

1. `Step()` reads the records of the chapters that the chooser names, until the chooser finds a chapter to import.
   The viewer still has all of its memory.
2. `Step()` returns `kAllocate`, and the run begins.
3. Each call to `Step()` runs the importer until the deadline that the viewer passes.
   In a build that parses on a second core, it returns earlier if the importer has to wait for that core ([The job executor](architecture.md#the-job-executor)).
4. Once the chapter is imported, `Step()` returns `kImported`, and then looks for the next one.
   The importer keeps the EPUB open between the two chapters.
   With PSRAM, the viewer first prepares the next page, if that page is in the chapter just imported.
   If the reader has turned to another chapter, the chooser starts again from there.

The run ends when no chapter is left to import, or when an import fails.
It also ends, instead of going on to another chapter, in three cases in which the viewer has pages to prepare first:

- The viewer has shown the kept page, and has no page ready for the next press.
- Without PSRAM, the page shown is the last of its chapter, and the run has imported the next chapter.
  The viewer needs its memory to prepare the first page of that chapter.
  The next run has to open the EPUB again, but Down from the page shown can show the next one at once.
  During the [tour](book-tour.md), which turns no page until the import is finished, the run does not end early for this.
- The run has imported the rest of the chapter shown.
  The [page finder](page-finder.md), which lays out the pages, still has only the start of the chapter open, and opens the whole chapter after the run.

If an import fails, the viewer shows no note, because the failure does not affect the page shown.
The chooser skips that chapter until the reader opens a book again.
It skips every chapter if the reason applies to the whole book, such as a full card, or after more than `kMostFailed` failures.
If the reader turns to a chapter that was skipped, the viewer still tries to import it.

## A press during a run

The viewer passes `Press()` the kind of page that a press requests, and does what the response requires:

| Response | When | The viewer |
|---|---|---|
| `kWait` | The importer is committing a chapter, or the bundle is being opened again. | keeps the press, goes on calling `Step()`, and calls `Press()` again in the next turn |
| `kPass` | The viewer has the memory for its pages, or there is no run. | handles the press as usual |
| `kShowKept` | The press requests the kept page. | shows it |
| `kContinue` | The press needs the chapter that the run is importing. | takes over the importer with `HandOver()`, and shows the page once enough of the chapter is imported |
| `kRelease` | The press needs the memory that the importer has. | calls `End()`, and handles the press as usual once the bundle is open |

After `kPass` and `kShowKept`, the import is paused.
With PSRAM, the viewer continues it as soon as it has prepared the next page, because a press that ends the run discards a paused import too.
Without PSRAM, the viewer continues it under the conditions under which it begins one.

A press needs the chapter that the run is importing in two cases:

- The press turns to the next chapter, and the run is importing that chapter.
  `ImportAhead` recognizes this case only if the chooser began its search at the chapter shown.
  If the kept page has since led the reader into another chapter, `Press()` returns `kRelease`.
- The press turns to a page of the chapter shown that the viewer has to lay out, and the run is importing the rest of that chapter.

The importer goes on from where it is, so the reader waits only for the part that is left.
If the page is near the beginning of a long chapter, the importer stops as soon as it has enough for the page, and a later run imports the whole chapter.

On a device with PSRAM, `Press()` returns only `kWait` or `kPass`, because the viewer always has the memory for its pages.
The page finder then looks for the page that the press requests.
If it reaches the chapter that the run is importing, the viewer takes over the importer as it does after `kContinue`.
If it reaches another chapter that is not imported, the viewer ends the run, because it needs its only importer for that chapter.

After `kRelease`, the importer discards its work on the current chapter, and a later run imports the chapter from its beginning.
The viewer accepts this loss, because the reader would otherwise have to wait for a chapter that the press does not need.
The viewer also has to open the chapter shown again, which takes several reads of the card.
For example, Up and the menu have these costs on the last page of a chapter, while the viewer imports the next chapter.

## Ending a run

A run ends in the order below.
The order matters on a device without PSRAM, where the importer and the pages use the same memory.

1. `End()` frees the importer, which gives the bundle's file back to the [book shelf](book-shelf.md), the class that opens bundles.
2. `End()` calls the viewer's function that allocates the memory for the pages again.
   If that fails, the viewer stops working until the device restarts, because it can no longer show a page.
3. If the shelf has closed the bundle, because a commit or the opening of the bundle's file failed, `End()` returns `kReopen`.
   The viewer calls `Reopen()`, and `Step()` then opens the bundle and returns `kReopened`.
   If it cannot open the bundle, it returns `kUnreadable`, and the viewer shows a note instead of a page.
   This step comes after the second because opening a bundle also allocates memory.
4. The viewer passes the bundle to the page finder again (`PageFinder::Book()`).
5. If the page finder no longer has the chapter shown open and no press is waiting, the viewer starts a search for the page shown and calls `Reseat()`.
   `Step()` then returns `kReseat` until the finder has opened the chapter, or has failed to, and the viewer calls `CancelSearch()`.
   After that, the viewer can prepare the pages around the page shown.

The page finder closes the chapter shown in two cases: on a device without PSRAM, to free its memory for the run, and on any device if it has only the start of the chapter open.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='ImportAhead.*'
```

The `ImportAhead` tests in `tests/unit/reader/shelf_importer_test.cpp` use a simulated card and the real shelf importer, without a viewer.
`tests/unit/reader/book_viewer_import_ahead_test.cpp` tests runs in the viewer: the pages that it shows and the chapters that it imports when a press, sleep, or the library interrupts a run.
