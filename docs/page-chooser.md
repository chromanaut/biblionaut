# Choosing the lines of a page

`layout/page_chooser.h` decides which lines go on a page.
Breaking a paragraph into lines does not depend on where a page ends.
So a chapter is one run of lines whatever pages they fall on, a page is identified by its first line, and choosing pages is a matter of how many lines fit.
Like the line breaker, the page chooser does not work with text.
To it, a line is a height, the gap that belongs between the line and the line before, and whether a page may end between the two.

A page can be reached in three ways, and the page chooser has a class for each:

- **Forward**: `PageFromTop` fills a page down from its first line.
  The caller offers lines in order until `PageFromTop` rejects one, and the next page begins with the line after the last one on this page.
- **Backward**, to a page that has not been laid out before: `PageFromBottom` fills the page up from its last line, which is the line above the first line of the page being left.
  The caller can find the lines above a page only by breaking their paragraphs from the start, so it offers them a block at a time: the nearest block first, and the lines of each block in their own order.
  `PageFromBottom` does not hold a long paragraph.
  It remembers only the lines that could still be the page's first, in entries the caller provides, 12 bytes each.
  128 entries (1.5 KB) are enough for a page of 128 lines.
- **Into the middle** of a chapter, at some line: `PageHolding` begins the page with that line if a page may begin there, and otherwise with the nearest line above it that a page may begin with.
  If that line is so far up that the line asked for would not be on the page, `PageHolding` begins the page with the line asked for.

The two classes that accept blocks, `PageFromBottom` and `PageHolding`, report which of those blocks holds the page's first line (`FirstBlock()`), as well as the tag the caller passed with that line.
A tag is 32 bits, which holds a place in a block and nothing more.

The rules are the same whichever way a page is reached:

- **Gaps.**
  The gap before a line counts only while the line before it is on the same page, and the chooser drops it above the first line of a page.
  The exception is a line that starts a page whatever comes before it, such as the first line of a chapter: there, the gap is the space the book wants above that line.
- **Lines kept together.**
  A line can be kept with the one before it.
  The chapter pager marks which lines to keep together: a heading with the paragraph under it, a paragraph's first two lines (so that no orphan is left at the foot of a page), its last two (so that no widow begins a page), and the lines beside a drop cap.
  No page ends or begins between lines kept together.
  When `PageFromTop` fills a page down, it moves the page's end back to the latest place where the page may end.
  When `PageFromBottom` fills a page up, it begins the page with the first line below that may begin a page.
  If the lines kept together are more than a page holds, the page ends, or begins, where it is full.
- **A line that starts a page** always begins one.
  A page filled up stops at such a line, with room to spare below if that is how the lines fall, and reports that it stopped there.
  A caller that wants such a page full fills it down from that line instead.
- **A line taller than the page** occupies a page by itself.
- **The two directions agree.**
  A page filled up to where a page filled down ended holds that page's lines, and perhaps more lines above them.
  A page filled down from where a page filled up begins reaches at least as far as that page's end.
  The one exception is a page that must begin or end between lines kept together, because there is nowhere better.
- **One call's work**: a call to `PageFromTop` or `PageHolding` does a fixed amount of work, and a call to `PageFromBottom` visits no more entries than the caller provided.
- **Flash**: 1.8 KB, as compiled for the device.

The tests fill pages written by hand for each rule.
They also compare all three classes with a computation that sums the heights over the whole run of lines: 300 made-up runs of up to 600 lines, with lines of no height, lines taller than the page, gaps, lines kept together and lines that start a page, cut into blocks of 1 to 300 lines, with 40 places tried in each run.
One test fills a page up from the end of a block of 20,000 lines, with as many entries as an ordinary page has.
Two more, one for `PageFromBottom` and one for `PageHolding`, check that each class counts correctly when the heights of its blocks add up to more than 32 bits can hold.
