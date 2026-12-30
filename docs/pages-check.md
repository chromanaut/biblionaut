# Timing pages on a device

The [chapter pager](chapter-pager.md) reads a chapter of a [bundle](bundle.md) and lays it out in pages.
A firmware built with `-DBN_PAGES_CHECK=ON` measures how long that takes on the device, for each way a reader can reach a page, and reports what the pager and the card did in that time.
It runs once at start and again at each press of the Power button.
(On the desktop, set `BN_PAGES_CHECK`, and set `BN_STORAGE` to the folder that stands for the card.)
It writes nothing to the card, and cannot be combined with the other device checks except the power check.

The check lays out the bundles in the book viewer's folder on the card, `/.biblionaut/bundles`: the viewer makes them there as it opens books, you make them on a computer with `bn-bundle`, which says where each goes (`card-path`), or the device makes them there itself from the books on its card ([Importing books on a device](import-check.md)).
The check treats every file in the folder as a bundle, except files whose names begin with a dot, and it skips folders.

```
./build/host-release/tools/bundle/bn-bundle make book.epub book.bundle
./build/host-release/tools/bundle/bn-bundle import book.epub book.bundle all
./build/host-release/tools/bundle/bn-bundle card-path /books/book.epub   # copy book.bundle there on the card
tools/idf --device x4 -DBN_PAGES_CHECK=ON build flash
./build/host/tools/trace/bn-trace | tee pages.log
tools/idf --device x4 -DBN_PAGES_CHECK=OFF build flash     # back to the normal firmware
```

For each bundle, in the order the card lists them, the check opens the bundle and then each chapter that has been imported, and lays out the chapter's pages four times (`checks/pages_check.h`).

1. **Down**, from the chapter's first line.
   Each page starts where the one before it ended, as it does when someone turns to the next page.
2. **Up**, from the chapter's end.
   Each page is the one above the page before, as it is when someone turns back.
3. **Entered**: the check lays out again each page that the down pass reached, as the pager lays out a chapter that someone enters at the page's first line (`ChapterPager::BeginAbout()`).
   Before each of these pages, the check has the pager discard what it knew about the blocks (`ChapterPager::Forget()`).
   This way matches opening a book at a saved place, with two differences.
   It does not include opening the bundle and the chapter, which the check times separately.
   And the file's buffer still holds the block of the file that the last page left in it, which a book that has just been opened would not have.
4. **Down again**, as down, but the check reads the clock around every step of the pager.
   Reading the clock adds some time to this way, and lets the check find the longest step.

