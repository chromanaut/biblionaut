# Reading statistics

The firmware measures reading time, pages, and characters for the current session, for each book, and for all books together (the *lifetime* totals).
It saves the totals of each book and the lifetime totals on the card, and keeps those of the session in memory.
A session begins when the device starts, when the reader retries the card, or when the reader clears all history.
The [book menu](book-menu.md#reading-statistics) shows all of these totals, the reading speed, and the time left in the book.
The [Stats tab](screens.md#library-statistics) beside the library shows the session and lifetime totals without an open book.

On a device with a clock, both menus also show the time read on each of the last 30 days, and the reader can set a daily goal.

| Part | Work |
|---|---|
| `ReadingStats` in `books/reading_stats.h` | times each page, and keeps the totals |
| `ReadingCalendar` in `books/reading_calendar.h` | assigns the time to dates, and keeps the goal and the streaks |
| `StatsStore` in `books/stats_store.h` | reads and writes the files on the card, for the [shelf](book-shelf.md) |
| `settings/stats_rows.h` | the rows that both menus show |
| `reader/src/book_menu_stats.cpp` | the lists of the book menu, with the goal and the resets |
| `LibraryStats` in `library/library_stats.h` | the lists of the Stats tab, with the goal and the option to clear all history |

The [book viewer](book-viewer.md) has the only `ReadingStats`, and the [screen switcher](screens.md#the-screen-switcher) passes it to the Stats tab.

## Timing a page

A *visit* to a page begins when the panel has finished showing the page.
The viewer pauses the visit at the press that turns the page or opens the menu.
The time therefore excludes layout, refreshes, menus, and the library.
If the viewer cancels the turn or shows the same page again, the visit continues with the time that it already has.
The visit ends when the viewer shows another page, or when the device goes to sleep.

Notes, pages that the viewer skips, and [tours](book-tour.md) do not count.

`ReadingStats` credits the visible time of each visit as follows:

| Time on the page | Credited | Counts for the speed |
|---|---|---|
| less than `kMinimumUs` (2 seconds) | nothing | no |
| up to `kMaximumUs` (2 minutes) | all of it | yes |
| more than that | `kMaximumUs` | no |

The minimum excludes pages that the reader only turns past.
The maximum limits the error if the reader puts the device down with a page open.
Neither needs a timer that wakes the device, because `ReadingStats` calculates the time only when the visit pauses, or when a menu reads it.

Each visit with credited time counts as one page, with the characters of the lines on it, which the [page drawer](page-drawer.md) supplies.
A page that the reader visits twice counts twice.

## Speed and time left

The speed is the recent pace of the open book, in microseconds per character.
The menu shows it in characters per minute.
A visit counts for the speed only if it is within both limits, its page has characters, and it ends with a [single turn forward](page-route.md).
The turn must lead to another page of text, which can be in the next chapter.

After each such visit, `ReadingStats` reduces the earlier time and the earlier number of characters by an eighth, and then adds the time and the characters of the visit.
The pace is the quotient of the two sums.
It therefore follows a change of speed, and a short page has less influence than a long one.
The book's file contains the sums, so the pace continues in the next session.
A record from older firmware has only the total time and characters.
`ReadingStats` then begins with their average, and gives it at most the weight of one page.

The time left is the pace multiplied by the number of characters after the [page shown](displayed-page.md#the-percentage), in the chapter or in the book.
[`BookProgress`](book-progress.md#calculation) supplies the number for the book, and estimates the chapters that are not imported.
The menu does not read the card to show the time left.

The menu shows a time left with a tilde, rounded to the nearest minute, and **<1 min** for less than a minute.
The menu can show one of these texts instead of the speed or the time left:

- **Learning**: the book has no pace yet.
- **Unavailable**: the viewer does not know how many characters are left.
- **Done**: no characters are left.

## Daily reading

If the device has a [clock](wall-clock.md) with a valid date, the [book menu](book-menu.md#daily-reading) and the Stats tab show the time read on each day, and compare it with the goal.
Without a valid date, `ReadingCalendar` does nothing, and the other statistics work as usual.

The viewer reads the clock at startup and when the reader retries the card.
After that, `ReadingCalendar` calculates the local time from the monotonic clock, so a page turn needs no request to the clock chip.
When the reader sets the clock in a menu, `ReadingCalendar` uses the new time at once.
Time that it has already credited stays on its date.

The limits for a visit apply to the whole visit, even across midnight.
`ReadingCalendar` splits only the credited time.
For example, a page that stays on the panel for ten minutes from 23:59:30 earns 30 seconds on the first day and 90 seconds on the next.
If the reader opens the menu before the visit has reached `kMinimumUs`, `ReadingCalendar` keeps the time as pending until the visit qualifies or ends.

`ReadingCalendar` has a record for each of `kDays` days, at the index that is the day's number modulo `kDays`.
A record also contains the full day number, so a record from an earlier month does not count, and days without reading need no work.
The list of the last 30 days includes today, and shows no day before 1 January 2000.

### Streaks

Each day with credited time counts as a day read, whether or not the reader met the goal.
The current streak is the run of such days that ends today or yesterday, so it ends only after a whole day without reading.

A streak can be longer than the records, so `ReadingCalendar` also keeps the last day read, the length of the run that ends there, and the longest run.
If the daily file does not have these values, `ReadingCalendar` calculates them from the days in the file.

The reader can set the clock back, which puts some of the days read in the future:

- If today is still within the run, the current streak is the part of the run up to today.
- If today is before the run, the current streak starts again from the recorded days up to today.
- A day in the future does not count until it arrives.
  The longest run does not change.

## Lifetime totals

The lifetime totals begin with the first use of a firmware that records them.
The firmware does not add up the files of the books.

A book counts as finished once the reader has visited the last page of its last chapter for `kMinimumUs`, if the importer could import that chapter completely.
A last page may have only a few words.
The book therefore also counts after a shorter visit if the reader turns forward from that page to [the end of the book](book-viewer.md#the-end-of-the-book) (`PassEnd()`).
A flag in the book's file prevents a second count for the same book.

The count and the flag are in two files, and the power can fail between the two writes.
So the lifetime file records which book it has just counted, in the same write as the new count.
If the device restarts, or if the write to the book's file fails, `StatsStore::RepairFinish()` reads the book's file, and sets the flag if it is missing.
The firmware calls it before it writes the lifetime file again.
The firmware can repeat this step without counting the book twice.

## Saving totals

Statistics do not set a deadline for a save, so they do not keep an idle device awake.
The viewer saves them after the [reading position and the settings](reading-progress.md), in two cases:

- at the next save of the reading position, if the book has gained `kCheckpointUs` of credited time since the last attempt, or if the reader changed the goal;
- before it opens another book, shows the library, or sleeps, if the totals changed.

A power failure can therefore lose the reading since the last save.

A save in the second case includes the visit that is still open.
If the reader returns from the library to the same page, the visit continues.
The next save replaces the earlier figures, so the visit counts once.

If the card fails to read a file, the viewer keeps the new reading in memory, and reads the file again before the next save.
It writes only after it knows the earlier totals.
If a write fails, it tries again at the next save.
In both cases the shelf logs the error, and the reader can continue to read.

`ReadingStats` keeps the last `kRecentBooks` books in memory.
The firmware loses unsaved reading if the device restarts, or if the reader retries the card.
It also loses the unsaved reading of a book if the reader opens so many other books that `ReadingStats` drops that book from memory.

## Resetting statistics

The [book menu](book-menu.md#manage-statistics) can reset one book or clear all history, and the Stats tab can clear all history.

**To reset one book**, the firmware writes an empty record for it, which keeps the finished flag.
The session and the lifetime totals do not change.
If a visit is open, only its time after the reset counts for the book, and the visit does not count for the speed.

**To clear all history**, the firmware does not rewrite the file of each book.
Instead, each record contains a *generation*, and the lifetime file has the current generation.
The firmware writes a lifetime record with totals of zero and the next generation.
It clears the totals in memory, including those of the session.
From then on, it ignores the figures in all records of older generations, but still uses the goal in the daily file.
It then writes the same record to the second slot, so that the reset survives damage to either slot.
If only the second write fails, the history is already cleared, but the menu shows that the save failed and lets the reader try again.

The reset does not erase the old sectors, and firmware that does not know generations still reads the old records.

## Files on the card

The files are in `/.biblionaut/stats`, or in `/.biblionaut/test-stats` for the firmware that tests responsiveness.
Each is a [slot file](storage.md): two slots of 512 bytes, which the firmware writes alternately, so that an interrupted write leaves the previous record.
Numbers are little-endian.
The files are independent, so a power failure can leave one newer than another.

A book's file has the name of its [bundle](book-shelf.md).
It applies to an EPUB with the same file name, size, and ZIP directory checksum, so a renamed or changed EPUB starts new totals.

| Offset | Bytes | Field |
|---|---|---|
| 0 | 4 | `BNRS` |
| 4 | 2 | Format version 1 |
| 6 | 1 | 1 if the book is finished, otherwise 0 |
| 7 | 1 | Zero |
| 8 | 4 | Sequence number |
| 12 | 4 | EPUB size in bytes |
| 16 | 4 | EPUB ZIP directory checksum |
| 20 | 8 | Credited microseconds |
| 28 | 8 | Pages |
| 36 | 8 | Characters |
| 44 | 8 | Microseconds of the visits that count for the speed |
| 52 | 8 | Characters of those visits |
| 60 | 4 | Weighted microseconds of the recent pace |
| 64 | 8 | Weighted characters of the recent pace, in units of 1/65,536 of a character |
| 72 | 16 | Zeros |
| 88 | 4 | Generation |
| 92 | 416 | Zeros |
| 508 | 4 | CRC-32 of the preceding 508 bytes |

### The lifetime file

The file `lifetime` has the same first and last fields, with `BNRL` and version 1.
All other bytes that the table omits are zero.

| Offset | Bytes | Field |
|---|---|---|
| 12 | 8 | Credited microseconds |
| 20 | 8 | Pages |
| 28 | 8 | Books finished |
| 36 | 4 | Size of the EPUB that this record counted as finished |
| 40 | 4 | ZIP directory checksum of that EPUB |
| 44 | 1 | Length of its file name, or 0 if this record counted no book |
| 88 | 4 | Generation |
| 92 | 255 | Its file name |

### The daily file

The file `daily` contains the goal, the days, and the streaks.
The viewer reads it when the reader opens a book or the Stats tab.
The book menu changes the goal in memory, and the viewer writes it at the next save.
The Stats tab may have no open book, and therefore no later save, so it writes the goal before it shows the change.

| Offset | Bytes | Field |
|---|---|---|
| 0 | 4 | `BNRD` |
| 4 | 2 | Format version 1 |
| 6 | 1 | Goal in minutes, or 0 for Off |
| 7 | 1 | 30 if the record has the days at 92, or 0 if older firmware wrote it |
| 8 | 4 | Sequence number |
| 12 | 70 | 7 days, each at its number modulo 7 |
| 82 | 2 | Last day read |
| 84 | 2 | Length of the run that ends on that day |
| 86 | 2 | Longest run |
| 88 | 4 | Generation |
| 92 | 300 | 30 days, each at its number modulo 30 |
| 392 | 116 | Zeros |
| 508 | 4 | CRC-32 of the preceding 508 bytes |

Each day has a 2-byte number, and then 8 bytes for the credited microseconds.
Day 1 is 1 January 2000, and number 0 marks an empty place.

The seven days at 12 are for older firmware, which does not know the 30 days.
This firmware writes both, and reads the seven only if byte 7 is not 30.
If older firmware saves the file, only the seven days are left.

The firmware ignores a day that has an invalid number, is in the wrong place, or has more than 24 hours.
It reads an unknown goal as Off.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='ReadingStats.*:ScreenSwitcher.LibraryStats*:ScreenSwitcher.StatsTab*:BookViewer.ReadingStat*:BookMenu.*'
```

The tests use a simulated clock and a simulated card, which can fail a read or a write, or lose power during one.
