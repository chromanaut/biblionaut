# Page preparation

The [book viewer](book-viewer.md) chooses when a page can be prepared.
The [page finder](page-finder.md) keeps the layouts of the pages before and after the one shown.
`reader::PagePreparation` (`reader/page_preparation.h`) tracks the drawing of the next page and the chapter's page count.
It uses the same finder, pictures and panel as a requested page.

## Drawing the next page

The first drawing step copies the lines from the finder and starts the viewer's usual renderer.
From then until the drawing is taken or discarded, the finder [keeps the faces](page-finder.md#the-faces-of-a-page-drawn-ahead) that the drawing is in.
Later turns finish the text and pictures, then offer the drawing to the panel.
A panel that declines a write ahead still leaves a complete drawing for the viewer to use.
Only a completed write can supply the spare page while an import borrows the page memory.

If the drawer cannot read the page's chapter again, preparation discards the drawing, and the finder forgets the page and closes the chapter.
The viewer then prepares nothing more until the next press, which finds and draws the page from the beginning.
So neither the list nor the panel's spare plane ever holds part of a page as if it were the whole.

A press takes the drawing at whatever stage it reached.
If the reader requests that page the viewer finishes it in the foreground, including any pictures or panel write in progress.
Otherwise the drawing is discarded.
In either case the glyph list can no longer be assumed to match the page on the panel.
The viewer checks this before drawing the sleep band.

## Saved counts

Before drawing the first footer for a chapter, the viewer asks the finder for its [pagination key](pagination-key.md).
Preparation uses that key to load the [page index](page-index.md) one step per turn.
A press that abandons the drawing cancels the lookup.
The viewer checks a reliable page against the restored boundaries before using its number, including when it draws the next page ahead.
A disagreement starts a new count with the same key so a successful recount can replace the bad record.
A miss or a read error falls back to counting.
Without a key the viewer counts in memory only.

Reaching the end of an initial count schedules one save.
A restored count and the temporary starts found while filling gaps need no save.
The viewer gives input, due reading-position saves and preparation of the next page priority over index writes.
A save gets one step per idle turn and can continue while the menu or the [library](screens.md#the-library) waits for input.
Before sleep the viewer saves reading progress first and finishes any pending index save before putting the panel to sleep.
If the write fails, the viewer logs the failure once and keeps the count available for the current chapter and layout.

The index and the live count share one 4 KB array of page starts.
Preparation keeps the EPUB path and index entry from the lookup so the save still targets the original file if the shelf opens another book.
When the reader changes books or layouts, preparation hides the old numbers immediately, even if the chapter number stays the same.
It cancels an unfinished lookup or count, but lets a completed count finish saving.

If the reader reaches another chapter, book or layout during a save, the viewer shows the page without waiting for the write.
The first footer can lack a page number.
Once the save succeeds or fails, the viewer can reuse the array to look up the new count in idle turns.
Before checking for a replacement card, the viewer cancels outstanding index work and closes the file.
The old card can then lack the new count.

## Counting

Once the finder has freed its pager, preparation counts from the chapter's start or fills gaps in the saved page starts.
It pauses after the budget for one displayed page and resumes when another page is shown.
If a new number belongs on the next page, preparation discards its drawing and keeps the layout.
The page on the panel stays as it was.

On a miss the first pass must reach the end of the chapter before the viewer can show any numbers.
Once the count is complete, a failed read or an unavailable face while filling a gap pauses only that lookup.
The viewer keeps the total and every known start, including the part of the gap it already filled.
It leaves an unknown number blank and waits until it shows another page before looking for missing starts again.
The new page determines which starts it needs, so a jump does not force it to finish the previous lookup.

If the pager successfully lays out a page but contradicts a known boundary, the viewer stops using the count.
It also discards a prepared drawing that carries a number from that count.
If the count came from the card, preparation starts again from the chapter's first line.

## Sections that span documents

`SectionPages` [combines the page starts](section-pages.md) after preparation has a count for the open document.
On a hit, `RestoreSectionStep` tries saved counts for the rest of the section before drawing the first footer.
The viewer allows 30 ms across all the neighboring documents so that reading a second document's directory and saved page starts can take more than one 20 ms turn.
It checks the deadline before each step, so a read already in progress can finish after the deadline.
If time runs out or a page needs layout, the viewer draws the page with the number blank.
Idle turns use the remaining count budget for the displayed page to finish this work.
When the total becomes available, preparation can discard a drawing made ahead without a number.

A page turn can interrupt a count of another document and keep its completed pages.
An import or sleep releases the temporary reader and any index operation it holds.
A change of book or layout or a recount also discards the remembered contributions to section totals.

## Tests

The `PagePreparation` tests in `tests/unit/reader/page_finder_test.cpp` check the count budget, reuse of a layout, and that the finder keeps the faces of a page drawn ahead.
The tests in `tests/unit/reader/page_count_test.cpp` check partial stretches, changes of target, and inconsistent page boundaries.
The viewer's drawing, numbering, sleep and import tests cover interruptions and the pages that reach the panel.
Run `build/host/tests/reader_tests --gtest_filter='BookViewer.*PageIndex*:BookViewer.*SavedSectionCounts*'` to check saved numbers, recovery and [timing spans](viewer-work-timing.md).