The check lays out the pages as [`bn-pages figures`](pages.md) does: by the made-up rules (`layout/made_up_setting.h`) in the made-up face, on a page 1,760 quarter pixels wide and 760 pixels high, with 256 nodes and 768 records for the setter.
It allows a record and an entry for every line a page could hold (761, since a line is at least one pixel high), so that no page is cut short for lack of them.
A page of the book viewer holds 128 lines at the most, so on a page with more, in a table with many cells, the viewer's pages differ from the check's.
The check hyphenates a run's words with the built-in table for the run's language, and does not hyphenate them at all where there is no built-in table for that language, as `bn-pages` does with that table ([Choosing a table by language](hyphenation.md#choosing-a-table-by-language)).
It reads the book's own language when it opens the bundle, and uses the application's default language where the book names none.

The check logs what it finds as lines of text.
It logs each bundle's lines one per turn, and the loop pauses after each of those turns, so that the check does not send the serial line more than it can hold.
It logs the run's last lines all in its last step.
This run was on a desktop, over bundles of two of the books in `corpus/` (Hamlet and Alice's Adventures in Wonderland).
The sample leaves out the lines for up and entered where they are the same as the lines for down (`...`):

```
pages check: pages 1760 quarter pixels wide and 760 pixels high, in the made-up face; words broken by the built-in table, 38054 bytes.
pages check: bundle 1 is /.biblionaut/bundles/hamlet~04f30c7a.bundle.
pages check: bundle 1: 12 chapters of 12 documents, 4735 blocks, 176945 characters.
pages check: bundle 1: opened in 181 us, 5 reads; its chapters in 1397 us, 24 reads, the slowest chapter 259 us.
pages check: bundle 1: down: 253 pages, 8098 lines, 0 cut short, 42 lines at the most; checksum 82cdcd48.
pages check: bundle 1: down: 19 ms, 75 us a page; the card took 1 ms of it, in 367 reads of 1466 KB.
pages check: bundle 1: down: 6799 blocks set, 126 heads read, 27 found by the index, 3052 by a place kept, 20 read through.
pages check: bundle 1: down: 270490 characters set for 174135 shown, 227273 bytes measured.
pages check: bundle 1: down: 301176 steps, 27069 calls of the reader and 274107 of the setter, 12453 lines taken in.
pages check: bundle 1: down: the slowest page 289 us, chapter 4 at 254+0: 64 blocks set, 2662 characters, 6 reads.
pages check: bundle 1: down: pages within 10 ms 253, 25 ms 0, 50 ms 0, 100 ms 0, 250 ms 0, 500 ms 0, 1000 ms 0; longer 0.
...
pages check: bundle 1: down again, every step timed: 253 pages, 8098 lines; checksum 82cdcd48; 26 ms.
pages check: bundle 1: down again, every step timed: the longest step 24 us, a call of the reader that produced 0 lines; 301176 steps.
pages check: bundle 2 is /.biblionaut/bundles/alice~82e7b503.bundle.
...
pages check: 2 bundles, 27 chapters, 5614 blocks, 345783 characters.
pages check: down: 364 pages in 31 ms, 85 us a page, the card took 3 us of it; the slowest page 289 us.
...
pages check: the longest step of the pager 41 us, a call of the setter.
pages check: passed.
pages check: the longest step: 488 us, opening a chapter.
```

For each bundle, the check reports how many of the spine's documents are chapters that have been imported, with their blocks and characters.
It also reports how long it took to open the bundle and to open its chapters (opening a chapter reads its record and its segment's directory).
Then, for each of the first three ways, it reports:

- the pages and their lines, how many pages were cut short (none, since there is a record for every line), the most lines on one page, and the checksum of the pages (`layout/page_digest.h`), which covers each page's chapter, where the page begins and ends, its height, how it was filled, and every line on it;
- how long the pages took, the card's share of that time, and the card's reads;
- what the pager did: the blocks it passed to the setter, the heads it read only for what a block passes on to the block after it, the blocks it reached by the index and by a place it had kept, and the blocks it read through on the way to another block;
- how many characters the pager passed to the setter and how many the pages' lines hold, and the bytes the face measured (keeping the place where each of a block's lines begins would save the difference between the two counts of characters);
- the pager's steps, the calls of the segment reader and of the setter in them, and the lines those calls produced;
- the slowest page: its chapter, the place the page was requested at (a block and a character in it), and what the page cost;
- how many pages took no longer than 10, 25, 50, 100, 250, 500, and 1,000 milliseconds, and how many took longer.

For the fourth way it reports the pages again, and the longest step, with whether that step was a call of the segment reader or of the setter.
Last, the check reports the figures for all the bundles together: for each way, the time per page, the card's share of it, and the slowest page.

For the same bundle and table, `bn-pages figures` prints the pages, the lines, and the checksum of each of the first three ways, so a device's pages can be shown to match the desktop's.
Pass it the table that the build makes, which is the built-in table.
For the first of those two bundles:

```
./build/host-release/tools/pages/bn-pages figures hamlet.bundle \
    --table build/host/parts/third_party/hyph-en-us/american_english.bnhy
```

```
chapters 12 of 12, blocks 4735, characters 176945
down: pages 253, lines 8098, checksum 82cdcd48
up: pages 253, lines 8211, checksum 7f932d3d
entered: pages 253, lines 8098, checksum 82cdcd48
```

The run passes if the check could lay out every chapter of every bundle in every way and the two ways down produced the same pages.
Those two ways differ only in that the second times every step.
A file that is not a bundle, or a chapter that cannot be read, fails the run, and the check still checks the bundles after it.
A card with no `/.biblionaut/bundles`, or with no bundle in it, also fails the run.
So does a card on which no bundle has an imported chapter, because the check then lays out no page.
The book viewer's bundles are like that until it imports a chapter, and `bn-bundle make` alone makes one like that; import the chapters with `bn-bundle import`, or with the import check and its [folder option](import-check.md).

The check also reports what it finds in the metrics and in the trace.
The metrics are `pages_check=1` if it passed; `pages_down_us`, `pages_up_us`, and `pages_entered_us`, the time a page took in each way over all the bundles; and `pages_longest_us`.
The trace has `reader/pages_check`, and `reader/pages_check_bundle` for each bundle.

The check works for about 20 ms per turn and then returns control to the application.
One step of the check is one of these:

- opening the hyphenation tables, which logs the run's first line;
- opening the folder, or listing the next name in it;
- one piece of opening a bundle or a chapter;
- steps of the pager, up to and including the first step that calls the segment reader, and at most 64;
- recording a page that the pager has finished;
- one line about a bundle;
- the run's last lines, all together.

The check occupies about 65 KB on the device, most of it the records of a page's lines and the setter's working memory.

The check does not measure what measuring text in a real face costs, which the made-up face does not represent ([The book viewer](book-viewer.md#how-it-works-a-turn-at-a-time) times pages in real faces).
Nor does it measure what drawing a page costs, or what a block's record would be under a reader's own rules.
`e2e.PagesCheck` runs the check in the desktop application over bundles the test makes, one written chapter by chapter and one imported from a book, and compares the results with `bn-pages figures`.
`e2e.PagesTool` tests `bn-pages figures` against pages chosen by a second, independent calculation in Python.
The baseline `tests/corpus-costs.txt` keeps what the check counts for the books in `corpus/`, without the times, and `e2e.CorpusCosts` checks every change against it ([What the real books cost](costs.md)).
