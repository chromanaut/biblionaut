# Screens

A screen has the panel and the buttons: it draws what the device shows, and handles each press.
`ui::Screen` (`ui/screen.h`) is the interface through which the application (`reader::App`) runs one.
The test pattern is what the application shows when an entry point gives it no screen.

This document describes the two pieces that let several screens share one panel: the screen switcher, which is the screen that the application runs for reading books, and the desk, which holds what a screen draws with.
It also describes the library and its Settings and Stats tabs.

## The desk

`ui::Desk` (`ui/desk.h`) holds the parts that a screen needs to draw:

- the faces of the fonts image (`draw::FontImage`, [Fonts](fonts.md));
- the setting that chooses faces for a text, and the measure that measures the text in them ([The face setting](face-setting.md));
- the glyph panel, which holds the list of a page's glyphs and sends the page to the panel ([The glyph panel](glyph-panel.md));
- the drawer of the reader's own pages, such as a menu or a note ([Actions and menus](menus.md)).

`Desk::Start()` opens the fonts image and then starts the panel, which allocates the panel's memory.
If either fails, it logs why, in a line that begins with the name of the screen that called it, and returns false.
`Desk::ChooseFaces()` chooses the faces for a screen's own pages: the serif's, or the sans's where the image has no serif.

Screens can share a desk, and only one of them draws at a time, for two reasons.

- **Memory**: the glyph panel allocates about 40 KB for the X4's panel, and an X4 has none to spare for a second one: it already frees the book viewer's memory to import a chapter ([The book viewer](book-viewer.md)).
- **Faces**: the fonts image holds at most sixteen faces at once, for everything that draws from it.

The book viewer keeps the desk while it shows its menu.
Before drawing the menu, it calls `PageFinder::MakeRoomForScreen()` ([The page finder](page-finder.md)).
If the fonts image holds more than eight faces (`PageFinder::kKeptFaces`), the finder abandons work measured in those faces, releases them all, and tells the setting to forget them.
With eight or fewer, this call leaves them in place.

The controls viewer ([Controls](controls.md)) is a screen by itself, so it has a desk of its own.
The drawing viewer has no desk, since it does not use the fonts image.

## The screen switcher

