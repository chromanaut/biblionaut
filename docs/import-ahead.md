# Importing chapters ahead

`reader::ImportAhead` (`reader/import_ahead.h`) coordinates a run of chapter imports while the reader reads.
It shares the [shelf importer](shelf-importer.md) with the [book viewer](book-viewer.md).
One importer can keep the EPUB open between chapters, and a page turn can take over an unfinished chapter.

## A turn

The viewer decides when the panel, page preparation, and waiting presses leave time to import.
It gives `Step()` the chapter shown, whether the reader has used the spare page and a deadline.
The run reads the chapter records that the [chooser](import-ahead-chooser.md) requests, with a check of the deadline between records.
It starts the first chapter and returns `kAllocate` so the viewer can [lend the importer its page memory](import-memory.md) if necessary.
The viewer remembers any page that the panel can show without that memory.

Later turns advance the importer until the deadline, a failure, or a completed chapter.
The importer and the reopening of the bundle both use the [shared loop for a turn](architecture.md#the-job-executor).
The viewer gives the importer that same deadline so it can yield between XML events.
A wait for a parser job ends the turn, leaving the worker to wake the loop.
A press can take over an import already in progress.
Between chapters the run keeps the EPUB and the bundle file open.
If the reader has used the spare page, the run ends before another chapter so the viewer can prepare pages again.
The run also ends once it has imported the rest of the chapter shown, of which only [the start](chapter-import.md#the-start-of-a-chapter) was imported (`ForRestOf()`).
The viewer needs its page memory back at that point, because it could prepare no page past the start before.

## A press

The viewer decides whether the press needs the spare page, advances a chapter, or asks for something else.
`Press()` decides what the importer can do.

- A commit or a reopen has exclusive use of the bundle.
  The request waits.
- With its page memory available the viewer can navigate while the import pauses.
  A search that reaches the same chapter takes over the importer.
- With its memory on loan the viewer can still show a page that it has written ahead.
  It can also take over the chapter being imported when the chooser identifies it as the next chapter from the one shown.
  While the run imports the rest of the chapter shown, Down past the page written ahead takes over that import too, because the page that it shows needs the whole chapter.
  Other requests need the page memory back.

`HandOver()` leaves the importer with the viewer.
A chapter that finishes in the foreground counts as a foreground import.

## Ending a run

`End()` frees the importer before asking the viewer to restore page memory.
Stopping between chapters abandons no chapter.
Failure to restore the pages stops the viewer before it can use the missing buffers.
After a failed commit the shelf must reopen the bundle, and presses continue to wait until that finishes.
The viewer reconnects the page finder.
If the finder closed the chapter shown to free its memory, the finder opens it again in steps, and the viewer then prepares the pages around the page shown.
The finder lays out no page while it opens the chapter, so its pager is free for those pages.

## Tests

`tests/unit/reader/shelf_importer_test.cpp` runs the `ImportAhead` suite against a simulated card and the real shelf importer.
It covers a paused chapter, the rest of the chapter shown, takeover, stopping between chapters, a failed commit, reopening, and a failed memory restoration.
`tests/unit/reader/book_viewer_import_ahead_test.cpp` checks the pages shown, the records on the card, and the counts when a press, sleep, or the library interrupts the work.
