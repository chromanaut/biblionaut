# Timing pages on a device

The [chapter pager](chapter-pager.md) reads a chapter of a [bundle](bundle.md) and sets it in pages.
A firmware built with `-DBN_PAGES_CHECK=ON` says how long that takes on the device, each way a reader comes to a page, and what the pager and the card did in that time: at start, and again at each press of the Power button.
(On the desktop, set `BN_PAGES_CHECK`, with `BN_STORAGE` naming the folder that stands for the card.)
It writes nothing to the card, and goes with none of the other checks.

The bundles are made on a computer and copied to the card's `/pages` folder, or made there by the device itself from the books on its card ([Importing books on a device](import-check.md)); every file there is taken for one, but those whose names begin with a dot, and folders are passed over.

```
./build/host-release/tools/bundle/bn-bundle make book.epub book.bundle
./build/host-release/tools/bundle/bn-bundle import book.epub book.bundle all
# copy book.bundle to /pages on the card
tools/idf --device x4 -DBN_PAGES_CHECK=ON build flash
./build/host/tools/trace/bn-trace | tee pages.log
tools/idf --device x4 -DBN_PAGES_CHECK=OFF build flash     # back to the normal firmware
```

What it does (`reader/pages_check.h`): for each bundle, in the order the card lists them, it opens the bundle and then each chapter that was imported, and goes through the chapter four times.

1. **Down**, from the chapter's first line, each page from where the one before ended: what turning to the next page is.
2. **Up**, from the chapter's end, each page the one above the page before: what turning back is.
3. **Entered**: the pages going down came to again, each as a chapter entered at its first line is shown, with the pager made to forget what it knew of the blocks before.
   That is what opening a book at a saved place is, but for opening the bundle and the chapter, which are timed by themselves; and but for the block of the file the last page left in the file's buffer, which a book just opened would not have.
4. **Down again**, with the clock read round every step of the pager, which costs it something and finds the longest step.

The pages are set as [`bn-pages`](pages.md) sets them: by the made-up rules (`layout/made_up_setting.h`) in the made-up face, on a page 1,760 quarter pixels wide and 760 pixels high, with 256 nodes and 768 records for the setter, and a record and an entry for every line a page could hold (761, a line being a pixel high at the least), so that no page is cut short for want of them.
A run's words are broken by the built-in table of its language, and not at all where none is of it, as `bn-pages` breaks them with that table ([Where a word may be broken](hyphenation.md), "Which text a table is for"): the book's own language is read as its bundle is opened, the reader's default language standing for it where the book names none.

What it finds goes out as log text, a line at a turn so that the serial line is not given more than it holds.
Over bundles of two of the books in `corpus/` (Hamlet and Alice's Adventures in Wonderland), on a desktop:

```
pages check: pages 1760 quarter pixels wide and 760 pixels high, in the made-up face; words broken by the built-in table, 38054 bytes.
pages check: bundle 1 is /pages/hamlet.bundle.
pages check: bundle 1: 12 chapters of 12 documents, 4735 blocks, 176945 characters.
pages check: bundle 1: opened in 181 us, 5 reads; its chapters in 1397 us, 24 reads, the longest 259 us.
pages check: bundle 1: down: 253 pages, 8098 lines, 0 cut short, 42 lines at the most; checksum 82cdcd48.
pages check: bundle 1: down: 19 ms, 75 us a page; the card 1 ms of it, in 367 reads of 1466 KB.
pages check: bundle 1: down: 6799 blocks set, 126 heads read, 27 found by the index, 3052 by a place kept, 20 read through.
pages check: bundle 1: down: 270490 characters set for 174135 shown, 227273 bytes measured.
pages check: bundle 1: down: 301176 steps, 27069 calls of the reader and 274107 of the setter, 12453 lines taken in.
pages check: bundle 1: down: the longest page 289 us, chapter 4 at 254+0: 64 blocks set, 2662 characters, 6 reads.
pages check: bundle 1: down: pages within 10 ms 253, 25 ms 0, 50 ms 0, 100 ms 0, 250 ms 0, 500 ms 0, 1000 ms 0; longer 0.
pages check: bundle 1: up: 253 pages, 8211 lines, 0 cut short, 41 lines at the most; checksum 7f932d3d.
pages check: bundle 1: up: 36 ms, 144 us a page; the card 1 ms of it, in 2159 reads of 8628 KB.
pages check: bundle 1: up: 12079 blocks set, 3627 heads read, 446 found by the index, 9508 by a place kept, 20 read through.
pages check: bundle 1: up: 474125 characters set for 177004 shown, 398499 bytes measured.
pages check: bundle 1: up: 536043 steps, 52528 calls of the reader and 480903 of the setter, 21722 lines taken in.
pages check: bundle 1: up: the longest page 399 us, chapter 4 at 1037+0: 146 blocks set, 5754 characters, 20 reads.
pages check: bundle 1: up: pages within 10 ms 253, 25 ms 0, 50 ms 0, 100 ms 0, 250 ms 0, 500 ms 0, 1000 ms 0; longer 0.
pages check: bundle 1: entered: 253 pages, 8098 lines, 0 cut short, 42 lines at the most; checksum 82cdcd48.
pages check: bundle 1: entered: 33 ms, 130 us a page; the card 1 ms of it, in 2718 reads of 10868 KB.
pages check: bundle 1: entered: 8906 blocks set, 415 heads read, 812 found by the index, 3539 by a place kept, 255 read through.
pages check: bundle 1: entered: 364550 characters set for 174135 shown, 306022 bytes measured.
pages check: bundle 1: entered: 409538 steps, 40379 calls of the reader and 369159 of the setter, 16853 lines taken in.
pages check: bundle 1: entered: the longest page 396 us, chapter 5 at 616+565: 75 blocks set, 5407 characters, 21 reads.
pages check: bundle 1: entered: pages within 10 ms 253, 25 ms 0, 50 ms 0, 100 ms 0, 250 ms 0, 500 ms 0, 1000 ms 0; longer 0.
pages check: bundle 1: down again, every step timed: 253 pages, 8098 lines; checksum 82cdcd48; 26 ms.
pages check: bundle 1: down again, every step timed: the longest step 24 us, a call of the reader that gave 0 lines; 301176 steps.
pages check: bundle 2 is /pages/alice.bundle.
...
pages check: 2 bundles, 27 chapters, 5614 blocks, 345783 characters.
pages check: down: 364 pages in 31 ms, 85 us a page, the card 3 us of it; the longest 289 us.
pages check: up: 364 pages in 59 ms, 162 us a page, the card 5 us of it; the longest 399 us.
pages check: entered: 364 pages in 45 ms, 126 us a page, the card 5 us of it; the longest 396 us.
pages check: the longest step of the pager 41 us, a call of the setter.
pages check: passed.
pages check: the longest step: 488 us, opening a chapter.
```

Of each bundle it says how many of the spine's documents are chapters that were imported, with their blocks and characters, and how long opening the bundle took and opening its chapters (each its record and its segment's directory).
Then, for each of the first three ways:

