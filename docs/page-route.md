# The page route

A reader can press again before the page that they requested is on the panel.
If the press is the opposite of that request, the [book viewer](book-viewer.md) returns to the page where the request began.
Otherwise, it skips the requested page and continues from there.
For this, `PageRoute` (`books/page_route.h`) records the requests that the viewer has begun since the panel last showed a page of the book.

Each request is a *leg* of the route, with its [goal](page-finder.md) for the page finder.
The last leg leads to the pending page, which the viewer is finding, drawing, or showing.
The earlier legs lead to the pages that later presses skipped.

## A press while a page is pending

`Pending()` decides what the viewer does with the press:

- **Reverse**: the press is the opposite of the last leg.
  Next page and previous page are opposites, and so are next chapter and previous chapter.
  If the panel has shown a page of this book, the viewer can always reverse, even while it searches for the page or when the route is full.
- **Advance**: the viewer skips the pending page, and begins a new leg from it.
  This needs room in the route, and the finder must have found the page.
  If the panel has not shown a page of this book yet, the viewer skips a page only after it has drawn the page.
- **Wait**: the viewer keeps the press until the pending page is ready.
  A press that opens the menu always waits until the panel shows the page.

To reverse, the viewer calls `Back()`, which removes the last leg and returns the previous leg, which leads to the last skipped page.
If the route has no other leg, the viewer stays on the [displayed page](displayed-page.md), and draws it again if a menu or a notice covers it.
The viewer also uses `Back()` if a request finds no page, such as a turn past the start of the book.

When the panel shows a page, the viewer clears the route.
It first checks whether the route is a single request for the next page, because only such a turn counts for the [reading pace](reading-stats.md).

## From a request to a goal

`Append()` adds a leg, and makes its goal from the request and the current page.

- A note about a chapter counts as the chapter's last page, so the next page after it is the start of the next chapter.
- For the previous page, the [page history](page-history.md) gives the goal that shows a page as the reader saw it before.
  If the history has no such page, the goal is the page that ends where the current page begins, or the end of the previous chapter.
  The viewer replaces that goal with a [counted page](page-preparation.md#the-page-that-holds-a-line) if it can.
- While the viewer tries another [body class](face-setting.md) for the book, the route does not use the history, because the recorded pages have another layout.
  It keeps the history, which is still valid if the viewer rejects the new class.

The viewer clears the history when it opens a book or changes the layout.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='PageRoute.*'
```

The `BookViewer` tests cover fast presses, recovery after a failure, and canceled imports.
