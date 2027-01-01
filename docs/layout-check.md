# Timing layout on a device

The [line breaker](line-breaker.md), the [hyphenator](hyphenation.md), and the [paragraph setter](paragraph-setter.md) each state a bound on the work of one call, in nodes, edges, or bytes.
The layout check measures how long that work takes on a device.
It also lays out the text of real books, to show that the device produces the same lines as the desktop.

## Running the check

Make the text on a computer, and copy it to `/layout/paragraphs.txt` on the card:

```
tools/layout-text.py ~/Books/card/books --out paragraphs.txt
```

`tools/layout-text.py` writes the text of each block element of the books' documents as a paragraph, in the format that `bn-lines` reads.
It does not use the importer.

Then build and flash the firmware:

```
tools/idf --device x4 -DBN_LAYOUT_CHECK=ON build flash
./build/host/tools/trace/bn-trace | tee layout.log
tools/idf --device x4 -DBN_LAYOUT_CHECK=OFF build flash     # back to the normal firmware
```

The check runs at start, and again at each press of the Power button after a run has ended.
It writes nothing to the card.
On the desktop, set `BN_LAYOUT_CHECK`, and set `BN_STORAGE` to a folder that stands in for the card.
The build rejects the layout check together with the storage, book, pages, or import check.

The check hyphenates the text with the built-in table of the application's default language.
To time another table, put it at `/layout/hyphenation.bnhy` on the card, in the format that `bn-hyphen pack --language` writes ([Hyphenation](hyphenation.md)).
The check uses that table regardless of the language that the table names.
If the check cannot use the table on the card, it logs why, and uses the built-in table.

## What the check does

1. **The face.**
   It measures 64 KB of text in memory with the made-up face (`layout/made_up_face.h`), which it uses for all the text.
2. **The breaker.**
   It breaks a paragraph that brings one call of the breaker close to its bound, with 64, 256, and 1,024 nodes.
3. **The table.**
   It reads the hyphenation table on the card, or opens the built-in table.
4. **Difficult text.**
   It lays out text that is hard for the setter at two widths: 5,000 letters without a space, and long runs of soft hyphens, line feeds, hyphens, and spaces.
   If the check has a table, it also hyphenates eight long words.
5. **The text on the card.**
   It lays out the text in three passes: hyphenated, not hyphenated, and hyphenated again with every call timed.
   If the check has no table at all, it makes two passes that are not hyphenated, and times every call in the second pass.

Parts 2 and 4 time every call of the breaker and the setter.
The longest call in part 2 shows what the breaker's bound costs in time.
In part 5, only the last pass times every call, because reading the clock around each call slows the pass.

The width of a line, the breaker's number of nodes, the setter's number of records, and the penalty for a hyphen are the defaults of `bn-lines`.

The check works in steps, for about 20 ms in each turn of the loop, so the panel and the buttons keep working.
The breaker's longest call with 1,024 nodes cannot be divided, so the step that makes it can be the longest step.

The run passes if the check completed every pass, and the first and last passes produced the same lines.
The run fails if the card has no text file, or a file without text, which an interrupted copy can leave.
Even then, the check first completes parts 1 to 4.

## Reading the output

This run is from a desktop, on the text of the books in `corpus/` (`tools/layout-text.py corpus`), without a table on the card:

```
layout check: the made-up face alone measured 65536 bytes in 484 us (132231 KB/s).
layout check: breaker, 64 nodes: the longest call 7 us, the most work 2146 of 3328; 388 calls in 31 us.
layout check: breaker, 256 nodes: the longest call 66 us, the most work 33154 of 37888; 1540 calls in 278 us.
layout check: breaker, 1024 nodes: the longest call 943 us, the most work 525826 of 544768; 6148 calls in 3936 us.
layout check: no table at /layout/hyphenation.bnhy (not found): using the built-in table, 38054 bytes; at least 2 letters before a break and 3 after.
layout check: setter, awkward text: the longest call 26 us, the most work 756 of 1533, the breaker's 11361 of 37888; 35666 calls in 4723 us.
layout check: hyphenator, 8 long words: the slowest 98 us for 64 calls (1531 ns a call), the most work 1653 of 81915.
layout check: text: 17350039 bytes in /layout/paragraphs.txt.
layout check: hyphenated: 50313 paragraphs, 17233557 bytes, 329877 lines (30698 with a hyphen, 0 too wide); checksum ac38c370.
layout check: hyphenated: layout 944 ms (17818 KB/s), 85 us for 30 lines; the face's share about 108 ms; card reads 7 ms.
layout check: hyphenated: the longest paragraph 2415 us, 141354 bytes in 1585 lines; the most work in a call: setter 494, breaker 3242, hyphenator 1064.
layout check: hyphenated: 2435315 words asked about, 104 last-resort breaks, 76811 lines settled early in 2397, 0 cut short; 256 nodes; 14704031 bytes measured.
layout check: hyphenated: 13872350 calls.
...
layout check: hyphenated, every call timed: 50313 paragraphs, 17233557 bytes, 329877 lines (30698 with a hyphen, 0 too wide); checksum ac38c370.
layout check: passed.
layout check: the longest step: 1227 us, laying out the text.
```

- **`the most work ... of ...`** is the most work that one call did, and the bound that the code states for it.
- **`layout`** is the time in the setter, the breaker, the hyphenator, and the face, without the time that the card needed.
  `85 us for 30 lines` is that time for a page of 30 lines.
- **`the face's share`** is calculated from the bytes that the face measured and its speed in the first line.
- **`words asked about`** are the words that the setter passed to the hyphenator.
- **`last-resort breaks`** are places inside a long stretch of text without a break, where the setter lets a line end.
- **`lines settled early in ...`** counts the lines that the breaker fixed before it had received the whole paragraph, and then the paragraphs that have such lines.
- **`cut short`** counts lines that the setter ended because it had no free records.

## Comparing a device with the desktop

Run `bn-lines --figures` on the same file with the same table:

```
./build/host-release/tools/lines/bn-lines paragraphs.txt --figures \
    --table build/host-release/parts/third_party/hyph-en-us/american_english.bnhy
```

For a pass that is not hyphenated, omit `--table`.
The numbers of paragraphs, bytes, lines, hyphens, words, breaks, calls, and bytes measured must match the device's.
The most work of the setter and the breaker, and the checksum of the lines, must also match.

The number of calls depends on how the caller divides the text, so `bn-lines` divides it as the check does.

## Metrics and trace

- `layout_check` is 1 if the run passed, and 0 if it failed.
- `layout_kb_per_s` is the speed of the first pass.
- `layout_longest_call_us` is the longest call of the last pass.

The trace has a span for the run (`reader/layout_check`) and for each pass (`reader/layout_check_pass`).

## Limits

The check uses a made-up face, so it does not show what measuring text in a real face costs.
It reads plain text, so it does not show what reading a chapter from a bundle costs.
The [pages check](pages-check.md) measures chapters from bundles, and the [book viewer](book-viewer.md) times pages in real faces.

## Tests

```
./build/host/tests/checks_tests --gtest_filter='LayoutCheck.*'
ctest --preset host -R e2e.LayoutCheck
```

`e2e.LayoutCheck` compares the check in the desktop application with `bn-lines`, and tests `tools/layout-text.py`.