- the pages and their lines, how many pages were cut short (none, with a record for every line), the most lines on one page, and the checksum of the pages (`layout/page_digest.h`): each page's chapter, where it begins and ends, its height and how it was filled, and every line of it;
- how long the pages took, and the card's share of that, with its reads;
- what the pager did: blocks given to the setter, heads read only for what a block gives the one after it, blocks gone to by the index, by a place the pager had kept, and blocks read through on the way to another;
- how many characters the setter was given for the characters the pages' lines hold, which is what keeping where a block's lines begin would save, with the bytes the face measured;
- its steps, the calls of the reader and of the setter in them, and the lines those gave out;
- the page that took longest: its chapter, the place it was asked for at (a block and a character of it), and what it took;
- how many pages took no longer than 10, 25, 50, 100, 250, 500 and 1,000 milliseconds, and how many took longer.

For the fourth way it says the pages again, and the longest step with whether it was a call of the reader or of the setter.
Last come the bundles together: a page each way, the card's share of it, and the longest.

`bn-pages figures` prints the pages, the lines and the checksum of each of the first three ways for the same bundle and table, so a device's pages can be shown to be the desktop's.
The table is the one the build makes, which is built in; for the first of those two bundles:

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

The run passes if every chapter of every bundle could be set every way, and the two ways down, which differ only in the one's being timed step by step, came to the same pages.
A file that is no bundle, or a chapter that cannot be read, fails the run, and the bundles after it are still gone through; so does a card with no `/pages`, or none with a bundle in it.

It is also in the metrics (`pages_check=1` if it passed; `pages_down_us`, `pages_up_us` and `pages_entered_us`, what a page took each way over all the bundles; and `pages_longest_us`) and in the trace (`reader/pages_check`, and `reader/pages_check_bundle` for each bundle).

It works for about 20 ms each turn and then lets the application carry on.
A step of it is one piece of opening a bundle or a chapter; or steps of the pager as far as the first that calls the reader, and 64 at the most; or a line of what it found.
The check is 63 KB on the device, most of it the records of a page's lines and what the setter works in.

What it does not say: what a real face's measuring costs, which the made-up face does not stand for ([Trying faces on the panel](text-viewer.md) times one); what drawing a page costs; nor what a block's record would come to by a reader's own rules.
`e2e.PagesCheck` runs the check in the desktop application over bundles the test makes, one written chapter by chapter and one imported from a book, against `bn-pages figures`; and `e2e.PagesTool` holds `bn-pages figures` to pages chosen by a second working-out in Python.
What the check counts of the books in `corpus/`, the times left out, is kept in a baseline that `e2e.CorpusCosts` holds every change to ([What the real books cost](costs.md)).
