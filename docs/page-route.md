# The page route

The [book viewer](book-viewer.md) owns the page on the panel.
`reader::PageRoute` holds the requests made since that page was shown.
The last leg leads to the pending page.
Earlier legs lead to pages skipped by subsequent presses.

## Taking a press

A menu request waits for the page to reach the panel.
If the book has yet to show its first page, another turn can skip a page only once it has been drawn.
With a page to return to, the opposite turn can reverse even during a search or when all sixteen slots are occupied.
A page turn reverses another page turn and a chapter turn reverses another chapter turn.

The route returns the last skipped leg if one exists.
Otherwise the viewer can keep the displayed page or draw it again when the menu or an import note has replaced it.
The viewer also handles turns that lead beyond the book, using the same skipped destinations.

## Goals and history

The route translates each turn into a [finder goal](page-finder.md).
A note ends its chapter, so Down starts the next chapter.
For Up, [page history](page-history.md) can repeat the original layout of a page the panel showed.
Where it cannot, the viewer replaces the goal with that of a [counted page](page-preparation.md#the-page-that-holds-a-line) if it can.
When the viewer tries a new body class, the route bypasses history and asks the finder to fill the previous page up to the current page's start.
This preserves history if the viewer rejects the new layout.
Before clearing the route, the viewer checks whether a single request for the next page led to the new page.
Only that turn can contribute to [reading pace](reading-stats.md).
Normal turns clear the pending route when the page reaches the panel and keep the history.
Opening another book or changing the layout clears the history too.

## Tests

`tests/unit/reader/page_route_test.cpp` checks the bounds, reversal, menu and first-page rules, notes, and reuse of history.
The viewer tests check that rapid presses, recovery, and cancellation show and save the expected page.
