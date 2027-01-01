# The tour of the books

A tour moves the [book viewer](book-viewer.md) through the books by itself, so that the viewer can be timed on a device with nobody at the buttons.
A firmware built with `-DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=ON` makes one, and so does the desktop application when `BN_BOOK_TOUR` is set as well as `BN_BOOK`.
[The viewer's document](book-viewer.md#how-it-works-a-turn-at-a-time) shows what a tour on an X4 logs.
To time the work of preparing the books too, [clear their cache](book-viewer.md#clearing-the-cache-for-a-cold-tour) before the tour.

## What it requests

`reader::BookTour` chooses each request, and the viewer acts on it.
In each book, the tour shows six pages forward from the start, the first page among them, and then two pages back.
It then requests the next book.

A request that leads to no page counts as a page: there is no page after the last, or the card failed to read one, and the page shown stays.
The viewer does not show [the end of the book](book-viewer.md#the-end-of-the-book) for a tour's request.
A note counts as a page too.
So the tour leaves a short book, or one that the viewer cannot open, after as many requests as any other.

The buttons work during a tour, and a page that a press requests counts as one of the tour's.

## When the viewer acts on a request

A request waits until the viewer has nothing more to do ahead, imports ahead included, as a person reading turns a page once it is read.
The viewer times the page from when it takes the request.
On a tour, the viewer begins to import ahead as soon as a page is shown, and does not wait for the page to rest.
Until the tour is done, the device does not go to sleep by itself.

If the panel fails, the tour drops its request.
Once a press has [started the panel again](panel-recovery.md) and the viewer has shown a page, the tour goes on.

## What it leaves alone

On a tour, the viewer neither reads nor saves a [place](reading-progress.md) or the [settings](settings.md), so that every tour shows the same pages.
It neither reads nor saves the [page count](page-index.md) of the open chapter either, and counts the chapter's pages again.
Where a [section](section-pages.md) continues in other chapters, it does read and save the counts of those.
It adds nothing to the [reading statistics](reading-stats.md).
All of this holds until the next start, also once the tour is done.

## How it ends

The tour begins with the first book, and the [screen switcher](screens.md#the-screen-switcher) lists the folder for the book after each one.
Where there is none, the tour is done, and the viewer logs that (`book: the tour is done.`).
If the switcher cannot list the books, the tour stops, and the viewer logs why: `book: the tour stopped: cannot list the books (failed)`.
From then on, only presses turn pages.

## Checks

The `BookTour` tests check the order of the requests, when one waits, and what the tour logs as it ends.
The `BookViewer` and `ScreenSwitcher` tests run whole tours: over short books, past a book that the viewer cannot open, with imports ahead, with places and settings on the card, with a card that fails to read a page, and with a listing that fails.
`e2e.BookViewer` runs one in the desktop application.