`reader::ScreenSwitcher` (`app/screen_switcher.h`) is the screen that a firmware with the book viewer gives the application (`ViewBook()`, `app/viewers.h`).
The switcher owns the desk, the [book shelf](book-shelf.md), the [settings session](settings.md#responsibilities), and the screens that use them.
The shelf lists the books and holds the open bundle, and the session holds the saved choices, including the path of the last book.
Both outlive the screens that use them.
The switcher routes input to the screen that has the panel.
At startup the switcher opens the saved book at its saved place where the card holds its EPUB at the saved path (`BookShelf::FindBook()`), without listing the folder.
If the device went to sleep in the library, the switcher shows the library instead, with that book first ([Waking in the library](#waking-in-the-library)).
Without a saved book it starts in the library too, and waits for a choice.
A tour, and a test that asks for it, starts at the first book instead, and a tour ignores the saved settings.
On a tour, once the viewer has shown its pages of a book, the switcher opens the book after it, and the tour is done where there is none.
If a listing fails, the tour stops and logs the storage error.
To find the first book, or the book after the open one, the switcher lists the folder in turns of at most 16 entries, including skipped files, and checks the 20 ms deadline between reads.
A sleep request cancels the listing and closes the directory.

The [book viewer](book-viewer.md) keeps the panel until the reader chooses Books in its menu.
While the book has the panel, the switcher passes each Sleep menu request to the application once (`Screen::TakeSleepRequest()`).
It is ready for a touch once the panel has shown the first page, a note, or the library, or has failed (`Screen::ReadyForTouch()`, [Touches as the device starts](panel-and-buttons.md#touches-as-the-device-starts)).
When the reader chooses Books, the switcher routes input, work, and sleep to the library, and from there to [Settings](#the-settings-beside-the-library) or [Stats](#library-statistics).
It passes any presses queued after a screen change to the incoming screen.
While any of the three tabs waits for input, the switcher gives any pending [page count save](page-preparation.md#saved-counts) one step per turn.
The save uses the book viewer’s memory and needs no access to the panel.
The switcher finishes the save before putting the panel to sleep.

The switcher and all that it owns, except the screen shared by Settings and Stats, are one block of the heap, which `app/firmware/main/app_main.cpp` limits to 128 KiB ([The largest block the heap can allocate](checks.md#the-largest-block-the-heap-can-allocate)).
Its screens allocate the rest of their memory when they start.
On a device without PSRAM the viewer allocates its hyphenators first, starts the desk, allocates the letters, and then tries to reserve the three blocks of the [reader workspace](import-memory.md).
The switcher keeps those blocks while either screen is active.
If the viewer cannot start with the reservation, it releases the letters and the reservation and tries individual allocations.

### An empty battery

Before the application switches the device off because its battery is empty, it calls the screen's `SleepOnEmptyBattery()` in place of `Sleep()` ([Switching off when the battery is low](power.md#switching-off-when-the-battery-is-low)).
The switcher notes that on the desk (`Desk::batteryEmpty`) and then sleeps as usual, so whichever of its screens draws last says that the battery is empty ([The sleep drawer](sleep-drawer.md#the-screens)).
That includes the library's warning about a card that the reader cannot use ([Storage](storage.md)): an ordinary sleep leaves the warning as it is, and an empty battery puts its band over the warning.
For the drawing and controls viewers, which show no words while the device sleeps, the call is the same as `Sleep()`.

`tests/unit/reader/empty_battery_test.cpp` checks this:

- the application, with a battery under the limit, has the library say it before it switches the device off, for a device that starts at a press of Power and for one that starts when Power is held;
- the words fit on the panel of every device;
- when Power puts the device to sleep, the screen says that it is asleep;
- the band goes over a page of a book, the library, its Stats and Settings tabs, and the warning about the card, also when the card fails after the application asked for sleep;
- the plain page has the message as its title, and stands in for the cover and for a note, and the viewer reads nothing of the EPUB for it;
- the viewer writes no more to the card than for an ordinary sleep.

## The library

`reader::LibraryScreen` (`library/library_screen.h`) shows the books on the card a page at a time, however many there are.
It uses the same [menu](menus.md) and drawer as the book viewer, the same step from a press or a touch to the menu ([A menu on a screen](menus.md#a-menu-on-a-screen)), and the same queue for what waits for the panel ([Screen input](screen-input.md)).
The library uses the menu margin even when a book has wider reading margins.
[Tabs](#the-tabs) across its top lead to Settings and Stats.

The open book is the first row, under the heading "Continue", and has the mark as the library enters, so one press opens it again where it was left.
The other books are under the heading "All books": first those that have been read, the one read last first, and then those that have not, in the [shelf's order](book-shelf.md#what-it-does) of names, which ignores the case of ASCII letters only.
With no book open, or where the card no longer holds its EPUB, the list has the same order and no headings, and the mark starts on the first row.

The open book's row is higher than the others.
Under the title and the author it has the title of the part of the book that the page shown is in, such as a chapter, as the book's contents name it, and then a bar that shows how much of the book has been read.
The viewer reads the title of the part from the open book as it leaves for the library (`BookViewer::ShownPart()`), so the row does not wait for the index.
A page before the first entry of the contents is in no such part, and neither is any page where the viewer draws no lines above and below the text: the row then has the same height without that line.
It has no bar where the viewer has never known the percentage.

Each row shows a book: its title, its author under it in italics, and at the right how much has been read, as a percentage or, at the end, as "Finished".
A `~` marks a percentage that is an estimate, because some chapters are not yet imported ([Progress through a book](book-progress.md)).
A book that has never been opened has "New" at the right.
A book that has been opened has no percentage where the viewer has never known one.
A book that names no title, or whose EPUB cannot be read, shows the name of its file without the `.epub`.
Each row begins with the book's cover, or with an empty frame until the cover is made ([Covers in the library](library-cover.md)).
Where the card fails to read the index, a row without a record shows only the file name.

As it enters, the library reads from [its index](library-index.md#the-order-of-the-books) when each book was read, and then lists the books.
It keeps that order until it ends, so a book has the same place each time the library lists the folder again.
It reads the rows of a page from the index before it draws the page.
While the panel refreshes, it records there how far the open book has been read.
A press and a sleep request wait for that record.

### Waking in the library

A device that wakes from [sleep](power.md#sleep-when-nobody-uses-the-device) starts again, so what the reader sees then depends on what the card holds.
As the library, Settings, or Stats goes to sleep, the switcher [saves](settings.md#when-the-viewer-reads-and-saves-them) that the next start is to show the library.
A sleep in a book saves no such thing, and the next start opens the book.

The switcher starts in the library without opening the last book, so the list appears without waiting for the book.
It passes the book's name to the library (`LibraryScreen::Enter()`), which shows the book as it shows an open one: first, under "Continue", with the mark on it.
Choosing the row, pressing Back, or swiping right from the left edge opens the book at its saved place.
Settings and Stats can be opened in between, and the library then shows the book first again.

The row is the same as before the sleep.
It has the title, the author, and the percentage from the library's index, [the cover](library-cover.md) from the book's bundle, and the title of the part that the reader is in from the settings, where the switcher saves it with the sleep.
The list begins at its first page, whichever page it showed before the sleep.

### Titles of new books

A new book has no record in the index until the library has read its title and its author from the EPUB, and found its cover there ([The title of a book that has not been opened](title-reader.md)).
The library reads each book once, and the index keeps the result, also for a book that it could not read.
If the card fails, the index keeps nothing, and the library tries again when it next reads the page.
Where another EPUB has taken the place of a book on the page, the library reads the title again, in the same way ([An EPUB replaced by another](library-index.md#an-epub-replaced-by-another)).
It does so once more for a book without a cover after an update that can [find more covers](library-index.md#a-cover-that-other-rules-looked-for).

- **The page about to be drawn comes first.**
  The library waits up to 150 ms for its titles (`LibraryScreen::kTitleWaitUs`), about as long as three books take on an X4 (calculated from what reading a whole package and saving the settings take there).
  So a page with a few new books appears once, complete.
- **What takes longer comes with a second drawing.**
  The library draws the page with the file names of the books that it has not read yet, reads them while the panel refreshes, and draws the page once more as soon as it has them all.
- **Then come the other books whose names it holds**, from the page on, if they have no record yet.
  As it enters with the first page, those are the first 24 books, so the next page usually appears with its titles.

While the page waits, each turn can spend up to 20 ms on titles or the open book's cover search, or what remains of the 150 ms wait if that is shorter.
Afterward each turn has 5 ms (`LibraryScreen::kBackgroundTurnUs`) so the library checks for presses and follows the panel more often.
Titles and covers yield to input arriving during their steps.
Finishing a title returns control to the application before the optional index update, even on a fast card.
The next available turn can write and sync one title, then returns before reading another book.
This gives a press or sleep a chance to abandon that update and keeps the required save of the open book ahead of optional work.
A card operation already under way can run past the deadline.
While the panel refreshes, its poll counts toward the 5 ms, and a poll that uses the whole budget leaves the background work for another turn.
[Trace level 3](turn-timing.md#slices-and-jobs) distinguishes the listing, index reads, progress save, titles, and covers.
A press ends the wait, and the library acts on it before it reads another title.
A new listing, sleep, and a choice end the reading.
Covers use the same memory, so the two take turns ([When the library makes them](library-cover.md#when-the-library-makes-them)).
The library logs how many titles it read and how long that took.

It keeps the names of only the books on the page it shows, and a few more: for a page whose names it has not kept, it has the [shelf](book-shelf.md) list the folder again, and draws the page once the listing ends.
Before it lists, it measures the room for rows (`MenuDrawer::ListRoom()`) and finds which page holds the mark (`Menu::PageIn()`).
A listing keeps as many books as a page can have rows, 24 (`PartSpots::kMostRows`), so where a page has fewer rows, the library lists the folder only every few pages.
The page after the one shown begins after a book whose name the library holds, and the page before it ends before one, so the library lists the books after or before that name; the first and the last page need no name.
As it enters, the library lists the first 24 books, the first of which is the open one.
A book whose name differs from the open book's only in ASCII case is the open book too, because a card takes the two for one name.
On a computer, a folder can hold both, and the exact name then comes first.
A page with headings has room for fewer rows, so the menu looks at each book to divide the list into pages.
Only an open book, or the last book after [a start in the library](#waking-in-the-library), gives the library somewhere to go back to.
The library lists the folder while the panel refreshes, in turns of at most 16 entries and 20 ms, as the switcher does.
It logs how long the order took to read, and each listing: which books it kept, of how many, and how long the listing took.
Each listing reads the whole folder, so a page whose names the library has not kept takes longer to appear on a card of more books.
When a listing finds no books, the library explains whether the folder is empty or missing, the card is absent, or a read failed.
This note is under the tabs, so the reader can still open Settings and Stats.
It has "Look again" over Confirm, and in a row to tap on a touch screen.
Confirm, or a tap anywhere but on the tabs, closes the previous book and starts storage again.
Back does nothing there, because the card does not have the open book either.
The viewer reads the inserted card's settings, and the switcher resumes its saved book or opens the library as at startup.

In a library with multiple pages, swipe up for the next page or down for the previous page.
To return to the open book, tap its row, press Back, or swipe right from the left edge.
The tabs take the place of a title bar, so the library shows no Back to tap.
With no book open, Back and that swipe do nothing.
The library queues up to sixteen presses, taps, or swipes while the panel refreshes.
Each vertical swipe turns one page without opening a book or wrapping around the list.
Once the panel stops, choosing a row returns its book's name and Back returns no name.
The library frees the names it listed, returns the memory of the index and the title reader, and releases the desk before it reports either result.
A sleep request takes precedence over a waiting choice.
The library waits for any refresh in progress, draws the book viewer's sleep message at the foot of the list, and waits for that refresh to finish before putting the panel to sleep.

## The tabs

The three tabs across the top are **Library**, **Settings**, and **Stats** in that order (`kLibraryTabs` in `library/library_tabs.h`).
The active tab appears in white on black.
Tap a tab to open it.
With buttons, Left and Right move between tabs and wrap around, so Left from Library opens Stats and Right opens Settings.
On a list with several pages, Left and Right turn pages while the mark is on a row.
Up from the first row or Down from the last moves the mark to the tabs.
The hints over the buttons show which action is available ([Tabs over a list](menus.md#tabs-over-a-list)).

## Library statistics

**Stats** shows [reading statistics](reading-stats.md) across books, even before opening a book or when the library is empty.
Before the first recorded reading or after clearing history, opening Stats shows **No reading history**.
You can still set a daily goal if the clock has a valid date.
If the tab cannot read the statistics, check the memory card and reopen Stats.

Once you start reading, the Lifetime group shows reading time, pages, and books finished across all sessions.
This session shows time and pages since the last start, card retry, or history reset.
With a valid local date the list continues with the daily goal, up to seven days of reading, the weekly total, days read, and current and longest streaks.
Select **Last 30 days** under **Daily reading** for the total time, number of days read, and daily progress across all books.
Back or selecting a row in that list returns to Stats.
The tab takes the date at entry so that paging through it across midnight keeps each row on the same day.
Reopen it to refresh the date.

Selecting a figure on the main Stats tab or pressing Back returns to the library.

Choose **Daily goal** to set a target in minutes or turn it off.
The tab saves the choice immediately and updates the daily bars.
If the save fails, the previous goal stays selected.

With or without a clock, choose **All history** under **Manage statistics** to clear statistics for every book, including session totals, daily history, and streaks.
The confirmation starts on **Cancel**.
Choose **Clear all history** to confirm.
Reading positions and the daily goal are kept.
To reset a single book, use its [book menu](book-menu.md#reading-statistics).

## The settings beside the library

`reader::SettingsScreen` (`library/settings_screen.h`) shows the settings that are the same for every book: those of the [device](settings.md#the-devices-settings-in-a-menu).
After them, a row opens [About](book-menu.md#about), so the reader can find the version, the serial number, and the [license texts](book-menu.md#license-texts) without opening a book.
Date and time, on a device with a clock, comes last, after About, because it is rarely used.
The book viewer's menu has the same settings and About among its own rows, in the same order, so the reader can also reach them without leaving the page.
`reader::SettingsMenu` (`library/settings_menu.h`) holds the menu, which the desktop tool draws too ([Drawing a screen](pages.md#drawing-a-screen)).

A setting applies at once, and the screen stays open: switching the light, which closes the book's menu, here changes the row to say what the light does next.
Back, the Library tab, or a swipe right from the left edge returns to the library.
The library then lists the books again and puts the mark on its first row.

The screen writes a choice to the card while the panel refreshes to show it, so the reader does not wait for the write.
On the light's page, where a slider can take many values, it waits until the reader has left the page.
The switcher saves anything left over before the device sleeps, such as a switch of the light by its key ([When the viewer reads and saves them](settings.md#when-the-viewer-reads-and-saves-them)).

The switcher allocates a `SettingsScreen` when opening Settings or Stats and frees it when leaving that tab.
If the allocation fails, the switcher logs that and shows the library again.

## Following the panel

All three tabs show one page at a time and use the panel in the same way, whatever the page holds.
`ui::PanelCycle` (`ui/panel_cycle.h`) is that common part:

- **Showing a page.**
  `Show()` passes the page to the panel and `Follow()` advances it a turn at a time.
  A press that waits, or a request to sleep, cuts the refresh short where the panel allows that.
- **A panel that fails.**
  The cycle logs the failure and drops the presses that wait.
  The next press starts the panel again and does nothing else, and the screen then draws its page once more.
- **Sleep.**
  The cycle drops the presses, draws the line that says how to wake the device, or that its battery is empty, in a band across the foot of the page, and puts the panel to sleep once that shows.

The screen decides what to draw and when, and what to do while the panel refreshes.
The book viewer does not use it: it draws a [sleep screen](sleep-drawer.md) of its own, and a failure can interrupt an import or a page prepared ahead ([Panel recovery](panel-recovery.md)).

## Passing the desk to another screen

The book viewer handles the Books choice only after the menu refresh finishes.
It ends any paused import, saves the place of the page shown, and releases the desk.
On Back it chooses its faces again and draws from that place, even when it had prepared a different page ahead.
Selecting a book opens it at its saved place.

The outgoing screen must finish these steps before the other starts drawing.

1. Finish or abandon any page still being written, including a page prepared ahead.
   If a refresh has started, let it finish over successive turns of the loop.
   Clear the panel's list of glyphs and pictures with `GlyphPanel::Clear()`.
2. If an import borrowed the panel's memory, return it and check that the panel has its buffers again.
   If restoring them fails, report the failure and keep the next screen from drawing.
3. Detach the outgoing screen's picture data with `UsePictureRows(nullptr)` and `UseOwnPictures({})` before its storage goes away.
   Clearing the list alone leaves both references in the panel.
4. Discard layouts that depend on the outgoing screen's faces, release all held faces with `FontImage::ReleaseFaces()`, and clear the setting's face numbers with `FaceSetting::Forget()`.
   The menu's eight-face threshold applies only within the book viewer.

`Desk::Release()` clears the list, detaches both picture sources, releases the faces, and resets the face setting.
The incoming screen chooses its own setting, holds the faces it needs, and attaches its own picture data.
A returning screen does the same and redraws from the place it kept.
The desk starts once, and the panel stays awake across the change.

## How it is tested

`tests/unit/reader/library_screen_test.cpp` checks selection by button and touch, Back, paging, sleep, and releasing the desk.
It pages through a thousand books in both directions, and checks that each page shows the books that a sorted list of them has there, that the library lists the folder at most once for each page, and that the window holds at most 24 names.
It does the same with a hundred books of which 40 have been read, and checks that those come first on every page, the one read last before the others.
It checks that a touch hides the mark and a press shows it even where neither does anything else, that a full queue keeps its oldest presses, and that the presses after a choice go to the next screen without the swipes among them.
It checks that the library enters with the mark on the open book in one listing, whatever the book's name is and also where the case of that name has changed, which rows have headings, that the books are in the order of their names where the card fails to read the index, that it shows a note where the card fails as a page turns, and that it closes the folder when it sleeps while it lists.
It checks that only the open book's row has room for a third line and a bar, whatever is known of the book.
It checks when the library makes the covers of a page and draws them, and that a press before that drawing does not wait for it ([Covers in the library](library-cover.md#tests)).
It checks what the rows show of a book, and that the library records the open book's progress even if it must sleep before it has listed the books.
`tests/unit/reader/book_viewer_contents_test.cpp` checks which part of the book the open book's row names, page by page.
It checks that the first drawing has the titles of new books, that a page whose titles take long is drawn once more, before the library has read those of the other books, and no oftener, that the next page needs no EPUB, that a press and sleep come before more titles, and that a book that the card failed to read is read at the next visit.
It checks that the library reads the titles of two replaced EPUBs once, before its first drawing.

It checks that the library leaves for the settings at their tab, from a long list and from its note that there are no books, and that only that note looks for books again.

`tests/unit/reader/reading_stats_test.cpp` checks the Stats tab before opening a book, while a page is paused, after card errors, and when the device sleeps.

`tests/unit/reader/settings_screen_test.cpp` checks what the settings list, that Date and time comes last and sets the clock, that About opens and writes nothing to the card, that a project's row there opens its license text and buttons and taps turn its pages, that a choice reaches the card during the refresh that shows it, and that a slider follows presses and a finger while the panel refreshes and is saved once its page closes.
It checks each way back to the library, sleep, and a panel that fails.
`tests/unit/ui/panel_cycle_test.cpp` checks the cycle by itself.

`tests/unit/ui/desk_test.cpp` starts a desk over a simulated panel, draws a note at it and shows the note, and checks what a desk logs when it has no valid fonts image or no panel, and which faces it chooses from images without a serif.
`tests/unit/reader/screen_switcher_test.cpp` runs a switcher over a book and compares each of its answers to the application with the book viewer's, from the first page to sleep.
It also checks that the switcher opens the saved book at startup when that book is the last of a hundred, and that the library then lists it first.
It puts the device to sleep in the library, Settings, and Stats, and checks that the next start shows the library with the last book first, its row and its cover as they were, that its row and Back open the book at its place, that another book can be opened instead, and that a start after a sleep in the book opens the book.
It checks that the library shows the percentage of the page on the panel when the viewer has already prepared the next page.
It goes from a book to the library, to the settings, and back to the same page, with presses that come early and with touches, and checks that a choice made before any book is open lasts through a restart.
It checks that About in the settings names the same device as the book's menu.
The viewer fixture (`tests/support/viewer_fixture.h`) asks the switcher to open the first book automatically for tests of page behavior.
They destroy the switcher to close the shelf's files before replacing a book on the simulated card.
