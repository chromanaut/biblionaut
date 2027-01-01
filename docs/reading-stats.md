# Reading statistics

`BookViewer::Statistics()` reports estimated reading time in microseconds, pages, and characters for the open book and the session.
It includes the time so far on the current page.
Asking twice leaves the counters unchanged.
The viewer saves book and lifetime totals on the card and keeps the session in memory.
The [book menu](book-menu.md#reading-statistics) shows reading time and pages for each, along with the open book's progress, speed, and estimated time left.

The [Stats tab](screens.md#library-statistics) beside the library shows the lifetime and session totals without requiring an open book.
The reader can clear all history there, even without a clock.
With a valid local date, the tab also shows daily history and streaks and lets the reader set a goal.
Opening the tab loads any missing shared records through the shelf, including the usual recovery of an interrupted finish.
It never scans the book files to add their totals.
Browsing the rows uses the same paused counters as the book menu.

## Where the work happens

- `ReadingStats` tracks page visits, book totals, and the session.
  It gives `ReadingCalendar` the same capped interval when displaying a running visit and when crediting it.
- `ReadingCalendar` assigns intervals to local dates and tracks the daily goal and streaks.
- `StatsStore` reads the generation, coordinates recovery, and writes all three record types using one shared buffer.
  The shelf supplies the card and the current book name.
- `settings/stats_rows.h` holds the rows that both menus show.
- `reader/src/book_menu_stats.cpp` arranges the rows of the book menu and handles its goal and reset choices.
- `LibraryStats` arranges the rows of the Stats tab and handles the same choices there.
  `ScreenSwitcher` makes it from the viewer's `ReadingStats`, so the viewer and the tab do not depend on each other.

## Timing a page

A visit begins when the panel finishes showing a book page.
A page drawn ahead or skipped on the way to another page earns no time.
The viewer pauses the visit at the press that requests a turn or opens the menu.
This excludes time spent preparing the next page, waiting for a refresh, using menus, or browsing the library.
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

## Pages, characters, and pace

Each visit that earns time counts as one page, including a reread.
The [page drawer](page-drawer.md) supplies the characters in the page's lines even when the viewer hides the footer.
The totals describe the text shown and can count the same passage more than once.

The pace counters pair characters with time for completed visits that meet both limits and end with a [single turn forward](page-route.md) to another book page.
A turn from the last page of one chapter to the first page of the next qualifies.
A backward turn, a chapter or contents jump, skipped pages, and a page without characters supply no sample.
Until a qualifying turn, both pace counters are zero.

## Speed and time left

The menu uses the book's recent pace for characters per minute and for time left in the chapter and book.
Each qualifying turn keeps seven eighths of the previous weighted time and character count, then adds the time and characters from the page just read.
Dividing the weighted time by the weighted characters gives microseconds per character.
This lets the estimate follow a change in speed while giving short pages less influence.
The cumulative counters stay separate.

The viewer saves the weighted values with the book's usual checkpoints so the estimate carries across sessions.
Older records supply the book's cumulative pace with at most two minutes of weight.
The current visit can count toward time and pages before it supplies a pace sample.
**Learning** means the book needs a qualifying turn.
**Unavailable** means the viewer lacks a usable count of the remaining text.

The viewer records characters remaining in the chapter and book with the [displayed page](displayed-page.md#the-percentage).
The book count uses the same [estimate for missing chapters](book-progress.md#calculation) as the percentage, before rounding.
Opening the statistics needs no additional reads from the card.
A tilde marks an estimated percentage or time.
The menu rounds time left to the nearest minute, shows **<1 min** for a shorter passage and **Done** at the end.

## Daily reading

With a [wall clock](wall-clock.md) that knows the local date, the [book menu](book-menu.md#daily-reading) offers a daily time goal and a weekly view of reading across books.
Choose **Last 30 days** there or in the library’s **Stats** tab to see total time, days read, and a row for each date.
The rolling period includes today and the previous 29 local dates, stopping at 1 January 2000.
Dates without a recorded time show zero, including dates missing from an older card.
The reader can change the goal or turn it off without changing the recorded times.
The bars compare each day with the current goal.
The viewer does not assign past book totals to dates.

At startup and on a card retry the viewer reads the local date and time once.
It advances that time with the monotonic clock, so a page turn makes no additional request to the clock chip.
Setting the clock from library settings or the book menu updates the date immediately.
The viewer loads daily history when the reader opens a book or the library’s Stats tab.
Previously credited time stays on its original date.
Without a clock or a valid reading, the viewer leaves daily history alone and keeps measuring sessions and books.
A tour skips the clock and daily file entirely.

The same two-second minimum and two-minute cap apply to each visit, even across midnight.
Only visible intervals contribute.
For example, a page left up from 23:59:30 for ten minutes earns 30 seconds that evening and 90 seconds the next morning.
A pause before the minimum keeps that time pending until the whole visit qualifies or ends.
The viewer splits time at local midnight without scheduling a wakeup.
It keeps 30 records indexed by day number modulo 30 and checks the full day number before counting a record.
A long gap therefore needs no work to fill in missed dates.

### Weekly totals and streaks

The last seven days include today and the six dates before it.
Any credited time on a date counts as a day read, independently of the goal.
The current streak ends on today or yesterday.
A full missed day breaks it.
The viewer keeps the last date read, the run ending on that date, and the longest run.
On older cards the seven saved dates seed these figures.
Moving the clock back within a run keeps the part through today, even when it spans more than a week.
Moving it back before that run starts a new count from the available dates through today.
Future dates do not extend the count until they arrive, and the longest run stays on record.

## Lifetime

Both devices count time and pages across books and sessions, starting with the first use of lifetime tracking.
The viewer does not scan older book files or add their past totals.
A qualifying visit to the final page of the last complete chapter in the book counts one finish.
So does a shorter visit that ends with a press forward to [the end of the book](book-viewer.md#the-end-of-the-book): a last page can hold a few words, and the visit pauses while that page is shown (`PassEnd()`).
A flag in the book record prevents counting the same book again on a reread.
The same book identity rules apply to finishes and book totals.

The lifetime slot commits the increment and the identity of the book together, before the book file records the flag.
After a restart or an unsuccessful book write, the viewer checks that flag before accepting another lifetime save.
If it is missing, the viewer sets it, keeping any previous totals for the same edition and generation.
Repeating this recovery cannot increment the count.
A failed lifetime write leaves a new finish pending with its cached book.
Saving another book excludes that pending finish.

## Memory

On the X3 and X4, `ReadingStats` takes 1,000 bytes in the viewer, including the lifetime totals, 30 dates, and four books.
The [shelf](book-shelf.md) uses the same space for the daily file, the lifetime file, a book's statistics, and its reading position.
The session covers all books since startup, the last card retry, or the last reset of all history.
Past sessions can contribute to book totals and daily history.
The viewer keeps totals for the four most recently opened books in memory and reads the others from the card when they open.
It matches a book in memory by the hash of its filename, its EPUB size, and the checksum of its ZIP directory.
Renaming the EPUB can start a separate count.
Replacing an EPUB with another of a different size or directory checksum starts a new count.

## Saving totals

After three minutes of credited time on completed pages since the last save attempt, the viewer saves the book totals with the next [reading position save](reading-progress.md).
The viewer writes the place and settings first.
Statistics have no deadline of their own and never keep an idle reader awake.
If power fails, any reading since the last successful save can be lost.

Leaving for the library, changing books, and going to sleep also save changed totals.
These saves include the current visit even if the reading position stayed the same.
Returning from the library resumes the visit.
The next save replaces the earlier snapshot, so the visit counts once.
A tour neither reads nor writes statistics.

After a read error, the viewer keeps new activity in memory and tries to read the file again before saving.
Only once it knows the previous totals can it add the new activity and write the result.
A failed write leaves the totals in memory for the next save attempt.
A restart, a card retry, or opening enough other books to evict the book discards any unsaved activity.
The shelf logs errors and lets reading and sleep continue.

## Resetting statistics

The [menu](book-menu.md#manage-statistics) asks for confirmation with Cancel selected.
Resetting one book writes an empty book record that keeps its lifetime finish flag.
Only the part of the current visit after the reset can count for the book, within the original page limit.
This partial page supplies no pace sample.
The session and lifetime totals keep the whole visit.

Clearing all history writes a new lifetime slot with zero totals and the next generation number.
The first successful write commits the reset and clears the cached books, session, current visit time, dates, and streaks.
The viewer then writes the same generation to the other slot so either sector can recover the reset.
If the second write fails, the reset has already taken effect and the menu offers a retry before reporting success.
It reads the generation before using any book or daily figures and ignores figures from older generations.
The goal is independent of the generation.
This takes the same number of writes for any library size.
It does not erase old sectors.
Older firmware that ignores the generation can still read old records.

## Files on the card

Each book file in `/.biblionaut/stats` has the [bundle's name](book-shelf.md).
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
| 6 | 1 | Finished flag, one when finished |
| 7 | 1 | Zero |
| 8 | 4 | Sequence number |
| 12 | 4 | EPUB size in bytes |
| 16 | 4 | EPUB ZIP directory checksum |
| 20 | 8 | Credited microseconds |
| 28 | 8 | Pages |
| 36 | 8 | Characters |
| 44 | 8 | Microseconds used for pace |
| 52 | 8 | Characters used for pace |
| 60 | 4 | Weighted microseconds |
| 64 | 8 | Weighted characters in units of 1/65,536 of a character |
| 72 | 16 | Zeros |
| 88 | 4 | Generation |
| 92 | 416 | Zeros |
| 508 | 4 | CRC-32 of the preceding 508 bytes |

### The lifetime file

The file `lifetime` uses the same two slots with magic `BNRL` and version 1.
Offsets 12, 20, and 28 hold eight bytes each for credited microseconds, pages, and books finished.
A slot that adds a finish stores the EPUB size and directory checksum as four bytes each at 36 and 40.
Byte 44 gives the length of the EPUB filename at 92, up to 255 bytes.
A zero length, including on older cards, means no finish to check.
A later lifetime save can omit the filename once the book flag is durable.
Offset 88 holds the four-byte generation, initially zero in all three formats.
Other unused bytes are zero.
The viewer adds this session to the time and pages it read at startup, so a repeated save includes each visit once.
The files save independently, so a power loss can leave the totals out of step.

### The daily file

The file `daily` in the same folder uses two slots of its own with the same protection against interrupted writes.
The viewer loads it on demand and retries a failed read before saving.
It combines any new reading with the saved days only once.
It writes changes at the same checkpoints as book totals, or at the next reading position save after a change of goal in the book menu.
The library may have no open book, so it writes a new goal directly to the daily file before applying it.
A failed write leaves the previous goal in effect and the menu open for another attempt.
The two files save independently, so an interrupted save can leave one more recent than the other.

| Offset | Bytes | Field |
|---|---|---|
| 0 | 4 | `BNRD` |
| 4 | 2 | Format version 1 |
| 6 | 1 | Goal in minutes, zero for Off |
| 7 | 1 | History length, 30 for the extended record or zero on older cards |
| 8 | 4 | Sequence number |
| 12 | 70 | Seven records indexed by day number modulo seven for older firmware |
| 82 | 2 | Last day read |
| 84 | 2 | Consecutive days ending on that day |
| 86 | 2 | Longest streak in days |
| 88 | 4 | Generation |
| 92 | 300 | Thirty records indexed by day number modulo 30 |
| 392 | 116 | Zeros |
| 508 | 4 | CRC-32 of the preceding 508 bytes |

Each record holds a two-byte day number followed by eight bytes of credited microseconds.
The reader uses only the 30 records when the history length is 30.
Otherwise it imports the seven records, putting each date in its new position.
Each save also writes the newest date for each of the seven old positions in the same sector.
If older firmware saves the daily file, its new slot retains only the shorter history.

Day 1 is 1 January 2000 and day 0 marks an empty record.
The reader skips records with an invalid day, a day in the wrong position, or more than 24 hours of reading.
A goal outside the choices defaults to Off.

## Tests

After a host build, run `build/host/tests/reader_tests --gtest_filter='ReadingStats.*:ScreenSwitcher.LibraryStats*:ScreenSwitcher.StatsTab*:BookViewer.ReadingStat*:BookMenu.*:BookProgress.*'`.
The tests advance a simulated clock and check both time limits, repeated reads, navigation, redraws, menus, sleep, tours, and book changes.
They check the figures on screen after a restart and while the next page is being prepared.
They split a capped visit at midnight, pause before a visit qualifies, change a goal without turning a page, and simulate a missing or unset clock.
They also check restarts, a replaced EPUB, eviction, read and sync failures, and a simulated loss of power during a sector write.
