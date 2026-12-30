# The book viewer

The book viewer (`reader::BookViewer`, `reader/book_viewer.h`) is the screen that shows a book, one page at a time.
It prepares the next page while the reader reads the page shown, so that a page turn takes little longer than the panel's own refresh.

This document has three parts:

- How to read a book on a device or a desktop: [opening a book](#open-a-book), the [controls](#controls), the [menu](#the-menu), [troubleshooting](#troubleshooting), and the [files on the card](#files-on-the-card).
- How the viewer works, from its [responsibilities](#responsibilities) to [clearing the cache](#clearing-the-cache-for-a-cold-tour).
- [Its limits](#its-limits) and its [tests](#tests).

## Open a book

First [build the desktop reader](../README.md#try-it-on-your-desktop), or [install the firmware and fonts](building.md#install-the-reader-on-an-x4-or-x3) on an X4 or X3.
For another device, see [Other boards](building.md#other-boards).

1. Copy each EPUB directly into `/books` on a [writable SD card](storage.md#prepare-an-sd-card).
   On the desktop, use the `books` folder inside the directory named by `BN_STORAGE`.
2. Start the device or the desktop application, and choose a book from the [library](screens.md#the-library).
   The first time you open a book, the viewer prepares it on the card.
3. Open the menu to choose a chapter (**Contents**), or to change the typeface, size, alignment, or margins (**Text**).
4. Press **Back** on a page to return to the library.
   On a touch screen, you can also open the menu and tap **Library** at the top right.

At the next start, the viewer reopens your last book if the EPUB is still there.
It saves [your place in each book](place-file.md) separately from [your reading preferences](settings.md).

On a device, the viewer draws the book's text from [font files in flash](fonts.md#built-in-font-partition).
The optional [interactive font trial](render-check.md#interactive-reader-on-x4) opens the same EPUBs, and keeps a separate library, settings, and reading positions.

## Controls

Use these buttons on an X4 or X3.
In the [desktop window](panel-and-buttons.md#a-window-on-the-desktop), use the arrow keys, **Return** for Confirm, and **Escape** or **Backspace** for Back.

| Button | On a page | In the menu |
|---|---|---|
| Down | Shows the next page, or [the end of the book](#the-end-of-the-book) | Moves the mark to the next item, and from the last item to the first |
| Up | Shows the previous page | Moves the mark to the previous item, and from the first item to the last |
| Right | Shows the start of the next chapter, or [the end of the book](#the-end-of-the-book) | Shows the next page of a long list. Hold it to [skip pages](menus.md#skipping-pages) |
| Left | Shows the start of the previous chapter | Shows the previous page of a long list. Hold it to skip pages |
| Confirm | Opens the menu | Selects the marked item |
| Back | Opens the [library](screens.md#the-library) | Returns to the previous list, or closes the menu from the first list |

The navigation buttons act when you press them, and do not repeat while you hold them.
The T5's two side buttons act as Right and Left.
The A4 models and the Metalio devices have Up and Down instead.
On all of these devices, no button selects an item of the menu, so each of these buttons turns the pages of a long list ([The mark](menus.md#the-mark)), and skips pages if you hold it.
If you press Back several times to close the menu, the extra presses do not open the library: the viewer ignores Back until the panel shows the page again.

### Touch controls

The T5, PaperS3, Metalio E-Ink 4 Plus, Metalio E-Ink 4, and both Eegoread A4 models support taps and swipes.
Tap the left third of a page for the previous page, and anywhere else for the next page.

Swipe down from the top edge to open the menu.
On the [A4 and A4 Lite](eegoreada4.md#touch), you can also tap the center of the bottom bezel.
You can also tap the [T5's face button](t5.md#the-buttons-and-touch) or the [Metalio devices' Menu button](metalio4plus.md#the-keys-and-the-touch-panel).
The menu then opens when you release the button.
Hold either button or the A4's Home mark for 0.6 s to [toggle the light](panel-and-buttons.md#front-light-shortcuts).

Tap a menu entry to select it.
To return, tap **Back** or swipe right from the left edge of the screen.
In a long list such as Contents or the library, swipe up for the next page or down for the previous one.

[Screen input](screen-input.md) explains how the viewer tells a tap from a swipe, and why it ignores a tap on a list that is not visible yet.

### The end of the book

On the last page of a book, **Down** or a tap for the next page opens a page with a title such as "End of Hamlet".
**Right** also opens it, from any page of the last chapter.
Choose **Library** to see your books, or the row below it to return to the page that you were reading.
**Up**, **Left**, **Back**, a tap on the left third of the screen outside the two rows, and a swipe right from the left edge also return to that page.
On the first page of a book, **Up** does nothing.

### Read a footnote

When you see a reference such as a raised number or an asterisk, open the menu.
The first item shows the marker, for example **Footnote 7**.
Select it to read the note.
If the page has several references, choose **Footnotes** and then the marker that you want.
The menu lists them in reading order.

Turn pages within a long note as you do in the book.
If the note's page contains references, press **Confirm** or swipe down from the top edge to see them, and choose one to open it.
For example, if you open note a from note 5, **Back** returns to the same page of note 5.
Press **Back** again to return to the book.

**Back** closes one list or note at a time.
Turning past either end of a note also closes it.
On a note page without references, **Confirm** or a swipe down from the top edge closes the note.
Reading notes leaves your saved position and page count unchanged.

A note can have [several paragraphs](footnotes.md#the-end-of-a-note) and can be in a separate chapter.
The first time you open such a note, preparing its chapter can take a moment.

## The menu

[The book viewer's menu](book-menu.md) describes each list and what its items do.
A choice takes effect at once in the menu, and the **Text** page shows it on a sample paragraph.
The viewer lays out the book again when you close the menu, and shows the page around your reading position.

**Text** offers three alignments:

- **Left**, the default, aligns to the left every paragraph that the book justifies.
- **As in the book** justifies the paragraphs that the book justifies.
- **Justified** also justifies the paragraphs that the book aligns left.

**Margins** sets the space between the text and all four edges of the panel, from zero to a quarter of the panel's narrower side (`TextChoices::MostMargin()`).
The book's title and the footer follow the margin.
Menus and the library do not.

On the desktop, two environment variables override the saved choices until you change them in the menu.
The variables do not change the saved values.

| Variable | Value |
|---|---|
| `BN_BOOK_JUSTIFY` | `ragged`, `book`, or `justified` |
| `BN_BOOK_MARGIN` | The margin in pixels |

## Troubleshooting

| Symptom | Solution |
|---|---|
| The desktop prints a version and quits | Launch the demo with `--window` from the repository root using the [Windows](building.md#open-the-reader) or [macOS and Linux](../README.md#try-it-on-your-desktop) commands. |
| The display shows a test pattern | On the desktop, set `BN_BOOK` to the fonts image file. On hardware, build with `-DBN_BOOK_VIEWER=ON` and [flash the fonts](fonts.md#fonts-on-a-device). |
| The display does not change, and the serial log says `Reader fonts unavailable` | [Flash the fonts](fonts.md#fonts-on-a-device) from `builtin/fonts.bin`. Flashing new firmware leaves the old fonts in place, and they may not match it. |
| A book is missing | Check that the filename ends in `.epub` and has no leading dot. The library skips subfolders. On the desktop, point `BN_STORAGE` at the folder **containing** `books`. |
| A book opens at the beginning | If you rename or move the file, the viewer may not find its saved position. Restore the original path to use that position. |
| A message says that the card could not be read | Put the card back, and then open and close the menu. |
| A chapter ends early or characters are missing | Check [messages and limits](limits.md#notes-and-diagnostics) and [font coverage](limits.md#text-and-fonts). |

## Files on the card

The firmware keeps its files in `/.biblionaut` (`books/card_paths.h`).
These are the main ones:

| Path | Contents |
|---|---|
| `bundles` | A [bundle](bundle.md) for each book, which holds its imported chapters |
| `places` | [The saved place in each book](place-file.md) |
| `stats` | The [reading statistics](reading-stats.md#files-on-the-card) of each book |
| `settings` | The [settings](settings.md), and which book is open |
| `pictures` | The [pictures](picture-cache.md) that the viewer has drawn or scaled for the panel |
| `page-counts` | The [page counts](page-index.md) of chapters |
| `library` | The [library's record](library-index.md) of each book |

Keep the EPUB on the card after the viewer has made its bundle.
The viewer reads [pictures](page-pictures.md) from the EPUB, and uses it to [rebuild a missing or unusable bundle](#books-without-a-usable-bundle).

The [book shelf](book-shelf.md) derives a bundle's name from the EPUB's path, so that books with the same filename in different folders have different bundles.
For example, `/books/Dune.epub` maps to `Dune~5dc9a6b3.bundle`.
If you rename or move an EPUB, its old bundle stays on the card until you delete it.

### Optional pre-import

To prepare all chapters on a computer, use [`bn-bundle`](bundle.md#the-tool) from the [host build](building.md#host-build).
This example assumes `book.epub` is in the repository root and `card` represents the SD card.

```sh
mkdir -p card/books
cp book.epub card/books/book.epub
tool=./build/host/tools/bundle/bn-bundle
bundle=card$("$tool" card-path /books/book.epub | head -1)
mkdir -p "$(dirname "$bundle")"
"$tool" make book.epub "$bundle"
"$tool" import book.epub "$bundle" all
```

For batch imports on the device, build the [import check](import-check.md) with `-DBN_IMPORT_CHECK_FOLDER=/.biblionaut/bundles`.

## Responsibilities

The [screen switcher](screens.md#the-screen-switcher) creates the viewer, starts it, and chooses the book that it opens.
The viewer and the library share three of the switcher's objects:

- the [desk](screens.md#the-desk), which holds the fonts and the panel;
- the [book shelf](book-shelf.md), which opens books and saves places;
- the [settings session](settings.md#responsibilities).

The viewer decides what to do next, and leaves most of the work to the pieces that it owns.
Each piece has a document:

| Piece | Work |
|---|---|
| [`PageFinder`](page-finder.md) | Finds a page in the book and lays it out |
| [`PageDrawer`](page-drawer.md) | Reads the page's text again and places its glyphs |
| [`PagePictures`](page-pictures.md) | Prepares the page's pictures |
| [`PageChrome`](page-chrome.md) | Draws the lines above and below the page |
| [`PagePreparation`](page-preparation.md) | Tracks the page drawn ahead and the chapter's page count |
| [`PageRoute`](page-route.md), [`PageHistory`](page-history.md) | Turn presses into pages to find |
| [`DisplayedPage`](displayed-page.md) | Records the page shown while the viewer works on another |
| [`PageMemory`](import-memory.md) | Holds the buffers for pages, and lends them to the importer |
| [`ForegroundImport`](foreground-import.md), [`ImportAhead`](import-ahead.md) | Import chapters with one [`ShelfImporter`](shelf-importer.md) |
| [`BookMenu`](book-menu.md), [`MenuContents`](menu-contents.md) | Hold the menu and the book's table of contents |
| [`FootnoteStack`](footnotes.md) | Holds the open footnotes |
| [`TextChoices`](text-choices.md) | Applies the typeface, size, alignment, and margin |
| [`ReadingProgress`](reading-progress.md), [`ReadingStats`](reading-stats.md) | Save the place, and measure reading time |
| [`PanelRecovery`](panel-recovery.md), [`ViewerSleep`](viewer-sleep.md) | Restart a failed panel, and show the screen for sleep |
| [`ScreenInput`](screen-input.md) | Keeps presses in order |
| [`ViewerDiagnostics`](viewer-diagnostics.md) | Logs what each page cost |

Put new logic in the piece that holds its data, not in the viewer.

### Chapters, pages, and notes

A *chapter* is one document of the book's spine, the EPUB's list of its documents in reading order.
Next and previous page cross from one chapter to another, and skip a document that has nothing to show.
The next page begins with the line that follows the last line of the page shown.
The previous page is, in this order of preference:

1. the page that the reader saw there before, with the same lines, from the [page history](page-history.md);
2. the [counted page](page-preparation.md#the-page-that-holds-a-line) that holds the previous line;
3. a page that the finder fills upward from the previous line.

A *note* is a page of the firmware's words in place of a page of the book ([The words of the notes](book-notes.md)).
The viewer shows one if it cannot open the book, if it cannot import a chapter now, or if the importer refused a chapter or cut it short.
From a chapter's note, the reader can turn to the previous page and the next page.
On a note about the whole book, the buttons that turn pages do nothing.

### The body class

Books often set their body text in a serif typeface and a few headings in a sans, or the reverse.
The [body class](face-setting.md) is the kind of typeface that most of the book's text has.
The viewer uses it to choose the face of each *run*, a piece of text in one style.
The class can change as the importer reads more chapters.
On a page turn, the viewer applies a new class only if the two pages still meet at the same line.
Otherwise, the reader could miss a line or see it twice ([The body class](text-choices.md#the-body-class)).

## How it works a turn at a time

The application's loop calls `BookViewer::Tick()` once per turn.
`Tick()` does one slice of work and returns, so that the viewer can answer a press soon.
It never waits for a refresh.
It waits for a second task in two cases: the [font worker](fonts.md#built-in-font-partition) has to draw glyphs, or the viewer cancels a [job](architecture.md#the-job-executor), whose current step has to end first.
Work that the reader is waiting for has a slice of `WorkPolicy::kForegroundUs`, about 20 ms.
Work ahead has a shorter slice, `WorkPolicy::kBackgroundUs`, about 5 ms.
[`core::RunSlice()`](architecture.md#time-budgets) ends both kinds of slice early when input arrives.
For example, a press in the opposite direction can cancel an import on the next turn.

The viewer is always in one `Phase`.
A page that the reader requests moves through these phases:

1. `kSeeking`: the finder opens the chapter that holds the page.
   If the chapter is not imported yet, the viewer imports it first (`kImporting`).
2. `kPaging`: the finder lays out the page.
3. `kDrawing`: the drawer places the glyphs in the [glyph panel](glyph-panel.md)'s list.
4. `kPicturing`: the viewer prepares the page's pictures, from the [picture cache](picture-cache.md) or the book's EPUB.
5. `kShowing`: the glyph panel makes bands of pixels from the list, writes them to the panel's controller, and starts the refresh.
6. `kIdle`: the panel shows the page.

The other phases open a book, show the menu, a footnote, or the screen for sleep, and find where a footnote ends.

### The order of work in `kIdle`

In each turn, `Tick()` does the first of these that applies:

1. It handles a panel failure.
2. It begins to put the panel to sleep, if the application has requested that.
3. It handles the reader's oldest press.
4. It saves the place and the settings, if [the save is due](#saving-the-place).
5. It does one slice of work ahead, which `NextRestWork()` chooses in this order:
   1. Lay out the next page.
      The finder can begin this during the refresh.
   2. Draw that page, make its pictures, and write it into the controller's spare image plane ([Writing a page ahead](glyph-panel.md#writing-a-page-ahead)).
   3. Save a [page count](#the-lines-above-and-below-a-page), or count more of the chapter's pages.
   4. On the chapter's last page, find the first page of the next chapter, and then draw and write it in the same way.
   5. Lay out the previous page.
   6. [Import a chapter ahead](#importing-ahead).
   7. Ask the [tour](book-tour.md) for its next page.

After Down, the viewer therefore usually has only to start the refresh.
After Up, the viewer still has to draw and write the page, because the glyph panel can hold only one page ahead.

If the reader requests a page that the viewer has not prepared, or if the layout changes, the viewer discards the work ahead.
`WorkWaiting()` and `Idle()` use the same order, so the loop pauses only when no work can run now.
The device can then [sleep lightly](power.md#light-sleep-while-reading), if no save is pending and the tour is not waiting to turn a page.

### Presses while a page is pending

The viewer handles presses in order, and keeps up to `kMostWaiting` of them while it cannot handle them.
A page is *pending* from the press until the panel begins its refresh.
A press during that time has one of these effects ([The page route](page-route.md)):

| Press | Effect |
|---|---|
| The same way (Down after Down) | Once the pending page is laid out, the viewer skips it and continues to the next page |
| The opposite way (Up after Down) | The viewer abandons the pending page, and returns to the last page that it skipped, or keeps the page shown |
| Another turn, such as a chapter button | The viewer continues from the pending page, once it is laid out |
| The menu | The menu opens when the panel shows the page |

So Down, Down, and Up show one new page, and Down and Up show none.

A page that the reader chose, such as an entry of the contents, a footnote, or the first page of a book, is an exception.
A page turn would leave it before the reader has seen it.
Until the panel shows the page, the viewer therefore ignores taps and the buttons that turn pages ([Early presses](screen-input.md#early-presses)).
It does the same when the device starts or wakes, so a book always opens where the reader left it.

A refresh that has begun always finishes.
On the X4, the X3, and the other panels whose controller keeps two image planes, a separate *gray pass* then adds the grays to the page.
The panel skips this pass if a press is waiting before the pass begins.
On an X4, the panel also keeps its drive voltages on while another page turn is waiting, for up to `hw::kTurnWaitUs`.
The next turn can then use a fast refresh ([Queued page turns](x4-responsiveness.md#queued-page-turns)).

### The choice of refresh

A fast refresh is about three times as quick as a half refresh on an X4, but it leaves faint traces of the previous image.
The glyph panel chooses the refresh from what the viewer tells it about the change:

- **A page turn within a chapter, the menu, and the return from the menu** use a fast refresh.
  One in every `GlyphPanel::kHalfEvery` of these uses a half refresh, to clear the traces.
- **The first page of another chapter or book** uses a half refresh.
  The traces would show most in the empty space above a chapter's heading.
  The X4, whose half refresh is slow, uses a fast refresh for a turn from one chapter into another, and for a book chosen in the library.
  It still uses a half refresh for another chapter if the reader chose it in the menu, or if either page is a note.
- **The first page after a start** uses a full refresh, or a half refresh on an X4 if its last sleep, power-off, or restart was orderly (`core::EndedInOrder()`).

`hw::RefreshPolicy` holds the X4's exceptions.
To compare policies, set `BN_REFRESH_TRIAL` to `baseline`, `turns`, `books`, or `both`, in the desktop's environment or in a [responsiveness test build](x4-responsiveness.md#comparing-devices).

### When the card or the panel fails

**If the card fails a read**, the viewer opens the bundle's file again and searches for the page once more.
If the card fails again, the viewer keeps the page shown, and the next press tries again.
It never shows part of a page.
If the panel shows no page of the book, the viewer shows a note.
When the reader closes the menu on that note, the viewer starts storage again, which finds a card that someone has put back.

**If the panel fails**, the viewer closes the menu and waits for a press.
It restarts the panel only after a press, because each attempt can leave the drive voltages on until the driver stops waiting.
The next press of any button shows the page again with a full refresh ([Panel recovery](panel-recovery.md)).

### The cost of a page

For each page, the viewer logs where the page begins, what it holds, and how long each step took.
These lines are from a [tour](book-tour.md) on an X4:

```
book: pg11-images-3.epub: 15 chapters, its body serif; laid out in the serif at 30 px
book: picture 1 of 1, 464x640: from the cache
book: 1 picture on the page, ready in 12 ms
book: chapter 1 at 0+0, 1 line, 0 glyphs: opened 19 ms, paged 2 ms, drawn 0 ms
book: the panel: planes 280 ms, half refresh 1565 ms, gray planes 296 ms, gray pass 202 ms, old plane 246 ms
book: from the tour's request, 331 ms to the refresh and 1896 ms to the page
...
book: chapter 2 at 1+256, 16 lines, 273 glyphs: opened 0 ms, paged 0 ms (laid out ahead in 22 ms), drawn 0 ms (drawn ahead in 13 ms)
book: the panel: planes 0 ms (written ahead in 38 ms), fast refresh 503 ms, gray planes 75 ms, gray pass 202 ms, old plane 51 ms
book: from the tour's request, 0 ms to the refresh and 503 ms to the page
...
```

- A place such as `1+256` is a block of the chapter and a number of characters into it, as in [`bn-pages`](pages.md).
- `planes` is the time to write the page into the controller.
  A picture across the page takes longer, because the glyph panel reads its rows from the card.
- `gray planes` and `gray pass` add the grays after the page is already readable.
- `old plane` writes the page once more as the image that the next fast refresh starts from.
- Times in parentheses are work that the viewer did before the request.

On an X4, a next page that the viewer has written ahead appears after about half a second.
The panel's refresh takes nearly all of that time.
A previous page takes about a tenth of a second longer, because the viewer draws and writes it after the press (measured on the device).

[Book viewer diagnostics](viewer-diagnostics.md) lists when the viewer logs, and [Timing work in the book viewer](viewer-work-timing.md) shows each slice on a timeline.

## The lines above and below a page

The line above a page shows the book's title in the center and the battery's charge at the right.
The line below shows, from left to right:

- the [page's number in its section](section-pages.md), such as "12/34";
- the section's title;
- the [percentage of the book](book-progress.md) that ends with the page.

The percentage is an estimate until the viewer has imported every chapter.
A tilde, as in "~37%", marks an estimate.
Notes and the menu have neither line.
[The lines above and below a page](page-chrome.md) describes how `PageChrome` finds and draws them.

A page's number needs a count of the chapter's pages in the current layout.
The viewer first looks for a [saved count](page-index.md) on the card, before it draws the first footer in a chapter.
If there is none, it shows the page without a number, and counts the pages while the reader reads.
To count them, the finder lays out the whole chapter from its first line ([Counting](page-preparation.md#counting)).
The viewer counts for at most `kCountPerPageUs` while the panel shows one page, to leave time for imports and sleep.
It continues when the panel shows the next page.

The viewer never refreshes the panel only to add a number.
If the count finishes after the viewer has drawn the next page ahead, the viewer draws that page again with its number.
A page reached by a jump or by several quick presses can have no number until the viewer draws it again.

Until a count is complete, it holds every face that the chapter uses, because releasing a face could change where lines break.
If the fonts image cannot hold them all, the viewer stops the count, and the chapter's pages have no numbers.

## Saving the place

The viewer saves the place where the page shown begins, and the settings if they changed:

- half a second after the panel shows the page (`ReadingProgress::kSaveAfterUs`), if the panel is at rest;
- before sleep, and when the reader leaves for the library.

The delay avoids a save for each of several pages turned quickly.
A power loss can therefore lose only the pages turned since the reader last paused.
The device does not sleep lightly until the save is done.
A note is not a place, so the saved place stays at the last page of text.
[Saving reading progress](reading-progress.md) explains what happens if the card rejects a save.

When the viewer opens a book, it shows the page that holds the saved place, if the place belongs to the [same EPUB](place-file.md).
If neither that chapter nor any later chapter has anything to show, the viewer opens the book at its start and logs why.
The size and typeface come from the settings, not from the place, and are the same for every book.

On a tour, the viewer neither reads nor saves places and settings, so that every tour is the same.

## Books without a usable bundle

The viewer makes a book's bundle when the reader opens the book, if `BookShelf::ToBeMade()` returns one of these reasons:

- The EPUB has no bundle yet.
- The bundle is damaged, or has another version of the [format](bundle.md).
- The EPUB has changed since the bundle was made.
- The bundle records different [import rules](chapter-import.md) from the firmware's, for example after a firmware update.

The [shelf importer](shelf-importer.md) makes the bundle from the EPUB without importing any chapter.
The viewer then opens the book as usual, at its saved place if the EPUB is the same.
If the importer cannot finish the bundle, it removes the file.

If this takes longer than `kImportNoteAfterUs`, or if the viewer cannot allocate the importer beside the panel's memory, the viewer shows a note that it is preparing the book.
Sleep cancels the work.
If the reader presses Confirm, the menu opens once the panel shows the book's first page.
If the viewer cannot make the bundle, a note gives the reason, such as a full card.
The viewer tries again when the reader opens and closes the menu on that note.
If the EPUB is missing, the viewer leaves the old bundle unchanged.

## Importing ahead

If the reader reaches a chapter that is not imported, the viewer [imports it while the reader waits](foreground-import.md).
For the first page of a long chapter, it imports only the [start of the chapter](page-finder.md#the-start-of-a-chapter), shows the page, and imports the rest afterward.
It shows a note after `kImportNoteAfterUs`, or at once if it cannot allocate the importer beside the panel's memory.
A press in the opposite direction or a request for sleep cancels the import.

To make such waits rare, the viewer also imports the book's other chapters while the reader reads ([Importing chapters ahead](import-ahead.md)).
It begins when all other work ahead is done and no press has come for `kImportAheadAfterUs`.
Without that delay, quick page turns would start imports that the next press abandons.
It does not wait if only the start of the chapter shown is imported, because the reader needs the rest a page or two later.

With PSRAM, a press pauses the import.
Without PSRAM, the importer uses the memory of the viewer's pages.
Down can still show the next page, if it is already in the controller's spare plane and has no pictures.
A press that needs the chapter being imported continues that import.
Most other presses abandon the import.

If an import ahead fails, the viewer shows no note.
It tries the chapter again when the reader reaches it, and shows a note if that import fails too.

## Going to sleep

The application calls `Sleep()` when the reader holds [Power](panel-and-buttons.md#sleep), [after ten minutes without input](power.md#sleep-when-nobody-uses-the-device), and when the [battery is empty](power.md#switching-off-when-the-battery-is-low).
On a T5 or PaperS3, the reader chooses [Sleep](settings.md#the-devices-settings-in-a-menu) in the menu or in Settings instead of holding Power.
The viewer drops the waiting presses, saves the place and the settings, and shows the screen that the reader chose:

- **The book's cover**, the default.
- **A band over the page**: the page shown, with a band along its bottom edge.
- **A plain page**, with the book's title and the chapter.

Each screen shows how to wake the device.
The viewer shows the plain page instead, and logs why, in two cases: it cannot show the chosen screen, or the battery is empty and the reader chose the cover.
The band uses a fast refresh, and the others use a half refresh.
The viewer waits for the gray pass before it puts the panel to sleep, so that a cover keeps its grays.

[Sleep in the book viewer](viewer-sleep.md) describes the steps, and [The sleep drawer](sleep-drawer.md) describes the screens.
After waking, the firmware starts again and opens the book at the saved place, or [shows the library](screens.md#waking-in-the-library) if the device went to sleep there.

## Clearing the cache for a cold tour

A *cold* tour opens books for which the card has no bundle, page counts, or pictures, so it measures the work of a first reading.
A firmware built with `-DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=ON` can delete those files, the *cache*, when a computer requests it over USB.

Use the Python environment from ESP-IDF, or install `pyserial`.
Wait for the tour to finish, and close the program that records the serial port.
Then run one of these commands, with the device's port in place of `COM3`:

```sh
python tools/clear-tour-cache.py COM3 --book 01a.epub
python tools/clear-tour-cache.py COM3 --all
```

The first command takes the exact filename of one visible EPUB in `/books`, including its extension and case.
The second clears the files of every visible EPUB directly in that folder.
Each command removes the books' bundles, the saved places of their contents entries, their page counts for every layout, and their [picture files](picture-cache.md).
It keeps the EPUBs, the saved reading positions, the settings, and all other files.

The tool resets the device, waits for the tour firmware to identify itself, and sends the request.
If the firmware succeeds, the tool prints `Cache cleared`, and the device stays idle.
Then start a new capture with [bn-trace](diagnostics.md), which resets the device and records the cold run.
To measure a warm run, reset the device again without clearing the cache.

If the command fails, the firmware may already have removed some files.
Check the card, and repeat the command before you record a run.

The tour firmware waits one second for a request, and only after a reset over USB.
This wait comes before the viewer starts, and counts in the time since boot.
The firmware clears the cache in a separate boot, so the trace of the measured run does not include that work.

## Its limits

[Biblionaut's limits](limits.md#pages-and-the-menu) lists the limits that a reader can notice.
These limits come from the viewer's design:

- **Another chapter's first page** uses a slow half refresh on every device except the X4, even if the viewer prepared it ahead.
- **Without PSRAM, a press can abandon an import ahead** if it needs the memory that the importer has.
  Down onto the prepared page is the main exception.
  A reader who turns pages steadily can therefore reach a long chapter before the viewer has imported it, and has to wait.
- **Without PSRAM, the importer and the pages share memory.**
  The viewer has to free its page buffers before it allocates the importer.
  If the importer still does not fit, the viewer has to free the panel's buffers too ([Sharing page memory with the importer](import-memory.md)).
- **The finder keeps one chapter open.**
  While the panel shows a chapter's last page, the finder has the next chapter open.
  After Up, it therefore has to open the chapter shown again and lay out the page.
  After Up on a chapter's first page, the finder also has to open another chapter.
- **The fonts image holds few faces at once.**
  If more than `kKeptFaces` faces are held, the viewer does not lay out the previous page ahead.
  That could release a face that the next page needs.
- **A page has no number** if its chapter has more pages than `PageCount::kMostPages`, or uses more faces than the fonts image can hold at once.
- **A damaged book** can make the viewer show the book wrongly, skip a chapter, or show a note, but must never do worse.

## Tests

The `BookViewer` tests in `reader_tests` run the viewer on a simulated panel, with books and font images that the tests write.
They are in `tests/unit/reader/book_viewer_*_test.cpp`, one file for each area, and share `tests/support/viewer_fixture.h`.

`e2e.BookViewer` runs the desktop application, presses its buttons, and compares the pages that it logs with those of `bn-pages`.

```
./build/host/tests/reader_tests --gtest_filter='BookViewer.*'
ctest --preset host -R e2e.BookViewer
```
