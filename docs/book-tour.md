# The tour of the books

On a tour, the [book viewer](book-viewer.md) turns pages in each book by itself, so that you can time the viewer on a device without pressing buttons.
A firmware built with `-DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=ON` makes a tour after it starts.
The desktop application makes a tour if both `BN_BOOK` and `BN_BOOK_TOUR` are set.
[The viewer's document](book-viewer.md#how-it-works-a-turn-at-a-time) shows what a tour on an X4 logs.
To time the import of the books too, [clear their cache](book-viewer.md#clearing-the-cache-for-a-cold-tour) before the tour.

## The requests

`reader::BookTour` (`books/book_tour.h`) chooses each request, and the viewer acts on it.
In each book, the tour shows `kForward` pages from the start, and then goes `kBack` pages back.
It then requests the next book.

If a request leads to no page, because the book has no next page or the card failed to read it, the tour counts the request as a page.
It also counts a note as a page.
The tour therefore leaves a short book, or a book that the viewer cannot open, after the same number of requests as any other.
While a tour runs, the viewer does not show [the end of the book](book-viewer.md#the-end-of-the-book).

The buttons work during a tour, and the tour counts each page that a press requests.

## When the viewer acts on a request

The viewer acts on a request after it has finished all the work that it does ahead, including the import of other chapters.
This simulates a reader who turns the page only after reading it.
The viewer times the page from the moment it takes the request.

While a tour runs, the viewer begins to import ahead as soon as it has shown a page, without the usual delay.
The device does not go to sleep by itself.

If the panel fails, the tour drops its request.
It continues after a press has [started the panel again](panel-recovery.md) and the viewer has shown a page.

## The saved data

Every tour must show the same pages, so the viewer neither reads nor saves the [place](reading-progress.md) or the [settings](settings.md).
It also neither reads nor saves the [page count](page-index.md) of the open chapter, and counts the chapter's pages again.
If a [section](section-pages.md) continues in other chapters, the viewer does read and save the counts of those chapters.
It adds nothing to the [reading statistics](reading-stats.md).
These rules apply until the device restarts, even after the tour is done.

## The end of a tour

A tour begins with the first book in the folder.
After each book, the [screen switcher](screens.md#the-screen-switcher) lists the folder to find the next one.
If there is no next book, the tour ends, and logs `book: the tour is done.`.
If the switcher cannot list the books, the tour stops, and logs the reason, such as `book: the tour stopped: cannot list the books (failed)`.
After that, only presses turn pages.

## Tests

The `BookTour` tests check the order of the requests.
The `BookViewer` and `ScreenSwitcher` tests run whole tours, also with books and cards that fail, and `e2e.BookViewer` runs one in the desktop application.
