# The line breaker

`layout/line_breaker.h` chooses where the lines of a paragraph end.
It uses no other piece of `layout`, and it does not work with text, fonts, or pixels.
The caller passes a paragraph as a sequence of items, each with a width in whatever unit the caller measures in:

- boxes, which the breaker never breaks;
- spaces, which are break points;
- breaks, which are break points inside a word, where ending a line costs the break's penalty and shows something as wide as the break's width, usually a hyphen; the caller states which breaks are hyphens;
- forced breaks.

The breaker passes the lines to the caller's `LineSink`, each as a range of those items.

- **The breaker chooses all the lines together** (total fit, the approach of TeX's Knuth–Plass algorithm, with a simpler cost).
  Filling each line as full as it will go leaves some lines tight and others with a large gap.
  `LineBreaker` minimizes the sum of the squares of the space left on each line, so it moves a word down to the next line early where that evens out the lines after it.
  The last line of a paragraph may be short.
- **Hyphens in a row, and before a last line.**
  A line that ends at a hyphen costs more where the line before it also ends at one (`HyphenCosts::inARow`).
  A last line costs more where the line before it ends at a hyphen (`HyphenCosts::beforeLastLine`), whether the last line ends the paragraph or ends at a forced break.
  The caller passes both costs to `Begin()`, and passes `hyphen` to `AddBreak()` for each break that is a hyphen.
  A break after a dash, or inside an address, is not one.
  A line's cost still depends only on where it begins and where it ends, so the breaker still finds the cheapest breaking there is.
- **A paragraph that continues**: when a paragraph continues after the items the caller passed, to be broken separately from that point, the caller finishes it with `Finish(true)`.
  The breaker then does not treat its last line as a last line, and charges it what any other line costs, so that the breaker does not leave it short.
  The chapter pager lays out a paragraph too long for one block a block at a time in this way ([The chapter pager](chapter-pager.md)).
- **The first lines can each have their own width**, up to eight of them, and the rest share one width.
  These widths indent a first line, and leave room beside a drop cap that is several lines high.
- **Memory**: the caller provides an array of nodes, 32 bytes each, one for each break point that has not been settled yet: a place where a line could end that is still in play, and up to nine for one near the start of a paragraph whose first lines have their own widths.
  The breaker allocates nothing.
  256 nodes (8 KB) hold a whole paragraph of about 250 such break points.
- **Flash**: 4.3 KB as compiled for the device.
- **A paragraph longer than its memory.**
  How even the lines can be depends on the whole paragraph: one more word at the end can shift a little of every line before it.
  So the breaker passes on no lines before the paragraph ends, unless something forces it to.
  When the nodes run out, the breaker settles the lines of the earlier half of the nodes as they would be if the paragraph ended there, and recomputes the rest from that point.
  The breaker breaks a paragraph of any length in the same memory, and the lines come out no further behind the items than the nodes allow.
  A caller that has room for only a limited number of items can request lines sooner (`Settle()`).
- **What that costs.**
  The breaker finds the cheapest breaking there is for a paragraph that fits in its nodes.
  For a paragraph that does not, the lines that the breaker settles early are not always the ones that the cheapest breaking of the whole paragraph would choose.
  Over 30 generated paragraphs of 1,000 to 4,000 words with 256 nodes, the breakings cost 2% more than the cheapest breaking on average, and 10% more at worst.
- **One call's work**: no paragraph can make one call take long.
  Nearly every call considers the nodes within one line's width and does no more.
  The call that does the most is one that finds the nodes used up.
  It settles lines, and then recomputes the cheapest way to reach every break point after them; for each break point, it looks back over the nodes before it.
  Counted in nodes visited, a call with `n` nodes does no more than `n(n + 40) / 2`, whatever the paragraph (`LineBreaker::MostWorkFor`): 37,888 with 256 nodes.
  Settling always makes enough room within the one call.
  If one line's width holds more break points than there are nodes, the breaker ends a line at the latest of them.
- **What does not fit.**
  The breaker puts a stretch of boxes that has no break point and is wider than its line on a line of its own, which it marks as too wide.
  Nothing else is ever wider than its line.
- **Not done**: the breaker does not shrink spaces to fit more on a line, and does not avoid a last line of one short word.

The tests break paragraphs written by hand for each rule, and compare the breaker with two other ways of finding the cheapest breaking, written for the tests.
One tries every possible breaking, on 600 generated paragraphs short enough for that, and on 300 more that continue after their items.
The other works forward through the whole paragraph and keeps everything in memory, on paragraphs of up to 60,000 words.
In half of the paragraphs of each of these tests, lines that end at hyphens cost more, and both other ways charge the same costs.
With the fewest nodes the breaker accepts, and with a caller that requests lines early, the lines must still fit and hold every item exactly once.

Every call in those tests must stay within the work one call may do.
The tests build one paragraph for that check alone: a first line that is exactly full, followed by more break points than there are nodes, all within one line's width.
With 256 nodes, its most expensive call visits 33,154 nodes, which is within an eighth of the bound.
The most expensive call for a generated paragraph of ordinary shape visits 2,600 to 10,400 nodes.
The tests generate another 400 paragraphs to be awkward, with boxes of zero width, boxes wider than any line, spaces of zero width, and breaks at every penalty, in 32 to 300 nodes.
Half of them have a caller that requests lines early.
