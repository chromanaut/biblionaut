# Page preparation

While the reader reads a page, the [book viewer](book-viewer.md) prepares the next one, so that the next press only has to show it.
`reader::PagePreparation` (`reader/page_preparation.h`) tracks two parts of this work:

- **The drawing of the next page**, including its pictures and the panel's memory.
- **The count of the chapter's pages**, from which the line below a page gets the page's number.
  The viewer also uses the count to choose where a page begins.

The [page finder](page-finder.md) lays out the pages, and keeps the layouts of the pages before and after the page shown.
The viewer decides in each turn of its loop which work comes next.

## Drawing the next page

The next page passes through the stages of `DrawnAhead`:

1. The viewer draws its text, with the same code as for a page that the reader has requested.
2. [`PagePictures`](page-pictures.md#steps) makes its pictures.
3. The panel writes the page into its controller's memory, if it accepts a [page ahead](glyph-panel.md#writing-a-page-ahead).
   If it does not, the drawing stays ready in the viewer's memory.

The drawing uses the only glyph list, pictures, and bitmaps that the viewer has.
So while the viewer prepares the next page, this memory does not match the page on the panel.
The viewer checks this (`ListMatchesPage()`) before it draws the sleep band over the page shown, and draws the page again if necessary.

When it receives a press, the viewer takes the drawing at its current stage (`Take()`).
If the press requests that page, the viewer completes the drawing and shows it.
Otherwise it discards the drawing.

If the viewer cannot read the chapter while it draws the page, `PagePreparation` discards the drawing, and the finder closes the chapter.
The viewer then prepares nothing until the next press, and the panel never shows an incomplete page.

## Counting

To count the pages of a chapter, the page finder lays out every page from the chapter's first line.
`PagePreparation` starts this after the next page is ready, in turns in which the viewer has nothing more urgent to do.
It counts for a limited time while one page is on the panel (`kCountPerPageUs`), and continues after the viewer shows another page.
Pages have no numbers until the count has reached the end of the chapter.

In a long chapter, `PageCount` keeps the start of only every second to sixteenth page ([The page index](page-index.md)).
`PagePreparation` then lays out the pages near the page shown again, to find the missing starts.
If that fails, it pauses, keeps the count, and leaves the unknown numbers blank until the viewer shows another page.

In two cases, `PagePreparation` discards the drawing of the next page, and the viewer draws that page again:

- The count has found the number of the page, but the drawing does not show this number.
- A page that the finder has laid out contradicts the count, and the drawing shows a number from that count.

## Saved counts

The card keeps the count of each chapter in the [page index](page-index.md).
A count is valid only for one layout, which the finder's [pagination key](pagination-key.md) identifies.
Without a key, `PagePreparation` keeps the count only in memory.

- **Loading.**
  Before the viewer draws the first page of a chapter, it loads the count, in steps.
  It then compares the counted pages with the page that the finder has laid out.
  If they differ, `PagePreparation` counts the chapter again, and replaces the saved count.
  If the card has no count, or fails, `PagePreparation` counts the chapter.
- **Saving.**
  The viewer saves each new count once.
  It saves the reading position and prepares the next page first, and then calls `SaveStep()` in each idle turn, also while the menu or the [library](screens.md#the-library) is open.
  Before sleep, it completes the save.
  If the card fails, `PagePreparation` logs the failure and does not try again.

`PagePreparation` has only one array for page starts, so it cannot load or count another chapter during a save.
If the reader moves to another chapter or changes the layout during a save, `PagePreparation` immediately hides the old numbers, and completes the save.
The first page that the viewer shows after this may have no number.
`PagePreparation` keeps the path of the EPUB from the time of the lookup, so that the save goes to the right book even if the viewer has opened another one.

If the importer has imported only [the start](page-finder.md#the-start-of-a-chapter) of a chapter, the chapter has no count.

## The page that holds a line

The counted pages are the pages that appear when a reader presses Down repeatedly from the start of the chapter.
Other requests could begin a page in the middle of a counted page: Up from the end of a chapter, a new text size, or the place where the reader left the book.
All later pages would then differ from the counted ones, and so would their numbers.

So for these requests, `CountedGoal()` replaces the requested page with the counted page that holds the same line.
For Up, that is the line above the page shown.
If the finder has to open the chapter first, or the layout has changed, `AlignStep()` does this work before the finder lays out the page:

1. It loads the chapter's saved count.
2. If there is none, and the reader has changed the size, the typeface, or the margins, it counts up to the line, and then to the end of the chapter.
   This is the only request that waits for a count.
   It waits for at most `kCountFirstUs`, and stops after `kJudgeCountUs` if the count is too slow to arrive in time.
   This wait also includes the save of the previous count, if one is not complete.
3. If the count knows the page, the finder searches again, for the counted page.
   Otherwise the page begins at the requested line, and the count continues in idle turns.

After such a change, the viewer remembers the line for which it looked (`LineToKeep()`).
The next change looks for the same line, as long as the page shown holds it.
Without this, a reader who tries several sizes would move back by up to a page each time.

Two kinds of page keep their own start:

- A page to which the reader returns with Up shows the same lines as before ([Page history](page-history.md)).
- The page for an entry of the table of contents begins with the entry's heading.

## Sections that span documents

A section runs from one entry of the table of contents to the next, and can cover several documents.
Its number of pages then depends on the counts of all these documents.
[`SectionPages`](section-pages.md) adds these counts.
Before the viewer draws the first page of a chapter with a complete count, `RestoreSectionStep()` loads the saved counts of the other documents.
This work delays the page, so it stops after a short time (`kSectionRestoreUs`).
If a count is still missing then, the number stays blank, and the viewer completes the work in idle turns, within the limit for counting.

A page turn interrupts this work, but `SectionPages` keeps the pages that it has counted.
An import or sleep frees the memory that `SectionPages` uses.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='PagePreparation.*:PageCount.*:BookViewer.*PageIndex*:BookViewer.*SavedSectionCounts*'
```

- The `PagePreparation` tests in `tests/unit/reader/page_finder_test.cpp` test the limit for counting, and which requests get a counted page.
- `tests/unit/reader/page_count_test.cpp` tests the count itself.
- The tests of the book viewer check numbers, saved counts, and pages prepared ahead on a simulated panel.

[Timing the viewer's work](viewer-work-timing.md) describes how to measure each kind of work.
