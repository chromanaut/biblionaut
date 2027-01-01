# The line breaker

`LineBreaker` (`layout/line_breaker.h`) chooses where the lines of a paragraph end.
It uses only widths, in any unit, and does not depend on text, fonts, or pixels.
The [paragraph setter](paragraph-setter.md) connects it to the text.

The caller adds a paragraph as a sequence of items:

| Item | Meaning |
|---|---|
| Box | A word, or a part of a word. A line never ends inside a box |
| Space | A line may end here. The space is then on neither line |
| Break | A line may end here, inside a word, at the cost of a penalty. The line then shows something extra, usually a hyphen |
| Forced break | The line ends here |

The breaker passes each line to the caller's `LineSink`, as a range of items.

## The cheapest lines

A breaker that fills each line before it begins the next leaves some lines tight and others with a large gap.
`LineBreaker` instead chooses all the lines of a paragraph together (*total fit*, as in the Knuth-Plass algorithm of TeX, but with a simpler cost).
It may move a word to the next line so that the later lines are more even.

The cost of a line is the sum of these parts:

- the square of the space left on the line, except on a last line, which may be short;
- the penalty of the break at which the line ends;
- `HyphenCosts::inARow`, if the line and the previous line both end at hyphens;
- `HyphenCosts::beforeLastLine`, if the line is a last line and the previous line ends at a hyphen.

A last line ends at a forced break or at the end of the paragraph.
The caller states which breaks show a hyphen, because a break after a dash or inside an address does not.

If a stretch in which no line can end is wider than its line, the breaker puts that stretch on a separate line.
It marks the line as too wide (`Line::overfull`).
No other line is wider than allowed.

The first lines of a paragraph, up to `kMaxFirstLines`, can each have a separate width.
The caller uses this to indent a first line, or to leave space beside a drop cap.

The breaker does not shrink spaces to fit more on a line, and does not avoid a last line with only one short word.

## Memory and long paragraphs

The caller provides an array of *nodes*.
A node is a place where a line could end, with the cheapest way to reach it.
Most places need one node.
If the first lines of a paragraph have separate widths, a place near its start needs one node for each number of lines that could come before the place.
`kUsualNodes` nodes occupy 8 KB, and hold a paragraph of about 250 places.

One more word at the end of a paragraph can change every line before it.
The breaker therefore passes no lines to the sink until the paragraph ends, with two exceptions:

- **The nodes run out.**
  The breaker *settles* the lines in the earlier half of the nodes.
  It chooses them as if the paragraph ended with the items added so far, and passes them to the sink.
  It then computes the remaining places again from the end of the last settled line.
  If a single line contains more places than there are nodes, the breaker ends that line at the latest place.
- **The caller calls `Settle()`**, because it has no memory for more items.

The breaker can thus break a paragraph of any length, but settled lines may cost more than the cheapest ones.
For generated paragraphs of 1,000 to 4,000 words with `kUsualNodes` nodes, the lines cost about 2% more than the cheapest ones on average.

The chapter pager passes a very long paragraph to the breaker in parts ([The chapter pager](chapter-pager.md)).
It ends each part except the last with `Finish(true)`, and the breaker then does not treat the final line of the part as a last line.

## The work of one call

Most calls consider only the nodes within the width of one line.
A call that settles lines is the most expensive, because it considers such nodes again for each remaining place.
`MostWorkFor()` returns the limit, which grows with the square of the number of nodes and does not depend on the paragraph.

## Tests

```
./build/host/tests/layout_tests --gtest_filter='LineBreaker.*'
```

The tests compare the breaker with two slower implementations on generated paragraphs: one tries every possible choice of lines, and the other computes the cheapest lines with unlimited memory.
Other tests use few nodes, extreme widths, and early calls to `Settle()`.
They check that only lines marked as too wide exceed their width, that no box is lost, and that each call stays within `MostWorkFor()`.
