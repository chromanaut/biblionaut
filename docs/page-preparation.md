# Page preparation

The [book viewer](book-viewer.md) chooses when a page can be prepared.
The [page finder](page-finder.md) keeps the layouts of the pages before and after the one shown.
`reader::PagePreparation` (`reader/page_preparation.h`) tracks the drawing of the next page and the chapter's page count.
It uses the same finder, pictures, and panel as a requested page.

## Drawing the next page

The next page can be the first page of the next chapter.
The viewer then loads that chapter's saved count before the first drawing step, so the page shows its number.
The first drawing step copies the lines from the finder and starts the viewer's usual renderer.
From then until the drawing is taken or discarded, the finder [keeps the faces](page-finder.md#the-faces-of-a-page-drawn-ahead) that the drawing is in.
Later turns finish the text and pictures, then offer the drawing to the panel.
The viewer passes the same deadline to drawing and to [making pictures](page-pictures.md#memory-and-work).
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

The viewer neither loads nor makes a count for a chapter of which only [the start](page-finder.md#the-start-of-a-chapter) is imported.
Reaching the end of an initial count schedules one save.
A restored count and the temporary starts found while filling gaps need no save.
The viewer gives input, due reading-position saves, and preparation of the next page priority over index writes.
A save gets one step per idle turn and can continue while the menu or the [library](screens.md#the-library) waits for input.
Before sleep the viewer saves reading progress first and finishes any pending index save before putting the panel to sleep.
If the write fails, the viewer logs the failure once and keeps the count available for the current chapter and layout.

The index and the live count share one 4 KB array of page starts.
Preparation keeps the EPUB path and index entry from the lookup so the save still targets the original file if the shelf opens another book.
When the reader changes books or layouts, preparation hides the old numbers immediately, even if the chapter number stays the same.
It cancels an unfinished lookup or count, but lets a completed count finish saving.

If the reader reaches another chapter or book during a save, the viewer shows the page without waiting for the write.
After a change of size, face, or margin the page waits for it, within the same second as for [the count](#the-page-that-holds-a-line).
The first footer can lack a page number.
Once the save succeeds or fails, the viewer can reuse the array to look up the new count in idle turns.
Before checking for a replacement card, the viewer cancels outstanding index work and closes the file.
The old card can then lack the new count.

## The page that holds a line

The count says where each page begins as Down shows the chapter from its first line.
The viewer could begin a page elsewhere: up from a place or from a chapter's end, about a line in another layout, or at the place where a book was left.
The pages after it could then stay out of step with the counted ones to the end of the chapter.
So for each of these requests the viewer shows the counted page that holds the line, or for Up the line above (`CountedGoal()`).

`BeginPage()` and the page laid out ahead for Up use the count of the open chapter directly.
Where the finder has to open the chapter or the layout has changed, `AlignStep()` does the work in turns before the pager lays out the page:

- It loads the chapter's saved count, unless another count still has to be saved from the array that both use.
- After a change of size, face, or margin it finishes that save first, and where the chapter has no saved count, it counts up to the line.
  It then goes on to the end of the chapter, so that the page can show its number.
  It stops after one second (`kCountFirstUs`), or after 0.2 s (`kJudgeCountUs`) if at the rate so far it would not get there in that second.
  So in a long chapter the page appears sooner, without its number.
  Only this change makes the reader wait for a count.
  A page turn, a change of chapter, and the opening of a book use a count if there is one, and otherwise show the page as they would without it.
- If the count then knows the page, the finder searches again for that page.
  Otherwise the page begins with the line that the viewer asked for, and the count goes on in idle turns.

After such a change the viewer keeps the line for which it looked, as long as the page shown holds it (`LineToKeep()`).
The next change looks for the same line, so trying several sizes does not move the reader back a page each time.
Pages in the history keep the lines they had, and an entry of the contents still begins its page with its heading.

## Counting

Once the finder has freed its pager, preparation counts from the chapter's start or fills gaps in the saved page starts.
It fills them up to the end of the page laid out ahead, because that page's number depends on where the page ends.
When Down fills pages one after another, the page laid out ahead supplies that start itself.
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
On a hit, or after a count that [the page waited for](#the-page-that-holds-a-line), `RestoreSectionStep` tries saved counts for the rest of the section before drawing the first footer.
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
The tests in `tests/unit/reader/page_count_test.cpp` check partial stretches, changes of target, inconsistent page boundaries, and where the page that holds a line begins.
The viewer's drawing, numbering, sleep, and import tests cover interruptions and the pages that reach the panel.
Run `build/host/tests/reader_tests --gtest_filter='BookViewer.*PageIndex*:BookViewer.*SavedSectionCounts*'` to check saved numbers, recovery, and [timing spans](viewer-work-timing.md).
