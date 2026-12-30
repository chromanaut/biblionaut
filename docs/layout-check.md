# Timing layout on a device

The breaker, the hyphenator, and the setter each state a bound on the work that one call does, in nodes, edges, or bytes.
A firmware built with `-DBN_LAYOUT_CHECK=ON` measures what that work costs in time on the device.
It also lays out the text of real books on the device, to show that the device produces the same lines as the desktop.
It runs once at start and again at each press of the Power button.
(On the desktop, set `BN_LAYOUT_CHECK`, and set `BN_STORAGE` to the folder that stands for the card.)
It writes nothing to the card, and cannot be combined with the other device checks except the power check.

The text is a file of paragraphs at `/layout/paragraphs.txt`, which `tools/layout-text.py` makes from books on a computer.
The script reads each book's documents in spine order and treats the text of each block element (`p`, `div`, a heading, a list item, a table cell) as a paragraph.
It writes the paragraphs in the form `bn-lines` reads: a `br` becomes a line end inside a paragraph, and `i`, `em`, `b`, `strong`, and `cite` become the second style.
Its reading of a book's text is a plain one, not the importer's.
Unless the card holds a table, the check hyphenates the text with the table that the application passes to it: the built-in table for the application's default language, the language that the application assumes for plain text.
If the card holds a table at `/layout/hyphenation.bnhy`, in the form that `bn-hyphen pack --language` writes ([Hyphenation](hyphenation.md)), the check uses that table instead, whatever language the table names.
Put a table there to time another language's table, or another version of a built-in one.

```
tools/layout-text.py ~/Books/card/books --out paragraphs.txt
# copy it to /layout on the card
tools/idf --device x4 -DBN_LAYOUT_CHECK=ON build flash
./build/host/tools/trace/bn-trace | tee layout.log
tools/idf --device x4 -DBN_LAYOUT_CHECK=OFF build flash     # back to the normal firmware
```

The check does the following, in order (`checks/layout_check.h`):

1. It times the made-up face alone over 64 KB of text held in memory, as the book check times its checksum.
   The check measures the text in that face.
2. It breaks the paragraph that pushes one of the breaker's calls closest to its bound, with 64, 256, and 1,024 nodes, and times every call.
   The longest call expresses the bound in time.
3. It reads the table on the card, if there is one; otherwise it uses the built-in table.
4. It lays out text built to be hard for the setter (5,000 letters with no space, soft hyphens end to end, line feeds by the hundred, and hyphens and spaces by the thousand) at two widths, and times every call.
   If it opened a table, it also has the hyphenator find the hyphenation points in eight long words.
5. If it opened a table, it lays out the text on the card three times: hyphenated, then unhyphenated, then hyphenated again with every call timed.
   If it opened none, it lays out the text twice, unhyphenated, the second time with every call timed.
   Timing every call finds the longest call, at the cost of reading the clock around each one.
   The lines are 1,760 quarter pixels wide (440 pixels), with 256 nodes, 768 records, and a hyphen penalty of 12,100, which are the defaults of `bn-lines`.

The check logs what it finds as lines of text.
This run was on a desktop, over the text of the 28 books in `corpus/` (`tools/layout-text.py corpus`), with no table on the card, so the check used the built-in table:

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

The lines for each pass over the text report:

- the result, with the checksum of its lines;
- how long the layout took, and from that the time for a page of 30 lines, beside the card's time reading the text and the face's share, which the check works out from the bytes measured and the rate it found in step 1;
- the paragraph that took longest from its start to its end;
- the counts that `bn-lines --figures` prints;
- how many calls the pass made.

For the same file and table, `bn-lines --figures` with its other defaults prints the same paragraphs, bytes, lines, hyphens, words asked about, bytes measured, calls, and checksum, and the same most work in a call of the setter and of the breaker, so a device's lines can be shown to match the desktop's.
How many calls the setter needs depends on how the text is divided between them, so `bn-lines` divides it as the check does: the check gives the setter each line end by itself, and at most 1,024 bytes in one step, within a block of 4,096 bytes of the file.
The run passes if the check could lay out the text in every way and the first and last passes produced the same lines.
Those two passes differ only in that the last one times every call.
If the table on the card cannot be used, the check logs that and uses the built-in table.
If the text is missing, or the file holds none, the run fails, after the check has done everything that does not need the text.
A copy to the card that was cut short can leave an empty file.

The check also reports what it finds in the metrics (`layout_check=1` if it passed, `layout_kb_per_s` for the first pass, and `layout_longest_call_us`) and in the trace (`reader/layout_check`, and `reader/layout_check_pass` for each pass).

The check does not measure what measuring text in a real face costs, since it uses the made-up face ([The book viewer](book-viewer.md#how-it-works-a-turn-at-a-time) times pages in real faces).
Nor does it measure what reading a paragraph out of a book costs, since it reads plain text ([Timing pages on a device](pages-check.md) times reading chapters out of a bundle).
`e2e.LayoutCheck` runs the check in the desktop application and compares its figures with those of `bn-lines`, on text made from books the test writes, once with a table on the card and once with the built-in table.
It also tests `tools/layout-text.py` against a book whose paragraphs the test writes out by hand.
