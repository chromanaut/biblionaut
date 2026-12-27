# Reading statistics

`BookViewer::Statistics()` reports estimated reading time in microseconds, pages and characters for the open book and the session.
It includes the time so far on the current page.
Asking twice leaves the counters unchanged.
The viewer keeps the figures in memory and shows none on screen.

## Timing a page

A visit begins when the panel finishes showing a book page.
A page drawn ahead or skipped on the way to another page earns no time.
The viewer pauses the visit at the press that requests a turn or opens the menu.
This excludes time spent preparing the next page, waiting for a refresh, using menus or browsing the library.
A canceled turn or a redraw of the same chapter and page boundaries resumes the visit with the time already spent.
A return after reading another page starts a new visit.
Sleep ends the visit.
Notes and automatic tours earn no time.

`reader::ReadingStats` applies these limits to the sum of the visible intervals in one visit.

| Time on the page | Time credited | Eligible for pace |
|---|---|---|
| Under two seconds | None | No |
| Two seconds through two minutes | Time on the page | Yes |
| Over two minutes | Two minutes | No |

The lower limit excludes rapid turns.
The upper limit bounds the time a page can earn when someone sets the device down.
Neither limit needs a timer to wake the device.
The viewer uses the monotonic clock and does no extra card work.

## Pages, characters and pace

Each visit that earns time counts as one page, including a reread.
The [page drawer](page-drawer.md) supplies the characters in the page's lines even when the viewer hides the footer.
The totals describe the text shown and can count the same passage more than once.

The pace counters pair characters with time for completed visits that meet both limits and end with a [single turn forward](page-route.md) to another book page.
A turn from the last page of one chapter to the first page of the next qualifies.
A backward turn, a chapter or contents jump, skipped pages and a page without characters supply no sample.
Until a qualifying turn, both pace counters are zero.

## Lifetime

The session covers all books since startup or the last card retry.
The viewer keeps separate totals for the four most recently opened books, so switching books needs no growing list.
Opening a fifth drops the least recently opened book's separate totals and leaves the session totals intact.
The viewer matches a book by the hash of its filename, its EPUB size and the checksum of its ZIP directory.
A rename starts a separate count.
Restarting the viewer or retrying the card clears all figures.

## Tests

After a host build, run `build/host/tests/reader_tests --gtest_filter='ReadingStats.*:BookViewer.ReadingStats*'`.
The tests advance a simulated clock and check both time limits, repeated reads, navigation, redraws, menus, sleep, tours and book changes.
