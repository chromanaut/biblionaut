# Page preparation

The [book viewer](book-viewer.md) chooses when a page can be prepared.
The [page finder](page-finder.md) keeps the layouts of the pages before and after the one shown.
`reader::PagePreparation` (`reader/page_preparation.h`) tracks the drawing of the next page and the chapter's page count.
It uses the same finder, pictures and panel as a requested page.

## Drawing the next page

The first drawing step copies the lines from the finder and starts the viewer's usual renderer.
Later turns finish the text and pictures, then offer the drawing to the panel.
A panel that declines a write ahead still leaves a complete drawing for the viewer to use.
Only a completed write can supply the spare page while an import borrows the page memory.

A press takes the drawing at whatever stage it reached.
If the reader requests that page the viewer finishes it in the foreground, including any pictures or panel write in progress.
Otherwise the drawing is discarded.
In either case the glyph list can no longer be assumed to match the page on the panel.
The viewer checks this before drawing the sleep band.

## Counting

Once the finder has freed its pager, preparation counts from the chapter's start or fills gaps in the saved page starts.
It pauses after the budget for one displayed page and resumes when another page is shown.
A change of layout or book resets the count.
If a new number belongs on the next page, preparation discards its drawing and keeps the layout.
The page on the panel stays as it was.

The first pass must reach the end of the chapter before the viewer can show any numbers.
Once the count is complete, a failed read or an unavailable face while filling a gap pauses only that lookup.
The viewer keeps the total and every known start, including the part of the gap it already filled.
It leaves an unknown number blank and waits until it shows another page before looking for missing starts again.
The new page determines which starts it needs, so a jump does not force it to finish the previous lookup.

If the pager successfully lays out a page but contradicts a known boundary, the viewer stops using the count.
It also discards a prepared drawing that carries a number from that count.

## Tests

The `PagePreparation` test in `tests/unit/reader/page_finder_test.cpp` checks the count budget and reuse of a layout.
The tests in `tests/unit/reader/page_count_test.cpp` check partial stretches, changes of target, and inconsistent page boundaries.
The viewer's drawing, numbering, sleep and import tests cover interruptions and the pages that reach the panel.
