# Screens

A screen has the panel and the buttons: it draws what the device shows, and handles each press.
`reader::Screen` (`reader/screen.h`) is the interface through which the application (`reader::App`) runs one.
The test pattern is what the application shows when an entry point gives it no screen.

This document describes the two pieces that let several screens share one panel: the shell, which is the screen that the application runs for reading books, and the desk, which holds what a screen draws with.

## The desk

`reader::Desk` (`reader/desk.h`) holds the parts that a screen needs to draw:

- the faces of the fonts image (`draw::FontImage`, [Fonts](fonts.md));
- the setting that chooses faces for a text, and the measure that measures the text in them ([The face setting](face-setting.md));
- the glyph panel, which holds the list of a page's glyphs and sends the page to the panel ([The text viewer](text-viewer.md));
- the drawer of the reader's own pages, such as a menu or a note ([Actions and menus](menus.md)).

`Desk::Start()` opens the fonts image and then starts the panel, which allocates the panel's memory.
If either fails, it logs why, in a line that begins with the name of the screen that called it, and returns false.

Screens can share a desk, and only one of them draws at a time, for two reasons.

- **Memory**: the glyph panel allocates about 40 KB for the X4's panel, and an X4 has none to spare for a second one: it already frees the book viewer's memory to import a chapter ([The book viewer](book-viewer.md)).
- **Faces**: the fonts image holds at most sixteen faces at once, for everything that draws from it.

The book viewer keeps the desk while it shows its menu.
Before drawing the menu, it calls `PageFinder::MakeRoomForScreen()` ([The page finder](page-finder.md)).
If the fonts image holds more than eight faces (`PageFinder::kKeptFaces`), the finder abandons work measured in those faces, releases them all and tells the setting to forget them.
With eight or fewer, this call leaves them in place.

The controls viewer ([Controls](controls.md)) is a screen by itself, so it has a desk of its own.
The text viewer and the drawing viewer have no desk: the first chooses its faces without a setting, and the second does not use the fonts image.

## The shell

`reader::Shell` (`reader/shell.h`) is the screen that a firmware with the book viewer gives the application (`ViewBook()`, `reader/viewers.h`).
The shell owns the desk, the [book shelf](book-shelf.md), the [settings keeper](settings.md) and the screens that use them.
The shelf holds the list of books and the open bundle, and the keeper holds the saved choices, including the path of the last book.
Both outlive the screens that use them.
The shell passes each application call to the screen that has the panel.
The shell lists the card in turns of at most 16 entries, including skipped files, and checks the 20 ms deadline between reads.
A sleep request cancels the listing and closes the directory.
When the list is complete, the shell opens a saved book at its saved place, including the first book if its path matches.
With no matching path it starts in the library and waits for a choice.
A tour starts at the first book and ignores the saved settings.

The [book viewer](book-viewer.md) keeps the panel until the reader chooses Books in its menu.
While the book has the panel, the shell passes each Sleep menu request to the application once (`Screen::TakeSleepRequest()`).
When the reader chooses Books, the shell routes input, work and sleep to the library.
It passes any presses queued after a screen change to the incoming screen.

The shell and all that it owns are one block of the heap, which `app/firmware/main/app_main.cpp` limits to 128 KiB ([The largest block the heap can allocate](checks.md#the-largest-block-the-heap-can-allocate)).
Its screens allocate the rest of their memory when they start.
On a device without PSRAM the order of those allocations matters: a small block between two large ones splits the memory that an import needs in one piece.
So the book viewer allocates its hyphenators first, and then starts the desk and allocates the memory for its pages, with nothing between the two.

## The library

`reader::LibraryScreen` (`reader/library_screen.h`) displays a completed list of EPUB names from the shelf.
It uses the same [menu](menus.md) and drawer as the book viewer.
The mark starts on the open book or, when there is none, on the first row.
Only an open book gives the library somewhere to go back to.
When the shelf lists no books the library explains whether the folder is empty or missing, the card is absent or a read failed.
Confirm or a tap starts storage again and retries the listing.
The shell checks the saved path again after the retry.

The library queues up to sixteen presses or taps while the panel refreshes.
Once the panel stops, choosing a row returns its index and Back returns no index.
The library releases the desk before it reports either result.
A sleep request takes precedence over a waiting choice.
The library waits for any refresh in progress, draws the book viewer's sleep message at the foot of the list and waits for that refresh to finish before putting the panel to sleep.

## Passing the desk to another screen

The book viewer handles the Books choice only after the menu refresh finishes.
It ends any paused import, saves the place of the page shown and releases the desk.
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
4. Discard layouts that depend on the outgoing screen's faces, release all held faces with `FontImage::ReleaseFaces()` and clear the setting's face numbers with `FaceSetting::Forget()`.
   The menu's eight-face threshold applies only within the book viewer.

`Desk::Release()` clears the list, detaches both picture sources, releases the faces and resets the face setting.
The incoming screen chooses its own setting, holds the faces it needs and attaches its own picture data.
A returning screen does the same and redraws from the place it kept.
The desk starts once, and the panel stays awake across the change.

## How it is tested

`tests/unit/reader/library_screen_test.cpp` checks selection by button and touch, Back, paging, sleep and releasing the desk.

`tests/unit/reader/desk_test.cpp` starts a desk over a simulated panel, draws a note at it and shows the note, and checks what a desk logs when it has no valid fonts image or no panel.
`tests/unit/reader/shell_test.cpp` runs a shell over a book and compares each of its answers to the application with the book viewer's, from the first page to sleep.
The viewer fixture (`tests/support/viewer_fixture.h`) asks the shell to open the first book automatically for tests of page behavior.
They destroy the shell to close the shelf's files before replacing a book on the simulated card.
