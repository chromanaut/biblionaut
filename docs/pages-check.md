# Timing pages on a device

The [chapter pager](chapter-pager.md) lays out a chapter of a [bundle](bundle.md) in pages.
The pages check measures how long the pager and the card take on a device, for each way in which the reader can reach a page.
It also shows that the device lays out the same pages as the desktop.

## Running the check

The check lays out the bundles in the book viewer's folder on the card, `/.biblionaut/bundles`.
These bundles can come from three places:

- the book viewer, which writes a bundle when it opens a book;
- the import check with its [folder option](import-check.md);
- `bn-bundle` on a computer, which also prints where the book viewer looks for a book's bundle:

```
./build/host-release/tools/bundle/bn-bundle make book.epub book.bundle
./build/host-release/tools/bundle/bn-bundle import book.epub book.bundle all
./build/host-release/tools/bundle/bn-bundle card-path /books/book.epub   # copy book.bundle there on the card
```

Then build and flash the firmware:

```
tools/idf --device x4 -DBN_PAGES_CHECK=ON build flash
./build/host/tools/trace/bn-trace | tee pages.log
tools/idf --device x4 -DBN_PAGES_CHECK=OFF build flash     # back to the normal firmware
```

The check runs at start, and again at each press of the Power button after a run has ended.
It writes nothing to the card.
On the desktop, set `BN_PAGES_CHECK`, and set `BN_STORAGE` to a folder that stands in for the card.
The build rejects the pages check together with the storage, book, layout, or import check.

## Procedure

The check treats each file in the folder as a bundle, except a file whose name begins with a dot.
It opens each bundle and each imported chapter, and lays out the chapter's pages four times:

1. **Down**, from the chapter's first line to its end, as when the reader turns to the next page.
2. **Up**, from the chapter's end to its first line, as when the reader turns back.
3. **Entered**, from the first line to the end, with each page laid out as when the reader opens a book at a saved place.
   Before each page, the check clears what the pager remembers about the chapter's blocks (`ChapterPager::Forget()`).
   The time of a page does not include opening the bundle and the chapter, which the check reports separately.
   The file's buffer can still hold a part of the chapter, so a page can need fewer reads than in a book that the device has just opened.
4. **Down again**, with the time of every step of the pager.
   Reading the clock around each step slows this pass, so use its times only to find the longest step.

The check uses the same settings as `bn-pages figures`: the made-up face, the made-up rules (`layout/made_up_setting.h`), the page size, and the setter's memory.
It has room for every line that fits on a page, so it cuts no page short.
The [book viewer](book-viewer.md) has room for fewer lines, so its page can end sooner in a table with many cells.

The check hyphenates a run of text if there is a built-in table for its language ([Choosing a table by language](hyphenation.md#choosing-a-table-by-language)).
If a book names no language, the check uses the application's default language.

The check works in steps, for about 20 ms in each turn of the loop, so the panel and the buttons keep working.
It logs one line about a bundle in a turn and then lets the loop pause, so that the serial port has time to send the line.

The run passes if the check laid out every imported chapter in every way, and both passes down produced the same pages.
If a file is not a bundle, or the check cannot read a chapter, the run fails, but the check continues with the next bundle.
The run also fails if the check cannot list the folder, if the folder has no bundle, or if no bundle has an imported chapter.
A bundle from `bn-bundle make` alone has no imported chapter.

## Reading the output

This run is from a desktop, with the bundles of two books in `corpus/` (Hamlet and Alice's Adventures in Wonderland).
`...` marks omitted lines, such as the lines for up and entered:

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

- **`checksum`** covers every page and every line on it (`layout/page_digest.h`).
- **`blocks set`** counts a block each time the pager passes it to the setter.
  On the way down, each page continues from the previous one, so almost every block counts once.
  In the other two ways, a block counts at least once for every page that has its lines.
- **`heads read`** counts blocks of which the pager read only the head, for the values that a block passes to the next block.
- **`found by the index`** and **`by a place kept`** count how the pager reached a block: through the index in the chapter's segment, or through a location that it remembered.
  **`read through`** counts the blocks that it read on the way to another block.
- **`characters set for ... shown`** compares the characters that the pager passed to the setter with the characters on the pages.
  The difference shows how much text the setter laid out more than once.
- **`calls of the reader`** are calls of the segment reader.
- **`chapter 4 at 254+0`** is the place where the check requested the page: block 254, character 0.
- **`pages within`** counts the pages by time.
  Each page counts only for the shortest time that it fits in.

## Comparing a device with the desktop

`bn-pages figures` prints the pages, the lines, and the checksum for each of the first three ways.
Run it on the same bundle with the built-in hyphenation table, and compare these figures with the device's log:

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

## Metrics and trace

- `pages_check` is 1 if the run passed, and 0 if it failed.
- `pages_down_us`, `pages_up_us`, and `pages_entered_us` are the average times of a page in all the bundles.
- `pages_longest_us` is the time of the slowest page in those three ways.

The trace has a span for the run (`reader/pages_check`) and for each bundle (`reader/pages_check_bundle`).

## Limits

The check uses a made-up face, so it does not show what measuring text in a real face costs.
It does not draw the pages.
The book viewer [times pages in real faces](book-viewer.md#how-it-works-a-turn-at-a-time).

## Tests

```
./build/host/tests/checks_tests --gtest_filter='PagesCheck.*'
ctest --preset host -R 'e2e.(PagesCheck|PagesTool)'
```

`e2e.PagesCheck` compares the check in the desktop application with `bn-pages figures`.
`e2e.PagesTool` compares `bn-pages` with a separate implementation in Python.
`e2e.CorpusCosts` compares the check's counts for the books in `corpus/` with a baseline ([Import and layout costs](costs.md)).
