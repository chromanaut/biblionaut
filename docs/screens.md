# Screens

A screen draws what the device shows, and handles each press and touch.
The application (`reader::App`) runs one screen, through the interface `ui::Screen` (`ui/screen.h`).
If an entry point gives the application no screen, the application shows the test pattern.

In the firmware for reading books, that one screen is the screen switcher, which shows the [book viewer](book-viewer.md), the library, or the Settings and Stats tabs beside the library.
This document describes the switcher, the library, and the tabs.
It also describes two shared parts:

- the desk, which holds what a screen draws with;
- the panel cycle, which shows a page and puts the panel to sleep.

## The desk

`ui::Desk` (`ui/desk.h`) holds the parts that a screen needs to draw:

- the faces of the fonts image (`draw::FontImage`, [Fonts](fonts.md));
- the setting that chooses faces for a text, and the measure that measures the text ([The face setting](face-setting.md));
- the [glyph panel](glyph-panel.md), which keeps the list of a page's glyphs and sends the page to the panel;
- the [menu drawer](menus.md#drawing-a-menu), which draws menus and notes.

`Desk::Start()` opens the fonts image, and then starts the panel, which allocates the memory for a page.
If either fails, `Start()` logs the reason.
`Desk::ChooseFaces()` chooses the serif for a screen's own pages, or the sans if the image has no serif.

The book viewer, the library, and the tabs share one desk, and only one of them uses it at a time, for two reasons:

- **Memory**: an X4 has no room for a second glyph panel.
- **Faces**: the fonts image holds at most `FontImage::kMostHeld` faces at once, for everything that draws from it.

The book viewer's menu also draws at this desk.
Before the viewer draws the menu, it calls `PageFinder::MakeRoomForScreen()` ([The page finder](page-finder.md)), so that the menu's faces fit.
If the image holds more than `PageFinder::kKeptFaces` faces, the page finder abandons the layouts that it measured in those faces, and releases all faces.

The [controls viewer](controls.md) has its own desk.
The drawing viewer does not use the fonts image, so it has no desk.

## The screen switcher

`reader::ScreenSwitcher` (`app/screen_switcher.h`) owns the desk, the [book shelf](book-shelf.md), the [settings session](settings.md#responsibilities), and the screens.
It passes each call from the application to the current screen.
When the switcher searches for the first or next book, it gives the shelf a foreground deadline and the input queue so the shelf can yield between reads.
When the screen changes, the switcher passes the waiting button presses to the new screen.
It drops the waiting taps and swipes, because the reader made them on the old screen.

**At startup** the switcher shows one of these:

1. **The saved book**, at its saved place, if the card still holds its EPUB.
   The switcher looks for the file at the saved path (`BookShelf::FindBook()`), so it does not have to list the folder.
2. **The library** instead, with the saved book first, if the device went to sleep there ([Waking in the library](#waking-in-the-library)).
3. **The library**, without a book to return to, if there is no saved book or the card no longer holds it.

A [tour](book-tour.md) ignores the saved settings, so it starts at the first book on the card.
After each book, the switcher opens the next one, until no book is left.
To find the first book, or the book after the open one, the switcher lists the folder over several turns (`BookShelf::ListTurn()`).
If a listing fails, the tour stops and logs the error.

**The saved page count.**
The book viewer may still have a [page count to save](page-preparation.md#saved-counts) when the reader leaves the book.
The switcher does one step of that save in each turn in which the library or a tab has nothing else to do.
It finishes the save before it puts the panel to sleep.

**Memory.**
The switcher is one block of the heap, and `app/firmware/main/app_main.cpp` limits its size ([The largest block the heap can allocate](checks.md#the-largest-block-the-heap-can-allocate)).
The screen for Settings and Stats is a separate block, which the switcher allocates only while one of those tabs is open.
The screen therefore uses no memory while the reader reads a book.
On a device without PSRAM the switcher also owns the [reader workspace](import-memory.md#reader-workspace), which the screens use in turn.

### An empty battery

Before the application [switches the device off because its battery is empty](power.md#switching-off-when-the-battery-is-low), it calls the screen's `SleepOnEmptyBattery()` instead of `Sleep()`.
The switcher then sets `Desk::batteryEmpty`, and goes to sleep as usual.
Each of its screens uses that flag to choose [its message](sleep-drawer.md#the-screens).

The library's warning about an [incompatible card](storage.md#cards-sharing-the-display-bus) stays on the panel during an ordinary sleep, without a message about waking.
If the battery is empty, the library adds the message at the foot of the warning.

`tests/unit/reader/empty_battery_test.cpp` tests these messages.

## The library

`reader::LibraryScreen` (`library/library_screen.h`) shows the books on the card, one page at a time.
It is a [menu](menus.md#a-menu-on-a-screen) with [tabs](#the-tabs) above it.

If a book is open, it is the first row, under the heading "Continue".
When the reader leaves a book, the [mark](menus.md#a-menu) starts on that row, so that one press returns to the book.
The other books are under "All books": first the books that have been read, the most recent first, and then the rest in the [shelf's order](book-shelf.md#responsibilities) of names.
Without an open book, the list has the same order but no headings.

Each row shows these:

- **The cover**, or an empty frame until the library has made the cover ([Covers in the library](library-cover.md)).
- **The title**, or the name of the file without `.epub` if the title is not known.
- **The author**, in italics.
- **The progress**: "New" for a book that has never been opened, a percentage, or "Finished".
  A `~` marks an estimate, which the library shows if some chapters have not been imported yet ([Book progress](book-progress.md)).
  If the percentage is not known, this place is empty.

The open book's row is higher than the others.
It also shows the title of the part that the reader is in, such as a chapter, and a bar for the percentage.
The switcher gets the title of the part from the viewer as the reader leaves the book (`BookViewer::ShownPart()`).
The row keeps its height if there is no such title, for example on a page before the first entry of the table of contents.

On a list with several pages, a swipe up shows the next page, and a swipe down the previous page.
The library ignores a tap that lands before the panel shows the page ([Early presses](screen-input.md#early-presses)).
To return to the open book, the reader taps its row, presses Back, or swipes right from the left edge.
Without an open book, Back and that swipe do nothing.

When the reader chooses a book or Back, the library releases the desk and frees its memory before it reports the choice (`Done()`, `Chosen()`).
If the device has to sleep, the library ignores a choice that it has not handled yet.

### Filling a page

The library works in this order, and never holds more than the names of one listing:

1. When the library opens, it reads from [its index](library-index.md#the-order-of-the-books) when each book was read.
   It keeps the resulting order until the reader leaves, so that no book moves in the list.
2. It lists the folder (`BookShelf::BeginList()`), and keeps the names of at most `LibraryScreen::kMostListed` books.
   That is the most rows that a page can have, so one listing often covers several pages.
3. It reads the rows of the page from the index, and draws the page.
4. While the panel refreshes, it records in the index how much of the open book has been read.
   A press or a request to sleep does not cancel this step.
5. It reads the titles of new books, and makes covers.

If the library does not have the names for a page, it lists the folder again.
For the first and the last page, it keeps the names at that end of the list.
For any other page, it keeps the names next to the nearest book whose name it still has.
One listing is enough for the next or the previous page, because that book is just before or just after the page.
If the reader [skips pages](menus.md#skipping-pages), the library can need several listings, each of which starts from the nearest name that the last one kept.
It draws nothing until it has the names for the page, and a press waits until then.
Each listing reads the whole folder, so such a page takes longer to appear if the card has many books.
A page with headings has room for fewer rows, so the menu has to visit each book to divide the list into pages.

The library recognizes the open book even if the case of ASCII letters in its file name has changed, because a card treats such names as the same.
On a computer, a folder can hold both names, and the library then puts the exact name first.

### No books

If the library finds no books, a note explains whether the folder is empty or missing, the card is absent, or a read failed.
The note is under the tabs, so the reader can still open Settings and Stats.

If the reader presses Confirm, or taps anywhere except on the tabs, the firmware looks for books again.
The book viewer closes its book, starts the card again, and reads the settings again, because the reader may have inserted another card.
After that, the switcher decides what to show as it does at startup.
Back does nothing on this note, because the open book is not on the card either.

### Waking in the library

The device restarts when it wakes from [sleep](power.md#sleep-when-nobody-uses-the-device), so only the card can tell the switcher which screen to show.
If the device goes to sleep in the library, Settings, or Stats, the switcher [saves that fact](settings.md#the-contents-of-the-settings), and the next start shows the library.

To show the list sooner, the switcher does not open the last book.
It passes the book's name to the library (`LibraryScreen::Enter()`), which shows the book like an open one.
The reader opens the book with its row or with Back.
After a visit to Settings or Stats, the library still shows that book first.

The row looks the same as before the sleep:

- its title, author, and percentage come from the index;
- its cover comes from the book's bundle;
- the title of the part comes from the settings, where the switcher saved it.

The list returns to [the page that it showed before the sleep](#returning-to-a-page).

### Returning to a page

After Settings, Stats, or a sleep, the library returns to the page that it showed before, with the mark on the same row.
After a book, it starts at its first page, which has the open book in its first row.
Before a sleep in Settings or Stats, the switcher saves the library's last page, so the device wakes on that page of the library.

The reader can add and remove books while the library is not open, so a page's number does not identify the page.
The library instead stores the first book of the page, and the row of the mark (`LibraryPlace`, `books/library_place.h`).
To return to the page, it lists the books from that book on, which reads the folder only once.
If the card no longer holds the book, the library shows the page with the next book in the list, or its last page if no book follows.

The [settings](settings.md#the-file) have room for only the first bytes of the book's name, and the volumes of a series can share those bytes.
The place therefore also has a checksum of the whole name, which the library compares with the names that it listed.

### Titles of new books

A new book has no record in the index until the library has read its title and author from the EPUB, and looked for its cover there ([The title of a book that has not been opened](title-reader.md)).
The library reads each book once, and the index keeps the result, even for a book that the library could not read.
If the card fails, the index keeps nothing, and the library tries again at the next visit to the page.

The library also reads a book again if [another EPUB has replaced it](library-index.md#an-epub-replaced-by-another), or if the firmware has [new rules for finding covers](library-index.md#a-cover-that-other-rules-looked-for).

The titles come in this order:

1. **The page that the library is about to draw.**
   The library delays the drawing for at most `LibraryScreen::kTitleWaitUs`, which is enough for about three books on an X4 (calculated).
   A page with a few new books therefore appears once, and complete.
2. **The titles that take longer.**
   The library draws the page with the names of the files, reads the titles while the panel refreshes, and draws the page a second time when it has them all.
3. **The other books of the listing**, so that the next page usually appears with its titles.

While the page waits, a turn can spend as long on titles as on other urgent work (`WorkPolicy::kForegroundUs`).
Afterward a turn gets only `LibraryScreen::kBackgroundTurnUs`, so that the library follows the panel and checks for presses more often.
A single operation of the card can take longer than that.

A press comes before all of this work.
It ends the delay and the current turn, and the library acts on it before it reads another title.
Saving a title can take long, because the card has to sync the index, so the library saves each title in a separate turn.
If a press arrives between the two turns and leads to another page or screen, the library discards the title, and later reads it again.

[Trace level 3](turn-timing.md#slices-and-jobs) shows the time for each kind of this work.

## The tabs

The library, **Settings**, and **Stats** have the same three tabs at the top (`kLibraryTabs` in `library/library_tabs.h`).
The open tab is white on black.

The reader taps a tab to open it, or uses the buttons:

- Left and Right open the previous and the next tab, and wrap around.
- On a list with several pages, Left and Right instead turn the pages while the mark is on a row.
  Up from the first row, or Down from the last, moves the mark to the tabs.
- On a device without a row of buttons below the page, Up acts as Left, Down acts as Right, and the mark is never on the tabs.

The hints above the buttons show which of the two applies ([Tabs over a list](menus.md#tabs-over-a-list)).

`reader::SettingsScreen` (`library/settings_screen.h`) shows both Settings and Stats.
If the switcher cannot allocate it, the switcher logs that, and shows the library again.

## Library statistics

**Stats** shows the [reading statistics](reading-stats.md) of all books, even if no book is open.
`reader::LibraryStats` (`library/library_stats.h`) arranges its rows:

| Group | Rows |
|---|---|
| Lifetime | reading time, pages, and books finished |
| This session | time and pages since the last start, the last retry of the card, or the last reset |
| Daily reading | the goal, the last days of reading, and **Last 30 days** with a longer history |
| Last 7 days, Reading streaks | totals of the week, and the current and the longest streak |
| Manage statistics | **All history**, which clears the statistics |

The tab shows the daily groups only if the device has a clock with a valid date.
It reads the date when it opens, so that all rows use the same day even after midnight.

- **Before the first reading**, the tab shows "No reading history", and the daily goal if the date is valid.
- **If the card fails**, the tab tells the reader to check the card, and the switcher reads the statistics again when the tab next opens.
- **Daily goal** saves a choice immediately.
  If the save fails, the previous goal stays.
- **All history** clears the statistics of every book, the session, the daily history, and the streaks, but not the reading positions and the goal.
  Its confirmation starts on Cancel.
  The [book menu](book-menu.md#reading-statistics) can clear the statistics of one book.

In the tab's main list, choosing a figure, or Back, returns to the library.
In **Last 30 days**, either returns to the main list.

## The settings beside the library

**Settings** shows the [settings of the device](settings.md#the-devices-settings-in-a-menu), which are the same for every book.
It also has a row for [About](about.md).
On the T5 and the PaperS3, [**Sleep**](settings.md#the-devices-settings-in-a-menu) follows About.
On a device with a clock, [**Date and time**](wall-clock.md#setting-the-clock) is the last row, because the reader rarely needs it.
The book viewer's menu also has the device's settings, except Date and time, so that the reader can change them without leaving the page.
`reader::SettingsMenu` (`library/settings_menu.h`) holds the menu, which the desktop tool draws too ([Drawing a screen](pages.md#drawing-a-screen)).

A setting applies immediately, and the screen stays open.
After a choice of Sleep, the screen draws nothing before the line that says how to wake the device.
If the application refuses to sleep because of USB power, the screen stays open.

The screen writes a choice to the card while the panel refreshes, so that the reader does not wait for the write.
On the light's page, where a slider passes through many values, it waits until the reader leaves the page.
Before the device sleeps, the switcher saves anything that is still unsaved, such as a change that the light's key made ([When the viewer reads and saves them](settings.md#when-the-viewer-reads-and-saves-them)).

Back, the Library tab, or a swipe right from the left edge returns to the library.
The library then lists the books again, and returns to [the page that it showed before](#returning-to-a-page).

## Following the panel

`ui::PanelCycle` (`ui/panel_cycle.h`) runs the panel for the library and the tabs:

- **Showing a page.**
  `Show()` passes the page to the glyph panel, and `Follow()` advances it in each turn.
  `Follow()` also tells the screen's `ScreenInput` when the panel has shown the page, because taps count from then on.
  If a press or a request to sleep is waiting, the panel skips the page's grays ([Showing a page](glyph-panel.md#showing-a-page)).
- **A panel that fails.**
  The cycle logs the failure and discards the waiting presses.
  The next press only starts the panel again, and the screen then draws its page again.
  Until the panel shows that page, taps have no effect.
- **Sleep.**
  The cycle discards the waiting presses, and draws a band at the foot of the page.
  The band has the screen's message: how to wake the device, or that the battery is empty.
  When the panel has shown the band, the cycle puts the panel to sleep.

The screen decides what to draw and when, and what else to do during a refresh.

The book viewer does not use this class.
It has its own [sleep screens](sleep-drawer.md), and must recover from a panel failure during an import or while it prepares a page ahead ([Panel recovery](panel-recovery.md)).

## Passing the desk to another screen

The desk starts once, and the panel stays awake from one screen to the next.
Before another screen draws, the outgoing screen must do these steps in order:

1. **Finish or abandon the page** that it is writing, including a page prepared ahead.
   If a refresh has started, wait for it over as many turns as it needs.
2. **Return the panel's memory** if an import borrowed it, and check that the panel has its buffers again.
   If that fails, log it, and do not let the next screen draw.
3. **Discard the layouts** that it measured in its faces.
4. **Call `Desk::Release()`** before it frees the memory of its pictures.
   `Release()` clears the panel's list, detaches the pictures (`UsePictureRows(nullptr)` and `UseBitmaps({})`), releases every face, and clears the face setting.
   Clearing the list alone would leave the panel with pointers to the pictures.

The incoming screen chooses its faces and attaches its own pictures.

The reader leaves a book with Back on a page, or with **Library** in the [book's menu](book-menu.md#its-lists).
The viewer first waits for the panel's refresh, and finds the title of the part that the page is in, if the menu has not found it already.
It then ends an import ahead, saves the place of the page shown, and then releases the desk (`BookViewer::LeaveForLibrary()`).
If the reader comes back, the viewer draws the page from that place again, even if it had prepared another page ahead.

## Tests

The tests run the screens over a simulated panel and card:

- `tests/unit/ui/desk_test.cpp` and `tests/unit/ui/panel_cycle_test.cpp` test the two shared parts.
- `tests/unit/reader/library_screen_test.cpp` tests the library, including long lists, titles of new books, covers, and failures of the card and the panel.
- `tests/unit/reader/settings_screen_test.cpp` and `tests/unit/reader/reading_stats_test.cpp` test the tabs.
- `tests/unit/reader/screen_switcher_test.cpp` tests each change of screen, and each start after a sleep.
- `tests/unit/reader/early_presses_test.cpp` tests [early presses](screen-input.md#early-presses) on every screen.
- `tests/unit/reader/book_viewer_contents_test.cpp` tests which part of the book the open book's row names.

In tests of pages, the viewer's fixture (`tests/support/viewer_fixture.h`) makes the switcher open the first book without a choice.
Destroy the switcher before a test replaces a book on the simulated card, because the shelf keeps its files open.
