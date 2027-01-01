# The page chooser

The page chooser (`layout/page_chooser.h`) decides which lines go on a page.
The lines of a paragraph do not depend on where a page ends, so a chapter has the same lines wherever its pages begin.
So the first line of a page identifies it, and the chooser only has to find how many lines fit.

Like the [line breaker](line-breaker.md), the page chooser does not see any text.
Its caller, the [chapter pager](chapter-pager.md), describes each line with its height, the gap above it, and whether a page may, may not, or must begin with it (`PageLine`).

## Three ways to reach a page

- **Forward:** `PageFromTop` fills a page down from its first line.
  The caller offers lines in order until `PageFromTop` rejects one.
  The next page begins with the line after the last line of this page.
- **Backward:** `PageFromBottom` fills a page up from its last line.
  The pager uses `PageFromBottom` when its caller knows where a page ends but not where it begins.
  For example, when the reader turns back, the previous page ends just above the first line of the page shown.
- **Into the middle of a chapter:** `PageHolding` finds the page for a requested line.
  The page begins with that line if a page may begin there, and otherwise with the nearest line above it that may begin a page.
  If the requested line would then not fit on the page, the page begins with the requested line instead.

To find the lines above a page, the pager has to lay out their paragraph from its start.
So `PageFromBottom` and `PageHolding` accept lines a block at a time, where a block is usually a paragraph.
The first block is the one that holds the page's last line or the requested line, and the others follow from there upward.
The lines of each block come in reading order.
Both classes identify the page's first line by the tag that the caller gave it (`FirstTag()`), and by its block, counted from the first block passed (`FirstBlock()`).

A paragraph can have many more lines than a page, so `PageFromBottom` does not store all the lines of a block.
It stores only the lines with which the page could still begin, in an array that the caller provides.
`PageFromBottom::kUsualEntries` entries are enough for any ordinary page.

## The rules

All three classes follow the same rules:

- **Gaps.**
  The gap above a line counts only if the previous line is on the same page.
  The exception is a line that must begin a page, such as the first line of a chapter.
  Its gap is the space that the book specifies above it, and the page includes that gap.
- **Lines kept together.**
  The caller can mark a line as kept with the previous line, as the pager does for the text under a heading ([Lines kept together](chapter-pager.md#lines-kept-together)).
  No page then ends or begins between the two.
  `PageFromTop` ends the page above such lines if they do not all fit, and `PageFromBottom` begins the page below them.
  If the lines kept together need more than a page, the page ends, or begins, where it is full.
- **A line that must begin a page** is never on a page with the lines above it.
  A page that `PageFromBottom` fills can therefore begin with such a line and have room left at its end.
  `AtPageStart()` reports this, and the pager then fills the page down from that line instead.
- **A line taller than the page** has a page to itself.

The two directions do not always choose the same page.
If a page filled up and a page filled down end at the same line, the page filled up can begin higher.
But the two directions never skip a line, and these two pages are related as follows:

- The page filled up holds every line of the page filled down.
  This can fail only if the page filled down begins between lines kept together.
- If the pager fills a page down from the first line of the page filled up, the new page ends at the same line or lower.
  This can fail only if the original page filled down ends between lines kept together.

## Tests

```
./build/host/tests/layout_tests --gtest_filter='PageFromTop.*:PageFromBottom.*:PageHolding.*:Pages.*'
```

The tests in `tests/unit/layout/page_chooser_test.cpp` apply each rule to short lists of lines.
They also compare the three classes, over generated chapters, with functions that add up the heights of all the lines.
