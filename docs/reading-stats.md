# Reading statistics

`BookViewer::Statistics()` reports estimated reading time in microseconds, pages and characters for the open book and the session.
It includes the time so far on the current page.
Asking twice leaves the counters unchanged.
The viewer saves each book's totals on the card and keeps the session in memory.
The [book menu](book-menu.md#reading-statistics) shows reading time and pages for each, along with the open book's progress, speed and estimated time left.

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
The viewer uses the monotonic clock and writes nothing just because time passes.

## Pages, characters and pace

Each visit that earns time counts as one page, including a reread.
The [page drawer](page-drawer.md) supplies the characters in the page's lines even when the viewer hides the footer.
The totals describe the text shown and can count the same passage more than once.

The pace counters pair characters with time for completed visits that meet both limits and end with a [single turn forward](page-route.md) to another book page.
A turn from the last page of one chapter to the first page of the next qualifies.
A backward turn, a chapter or contents jump, skipped pages and a page without characters supply no sample.
Until a qualifying turn, both pace counters are zero.

## Speed and time left

The menu divides the book's total time on qualifying pages by their total characters to get microseconds per character.
It uses this average across sessions to show characters per minute and to estimate the time to read the remaining characters.
The current visit can count toward time and pages before it supplies a pace sample.
**Learning** means the book needs a qualifying turn.
**Unavailable** means the viewer lacks a usable count of the remaining text.

The viewer records characters remaining in the chapter and book with the [displayed page](displayed-page.md#the-percentage).
The book count uses the same [estimate for missing chapters](book-progress.md#calculation) as the percentage, before rounding.
Opening the statistics needs no additional reads from the card.
A tilde marks an estimated percentage or time.
The menu rounds time left to the nearest minute, shows **<1 min** for a shorter passage and **Done** at the end.

## Lifetime

The session covers all books since startup or the last card retry.
Past sessions contribute only to the book totals.
The viewer keeps totals for the four most recently opened books in memory and reads the others from the card when they open.
It matches a book in memory by the hash of its filename, its EPUB size and the checksum of its ZIP directory.
Renaming the EPUB can start a separate count.
Replacing an EPUB with another of a different size or directory checksum starts a new count.

## Saving totals

After three minutes of credited time on completed pages since the last save attempt, the viewer saves the book totals with the next [reading position save](reading-progress.md).
The viewer writes the place and settings first.
Statistics have no deadline of their own and never keep an idle reader awake.
If power fails, any reading since the last successful save can be lost.

Leaving for the library, changing books and going to sleep also save changed totals.
These saves include the current visit even if the reading position stayed the same.
Returning from the library resumes the visit.
The next save replaces the earlier snapshot, so the visit counts once.
A tour neither reads nor writes statistics.

After a read error, the viewer keeps new activity in memory and tries to read the file again before saving.
Only once it knows the previous totals can it add the new activity and write the result.
A failed write leaves the totals in memory for the next save attempt.
A restart, a card retry or opening enough other books to evict the book discards any unsaved activity.
The shelf logs errors and lets reading and sleep continue.

## Files on the card

Each file in `/.biblionaut/stats` has the [bundle's name](book-shelf.md).
A responsiveness test build uses `/.biblionaut/test-stats`.
Each file uses two 512-byte [slots](storage.md), written in turn.
The first save writes one slot.
A save writes one sector and syncs the file.
After an interrupted write the viewer reads the newest whole slot.
The table gives the byte offsets of the little-endian fields in each slot.

| Offset | Bytes | Field |
|---|---|---|
| 0 | 4 | `BNRS` |
| 4 | 2 | Format version 1 |
| 6 | 2 | Zeros |
| 8 | 4 | Sequence number |
| 12 | 4 | EPUB size in bytes |
| 16 | 4 | EPUB ZIP directory checksum |
| 20 | 8 | Credited microseconds |
| 28 | 8 | Pages |
| 36 | 8 | Characters |
| 44 | 8 | Microseconds used for pace |
| 52 | 8 | Characters used for pace |
| 60 | 448 | Zeros |
| 508 | 4 | CRC-32 of the preceding 508 bytes |

## Tests

After a host build, run `build/host/tests/reader_tests --gtest_filter='ReadingStats.*:BookViewer.ReadingStat*:BookMenu.*:BookProgress.*'`.
The tests advance a simulated clock and check both time limits, repeated reads, navigation, redraws, menus, sleep, tours and book changes.
They check the figures on screen after a restart and while the next page is being prepared.
They also check restarts, a replaced EPUB, eviction, read and sync failures and a simulated loss of power during a sector write.
