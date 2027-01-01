# The book viewer

[Try the desktop reader](../README.md#try-it-on-your-desktop) or [install the firmware and fonts](building.md#install-the-reader-on-an-x4-or-x3) before opening a book.
For board-specific options, see [Other boards](building.md#other-boards).

## Open a book

1. Copy each EPUB directly into `/books` on a [writable SD card](storage.md#prepare-an-sd-card).
   On the desktop, use the `books` folder inside the directory named by `BN_STORAGE`.
2. Start the reader and choose a book from the [library](screens.md#the-library).
   The library shows each book's title and author, and marks a book that you have never opened as "New".
   It shows a book that names no title by its filename, without the `.epub` extension.
   Once you have opened a book, the library also shows how much of it you have read.
   The book that is open comes first, under "Continue", and then the others that you have read, with the last one first.
   The first time you open a book, the reader prepares it on the card.
3. Open the menu to choose a chapter under **Contents**, adjust the typeface, size, or alignment under **Text**, or return to the library with **Books**.

The next time you start the reader, it reopens your last book if the EPUB is still there.
It saves [your place in each book](place-file.md) separately from [your reading preferences](settings.md).
It also prepares [upcoming chapters](#importing-ahead) while you read.

The [built-in files](fonts.md#built-in-font-partition) supply book text on a device.
The optional [interactive font trial](render-check.md#interactive-reader-on-x4) opens the same EPUBs and keeps its own library, settings, and reading positions.

## Controls

Use the following buttons on an X4 or X3.
In the [desktop window](panel-and-buttons.md#a-window-on-the-desktop), use the arrow keys, **Return** for Confirm, and **Escape** or **Backspace** for Back.

| Button | Action | On a page | In the menu |
|---|---|---|---|
| Down | next | Shows the next page with a fast refresh (every fifteenth with a half refresh), or [the end of the book](#the-end-of-the-book) | Moves the mark to the item below; from the last item, to the first |
| Up | previous | Shows the page before | Moves the mark to the item above; from the first item, to the last |
| Right | next chapter | Shows the next chapter, from its start, or [the end of the book](#the-end-of-the-book) | Shows the next page of a long list |
| Left | previous chapter | Shows the previous chapter, from its start | Shows the previous page of a long list |
| Confirm | select | Opens the menu | Selects the marked item: opens a list, or chooses an option |
| Back | back | Does nothing | Goes up one list; from the top list, closes the menu |

[Screen input](screen-input.md) keeps presses and taps in order until the viewer or its menu takes them.
The navigation buttons in the table act on press and do not repeat.
The T5's two side buttons act as Right and Left.

### Touch controls

The T5, PaperS3, Metalio E-Ink 4 Plus, Metalio E-Ink 4, and both Eegoread A4 models support taps and swipes.
Swipe down from the top edge to open the menu.
On the [A4 and A4 Lite](eegoreada4.md#touch), you can also tap the center of the bottom bezel.
Tap the [T5 face button](t5.md#the-buttons-and-touch) or the [Metalio Menu button](metalio4plus.md#the-keys-and-the-touch-panel) to open the menu on release.
Hold either button or the A4’s Home mark for 0.6 s to [toggle the light](panel-and-buttons.md#front-light-shortcuts).
Tap a menu entry to select it.
To return, tap **Back** or swipe right from the left edge of the screen.
In a long list such as Contents or Books, swipe up for the next page or down for the previous one.

| Where | Action |
|---|---|
| The left third | Shows the page before |
| Anywhere else, including the middle | Shows the next page |

### The end of the book

Down on the last page of a book, or a tap for the next page, shows a page that says "End of" and the book's title.
Choose **Books** to open the library, or **Back to the last page** to return to it.
Up, Left, Back, a tap on the left third off those rows, and a swipe right from the left edge all return to the last page too.
Right on any page of the last chapter shows the same page.
Before the first page of a book there is nothing to show, so Up leaves the page as it is.

### Read a footnote

When you see a reference such as a raised number or an asterisk, open the menu with **Confirm** or swipe down from the top edge.
The first item shows the marker, for example **Footnote 7**.
Select it to read the note.
If the page has several references, choose **Footnotes** and then the marker you want.
The menu lists them in reading order.

Use **Down** and **Up** to turn pages within a long note, or tap the same parts of the screen as when reading.
If the current note page contains references, press **Confirm** or swipe down from the top edge to see just those references.
Choose one to open it.
For example, from note 5 you can open note a, press **Back** to return to the same page of note 5, then press **Back** again to return to the book.

**Back** closes one list or note at a time.
Turning past either end of a note also closes it.
On a note page without references, **Confirm** or a swipe down from the top edge closes the note.
Reading notes leaves your saved position and page count unchanged.

The viewer follows [multi-paragraph notes](footnotes.md#where-a-note-ends) when it can identify their boundaries, even in a separate chapter.
Preparing that chapter can take a moment the first time.

## Troubleshooting

| Symptom | What to check |
|---|---|
| The desktop prints a version and quits | Launch the demo with `--window` from the repository root using the [Windows](building.md#open-the-reader) or [macOS and Linux](../README.md#try-it-on-your-desktop) commands. |
| The display shows a test pattern | On desktop, set `BN_BOOK` to the fonts image file. On hardware, build with `-DBN_BOOK_VIEWER=ON` and [flash the fonts](fonts.md#fonts-on-a-device). |
| The display stays unchanged and USB reports `Reader fonts unavailable` | [Install the matching full pack](fonts.md#fonts-on-a-device) from `builtin/fonts.bin`. Firmware updates leave the previous partition in place. |
| A book is missing | Check that the filename ends in `.epub` and has no leading dot. The library skips subfolders. On desktop, point `BN_STORAGE` at the folder **containing** `books`. |
| A book opens at the beginning | Renaming or moving the file can change where the reader looks for its saved position. Restore the original path to use the old position. |
| A chapter ends early or characters are missing | Check [messages and limits](limits.md#what-the-reader-is-told) and [font coverage](limits.md#text-and-fonts). |

## Files on the card

The viewer keeps its files in `/.biblionaut` (`books/card_paths.h`).
When you first open a book, the viewer builds a [bundle](bundle.md) for the EPUB in `/.biblionaut/bundles`.
It imports chapters into the bundle as needed.
Keep the EPUB in place because the viewer reads [pictures](page-pictures.md) from it and uses it to [rebuild a missing or unusable bundle](#books-without-a-usable-bundle).

The [book shelf](book-shelf.md) derives the bundle name from the start of the EPUB filename, a tilde, and a CRC-32 of the path with ASCII letters in lowercase.
For example, `/books/Dune.epub` maps to `Dune~5dc9a6b3.bundle`.
This keeps names short and distinguishes identical filenames in different folders.
Changing the path can leave an unused bundle on the card until you delete it.

The viewer saves [reading statistics](reading-stats.md#files-on-the-card) for each book under `/.biblionaut/stats`.
The library keeps what it shows of each book in `/.biblionaut/library` ([The library's index](library-index.md)).

### Optional pre-import

To prepare all chapters on a computer, use [`bn-bundle`](bundle.md#a-bundle-made-from-a-book) from the [host build](building.md#host-build).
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

## How the viewer handles touch

`ui::PageTouchAction()` maps the tap location to a page turn.
The top edge is the top tenth of the page (`ui::kSwipeEdge`).
A touch that lands there waits until the finger has slid down a tenth of the page (`ui::kSwipeLength`), further down than across, and then opens the menu before the finger lifts; the finger's further moves and its lift do nothing more.
If the finger lifts first, the touch acts by where it landed, as a touch anywhere else does, but only once the finger lifts.
A touch anywhere else on the page still acts as the finger lands, so a page turn does not wait for the lift.
`ui::SwipeChoices` holds the edge and the length, and the viewer uses these defaults on every device.

A menu tap acts on an item, Back in the title bar, or Previous or Next at the foot of a long list ([Actions and menus](menus.md)).
On a list with multiple pages, a tap waits for the finger to lift so a swipe can turn the page without selecting a row.
On these devices, the menu has Back in its title bar, and no mark until a button is pressed ([Drawing a menu](menus.md#drawing-a-menu)).
A touch acts on the menu that the panel shows: while presses before it have changed the menu, it waits until the panel shows the menu again.
The viewer logs each touch, where it landed in thousandths of the page across and down, and what it meant there: `book: a touch at 500/500 on the page: next`, or `book: a touch at 990/20 in the menu: back` (an item, with its number from 1; back; previous items; next items; or nothing).
It logs a swipe the same way, from where the finger landed: `book: a swipe down from 500/30 on the page: menu`.
The menu ignores a swipe that started on the reading page if earlier presses have already opened it (`book: a swipe down from 990/20 in the menu: nothing`).
So a second swipe made before the panel shows the menu does not land on Back and close the menu again.

## The menu

The menu is a separate page, shown with a fast refresh ([Drawing a menu](menus.md#drawing-a-menu)).
It uses the [screen text](screen-text.md) face and sizes independently of the book.
It shows the list's title in bold with a line under it, and below that a row for each item, with an outline around the marked row and the option in force in bold.
When a list is too long for the page, the menu shows one page of items at a time: the page that holds the mark.
On the X4 and the X3, a strip at the page's foot says what each of the four buttons below it does.
`reader::BookMenu` holds the menu's lists, what each item says, and its page for the text, and passes each choice to the viewer ([The book viewer's menu](book-menu.md)).
It shows the device's settings, such as the sleep screen and the light, as every screen's menu can ([The device's settings in a menu](settings.md#the-devices-settings-in-a-menu)).
The viewer applies a chosen option at once, and shows the menu again with the new choice: one list up, or, after a typeface, a size, or an alignment, the Text page again, with its sample paragraph in that choice.
It lays out the book's pages in what was chosen only once the menu closes.
Books closes the menu and opens the [library](screens.md#the-library).
Back from the library returns to the page shown, and choosing a book opens it where it was left.
Choosing an entry of the book's table of contents closes the menu and shows the page where the entry begins ([The contents](book-menu.md#the-contents)).
If there is nothing to show there, as where the entry leads to an empty last chapter, the viewer shows the page that was on the panel before the menu again.
When the reader closes the menu with Back from the top list, the viewer again shows the page that was on the panel before the menu, with a fast refresh: the same page, or, where a choice changes how pages are laid out, the page around the place where that page began.
If the reader opens the menu while the viewer is still preparing a page, the menu waits for that page and opens from it once the page is on the panel.

Where the settings keep no alignment, the initial alignment is left: the viewer aligns left a paragraph that the book justifies, as it does one for which the book specifies no alignment ([The face setting](face-setting.md)).
With "As in the book", the viewer justifies a paragraph that the book justifies; with "Justified", it also justifies a paragraph that the book aligns left.
On the desktop, setting `BN_BOOK_JUSTIFY` to `ragged`, `book`, or `justified` chooses the initial alignment, whatever the settings keep, and the settings go on keeping their own until the reader chooses an alignment in the menu.
The [settings session](settings.md#responsibilities) supplies the text choices and the sleep screen.
[The text choices](text-choices.md) apply them to the available fonts and panel.
The session restores the [light](book-menu.md#the-light) and [vibration](book-menu.md#the-vibration) through `DeviceSettings`.

### Page margins

Open **Text → Margins** to adjust the space between the page and the frame on all four sides.
The default is 8 pixels (`kBookMargin` in `app/viewers.h`).
The slider runs from zero to a quarter of the panel's narrower side (`TextChoices::MostMargin()`), 120 pixels on an X4 and 135 on a T5.
The book title and footer follow the margin, while menus and the library keep their original width.
When the menu closes, the viewer lays out the book around the current reading position.
The [pagination key](pagination-key.md) includes the margin, so the reader only reuses saved page counts for the matching layout.

On the desktop, setting `BN_BOOK_MARGIN` overrides the saved margin until the reader adjusts the slider.
The override leaves the saved value intact.
The desktop rejects a value that is not a number.

## The lines above and below a page

Each page of a book has a line above its text and a line below it, drawn in the smallest interface size or, without an interface face, the smallest size of the reader's typeface ([Drawing a menu](menus.md#drawing-a-menu)).
The header centers the book's title and shows the battery charge at the right, such as "55%".
The footer shows the [section's page number and count](section-pages.md) at the left, such as "12/34", centers the section title, and shows the [book percentage](book-progress.md) at the right.
A tilde marks an estimate such as "~37%" until the viewer finishes importing the book.
The next page then shows the exact percentage, even if the viewer had already drawn it ahead with an estimate.
If both numbers cannot fit in the footer with a gap between them, the viewer keeps the chapter page number.
The viewer shortens a title that exceeds its available width and ends it with an ellipsis.
On a display with rounded corners, the drawer moves the ends of each line inward as needed to keep the whole line visible.
This changes neither the book's text margins nor its page breaks.
Notes and the menu have neither line.
[The lines have their own document](page-chrome.md), which describes the room that they take from the text, the title that each page has, and where the charge comes from.

The viewer looks for a [saved count](page-index.md) before drawing the first footer in a spine document.
Each count covers one document, the same unit as the chapter buttons.
The footer uses the starts from as many documents as the section spans.
On a hit the viewer allows [30 ms in total](page-preparation.md#sections-that-span-documents) to look up saved counts in the other documents before drawing the footer.
Returning to a chapter, restarting the reader, or switching back to a previous text size can restore the number on the first page shown.
The count applies only to the matching [chapter and layout](pagination-key.md).
On a miss the viewer first shows the requested page and prepares the next one.
It then counts from the chapter's first line, page by page as Down shows them, and records each page start (`books/page_count.h`).
It borrows the finder's pager for this, a turn at a time ([How it works a turn at a time](#how-it-works-a-turn-at-a-time)).
It releases no face as it counts, where the finder releases the faces held when it begins a page with more than eight, so the count holds every face that the chapter uses ([Reading the image](fonts.md#reading-the-image)).
The viewer shows the counted pages wherever it knows them, so each page has its own number and the last page of the chapter has the last ([The page that holds a line](page-preparation.md#the-page-that-holds-a-line)).
A page can still begin between two counted pages: the page of an entry of the contents begins with its heading, and the viewer may have shown a page before it had counted that far.
Such a page has the number of the counted page that holds its last line, so the page that ends the chapter always has the last number, wherever it begins.
Down from it continues with the next line, so two of these pages in a row can have the same number.
Up from it returns to the counted pages.
The viewer saves the completed count and its retained starts in the background.
A tour skips the index, as does a font image without a layout checksum.
The footer shows a number only once the viewer knows the total and which counted page holds the page's last line.
The viewer leaves a page already on the panel alone when its number becomes available.
It redraws the next page ahead if that page now has a number, so Down can show it on the next turn.
A jump or several quick presses can reach a page before the viewer knows its number.
The footer then leaves the number blank until the next time the viewer draws that page.

The viewer keeps every page start for up to 1,024 pages in 4 KB (`PageCount::kMostKept`).
For longer chapters it keeps every second, fourth, eighth, or sixteenth start, up to 15,360 pages (`PageCount::kMostPages`).
The pages from one kept start to the next form a stretch.
After the first compaction, the last 64 words of the same array hold the starts within four nearby stretches.
When Down fills a page from a known start, its end supplies the next start without another layout.
The viewer skips this shortcut for pages filled upward or cut short and if the font setting has reported a missing face.
After a jump it lays out only enough pages to locate the end of the next page, then fills the preceding stretch for Up.
Each takes at most 15 layouts.
A successful lookup logs a line such as `book: chapter 2: restored 7 pages`.
The viewer logs the initial count and its total time, for example `book: chapter 2: 7 pages, counted in 9 ms`.
It reports the time spent finding missing starts separately, in microseconds.
The viewer logs an unsuccessful initial count and leaves numbers blank if the chapter is too long, the pager cannot lay out a page, or the fonts image cannot hold every face the chapter uses at once.
In that last case, the count uses a different face for some text than Down does, so its lines could break elsewhere.
It also logs [a neighboring document that it cannot count](section-pages.md#when-the-number-is-available) for the number of a section that spans both.
Once the count is complete, a failed lookup of nearby starts [pauses until the next page](page-preparation.md#counting).

## What it does

The viewer (`reader/book_viewer.h`) connects the [segment reader](segment.md) to the [chapter pager](chapter-pager.md).
The [face setting](face-setting.md) selects fonts for each block and the [line placer](line-placer.md) positions the glyphs.
The [page drawer](page-drawer.md) combines text and pictures in the panel’s grays.

The [mixed font check](render-check.md#mixing-a-runtime-face-with-installed-glyphs) calls `UseParagraphFace()` and supplies the matching panel glyph source before the viewer prepares its first page.
Attach an adjustable paragraph source before `Start()` so the viewer applies the saved size within that family’s range.
Both sources must outlive the viewer and keep the same glyph selection at each size throughout.
The [CSS size check](render-check.md#several-sizes-on-one-page) keeps three such selections available on one page, in the host comparison.
The check uses separate book files because the saved settings and page count keys describe only the installed faces.

[The displayed page](displayed-page.md) records the page that reached the panel while the viewer prepares another.
[The words of the notes](book-notes.md) describes what each note says.

- **The books** are the EPUBs at the top of the books folder, in the order of their names, and the viewer opens one by its EPUB's name through the shelf ([The book shelf](book-shelf.md)).
  At startup the screen switcher opens the [saved book](settings.md) where the card holds it, and the [library](screens.md#the-library) otherwise ([The screen switcher](screens.md#the-screen-switcher)).
  Presses wait while the switcher lists the folder for a book, but a request to sleep cancels the listing and closes the directory.
  When the viewer opens a book that has no bundle it can use, it first makes a bundle for the book (below).
  A file named as an EPUB that is not a ZIP file shows a note that it cannot be opened: "This file is not a book the device can read".
  A book whose bundle the viewer cannot read from the card, or whose chapters have nothing to show, also shows a note that it cannot be opened, and each note states the reason in a sentence.
  Each of these notes names the book in its title, as the Books list names it: "Dune cannot be opened" for `/books/Dune.epub`.
  A book whose file name makes its bundle's path longer than the 255 bytes a path on the card holds (an EPUB's name of more than 246 bytes) shows a note that asks the reader to give the file a shorter name.
  A page that the viewer cannot lay out again shows a note, "This page cannot be shown".
  When the card fails a read while the finder looks for a page or the drawer draws it, the viewer opens the bundle's file again ([Storage](storage.md)) and searches for the same page once more, because a card can fail one read and succeed at the next.
  It never shows a page of which the drawer could not read the whole.
  If the card fails again, the viewer keeps the page that is on the panel and shows no page of another chapter in its place, and the next press searches again.
  Where the panel shows no page of the book to keep, the viewer shows a note that it could not read the book from the card.
  That is the case while the book is being opened, and while the panel shows the menu or a note in place of the page that the viewer was laying out again; the second note is titled "This page cannot be shown".
  Closing the menu on either note opens the book again where it was left.
  On each of these notes, the buttons that move through a book do nothing, and closing the menu tries again; a log line states the reason in the code's terms.
  The library offers a retry for an empty folder, a missing card, or a folder read error.
  If the [shared bus check](storage.md#cards-sharing-the-display-bus) blocks the card, the reader stops importing and saving and shows "Memory card incompatible" instead.
  The warning stays on the panel through sleep and asks the reader to replace the card and restart.
- **Closing the menu on a note that shows no page of a book looks for the card again** before it does anything else: the viewer starts storage again (`Storage::Start()`), which finds a card that someone has put in, or taken out to copy books to it and put back ([Storage](storage.md)).
  That changes nothing while the card that was there still answers, which on a device costs one command to the card.
  With no card, the same press takes as long as storage takes to find none, and the viewer logs that it found no card (`book: found no memory card (absent)`).
  On a device, that is an attempt to start a card and, where the attempt fails within half a second, as it does for an empty slot, a second attempt ([Storage](storage.md)).
  A card put back while the viewer shows a page of a book is found only this way: the next press fails to read it, the menu then shows the note that the device could not read the book, and closing the menu on that note opens the book again where it was left.
  If the viewer cannot start, because the panel does not start, the fonts image is not valid or has no regular serif or sans, or there is no memory for the viewer, the viewer can draw nothing, and only the log records why.
- **After the panel fails, the next press starts it again** ([The panel and the buttons](panel-and-buttons.md)).
  [Panel recovery](panel-recovery.md) describes which requests survive a failure and when the viewer can try again.
  The panel fails when its controller rejects a write or never finishes a refresh, and it then stops its controller.
  The viewer closes the menu, drops the presses that waited and what it had laid out or drawn ahead, and waits for a press.
  Before it closes the menu, it applies what the reader chose on the Text page while the panel was refreshing, as Back does.
  Whatever its button, the press starts the panel again (`GlyphPanel::StartAgain()`) and shows the page again with a full refresh, as closing the menu does.
  The page is the one that was on its way to the panel or on it; where the menu had changed how pages are laid out, the viewer lays the page out again, and where a book or an entry of the contents was chosen in the menu, it opens that book or goes to that entry.
  A press made while the panel was failing counts as that press, so after a refresh that never ends, the viewer starts the panel again as soon as the panel gives up, 31 seconds after the refresh began.
  A touch on the top edge of a page counts as a press when its finger lifts or swipes, so a finger that landed there before the panel failed starts the panel again when it lifts.
  If the panel does not start, the next press tries again.
  The viewer never tries without a press, because each attempt can keep the panel busy, and its drive voltages on, until the panel gives up.
  An import under way continues meanwhile, and Power puts the device to sleep, after the viewer saves the place of the page last shown.
- **The finder finds and lays out each page** ([The page finder](page-finder.md)).
  A page belongs to a chapter: a document of the book's spine that was imported and has something in it.
  The finder skips the other documents, except for a note and a chapter that has not been imported yet (below).
  Going forward, it fills the page down from the line after the page shown.
  Going back, it uses the page shown before, with the lines it had (below).
  Where there was none, it uses the counted page that holds the line before the page shown, or fills the page up to that line if the viewer has no count of the chapter.
  Where the size, the face, or the margin has changed, it finds the counted page that holds the line at the top of the page shown, for which it counts up to that line first, for a second at most ([The page that holds a line](page-preparation.md#the-page-that-holds-a-line)).
  It lays out each block as the block's record specifies ([The face setting](face-setting.md)), and hyphenates a run's words with the built-in table of the run's language.
  At either end of the book, the viewer logs a line that there is nothing further.
  Before the first page, the page shown stays; after the last, the viewer shows the end of the book (below).
- **The end of the book is a list of the menu** ([The end of a book](book-menu.md#the-end-of-a-book)), which `ShowEnd()` opens in place of the page.
  So everything that holds for the menu holds for it: the saved place stays that of the page under it, and sleep, a failed panel, or a failed card end as they do with the menu open.
  The viewer draws it at the press, from what it holds in memory, and reads nothing from the card to draw it.
  While the panel is busy, the viewer reads where the contents' entries are, as it does behind the menu, so that the library can name the part of the book shown.
  It shows for a press for the next page or the next chapter that finds nothing, and also takes the place of the note of an import on the way whose chapter has nothing to show.
  It does not show on a [tour](book-tour.md), after an entry of the contents that leads nowhere, or where another kind of press or a request for sleep has come meanwhile.
  Where quick presses skipped the last page on their way to the end, the viewer shows that page first, and the next press forward shows the end.
  A tap made before the panel shows the end of the book is dropped, because it was for the next page and would land on a row.
- **Up shows the page shown before, as it was shown.**
  The viewer's [page history](page-history.md) keeps the boundaries and layout direction of the last 32 distinct pages shown.
  The page before the one shown is the kept page that ended where the page shown begins, and the finder lays it out again the same way, which produces the same lines.
  From a chapter's start, the page before is the page that ended the previous chapter, if that chapter was imported whole, so that the reader still reaches the note after a chapter that was cut short.
  If the finder filled that page upward anew, the page could hold a line or two more at its top, because the page shown there on the way forward ended early to keep lines together ([The page chooser](page-chooser.md)).
  Opening another book, or choosing another size, typeface, or alignment, empties the history, and the viewer keeps none of it across sleep.
  Where the history holds no page before the one shown, the previous page is the counted page that holds the line above, and without a count the finder fills the page upward.
  The page's text is inset by the margin from each edge of the panel (above): 464 by 784 pixels on an X4, with a margin of 8 pixels.
- **A note shows where the importer could not import all of a chapter**, and why, as the chapter's record in the bundle states it ([Importing a chapter](chapter-import.md)).
  The note is a page of the viewer's text, not the book's, drawn as the menu is ([Drawing a menu](menus.md#drawing-a-menu)), and its title names the chapter by its place in the book's spine.
  A chapter that the importer refused has nothing imported, and shows its note and nothing else ("Chapter 2 of 3 cannot be shown").
  A chapter that the importer cut short has its note as the page after its last page ("Chapter 1 of 2 is incomplete").
  The note states one of four reasons: the chapter needs more memory than the device has, the chapter's file in the book is not written as it should be, the file is damaged, or the book does not have the file.
  Paging reaches a note and moves past it as it does any page.
  The page after a note is the first page of the next chapter.
  The page before the note of a refused chapter is the last page of the previous chapter.
  The page before the note after a chapter that was cut short is that chapter's last page.
  Closing the menu on a note, or choosing a size there, shows the note again.
- **The viewer imports a chapter that has not been imported yet when the reader reaches it** ([The shelf importer](shelf-importer.md), [Importing a book](book-importer.md)), starting with the chapter that holds the place where the book was left, and the finder then looks for the page again.
  For the first page of a long chapter, or a page at an id, the viewer imports only the start of the chapter, shows the page, and then imports the whole chapter ahead ([The page finder](page-finder.md#the-start-of-a-chapter)).
  The importer reads the chapter from the book's EPUB, if the EPUB has the length the bundle records and its ZIP directory has the checksum the bundle records.
  The [book shelf](book-shelf.md) computes that checksum when it opens the book, and where it could, the importer compares only the length, and does not compute the checksum again for each chapter.
  The importer adds the chapter to the bundle that the shelf has open, whose file the shelf opens for update meanwhile, so that neither of them reads the bundle's header and its chapters' records again.
  Once the chapter is committed, or where the import fails or is canceled before its commit, the shelf reads the bundle as before; where a commit fails or is canceled partway, the shelf opens the bundle again.
  The importer does not read the book's package, which took up to a third of a second on an X4, because the bundle records what a chapter needs of it ([Importing a book](book-importer.md)).
  Each import at the press opens the EPUB and reads the chapter's style sheets, which an importer kept for the whole book would do once: for the books in `corpus/`, about 7 more reads of the card for each chapter (counted on the desktop), or about 35 ms on an X4 at the 5 ms a read measured there as it reads a package ([The package](package.md); calculated).
  The viewer does not keep the importer after an import at the press, because on a device without PSRAM the importer's memory does not fit beside the memory the viewer lays out and draws pages in (below); the import ahead keeps it from one chapter to the next.
  A note shows the reader that the chapter is being prepared ("Preparing chapter 2 of 3") until its page appears.
  On a device with PSRAM, the importer's memory fits beside the viewer's, and the viewer shows the note only once the import has lasted a second.
  On a device without PSRAM, the viewer first frees the memory it lays out and draws pages in, and keeps the panel's, so that it too shows the note only once the import has lasted a second (below).
  Where the importer does not fit even so, the viewer shows the note at once with a fast refresh, as for a page turn, and then frees the rest of its memory to import the chapter.
  The viewer then shows the chapter's page with a half refresh, which clears what the fast refresh left.
  `PageMemory` (`reader/page_memory.h`) holds the memory that the viewer lays out and draws pages in, frees it for an import, and allocates it again afterward.
  On a device without PSRAM, the viewer and importer reuse the [reader workspace](import-memory.md) when the switcher can reserve it.
  If the viewer cannot import a chapter, because its EPUB is not on the card, the memory is not free, the card is full, the book is too large for the importer's memory, or the import fails, it shows a note that states this and the reason ("Chapter 2 of 3 cannot be opened").
  Where the EPUB is not on the card, the note asks the reader to copy it back, and where the card is full, to delete files from it.
  If the card now finds an EPUB it could not find when the book opened, and the bundle was made under other import rules, the note asks the reader to reopen the book from the library so the viewer can rebuild the bundle.
  The reader can page to this note and past it as to the others; the viewer records nothing about the chapter, and tries again when the reader next reaches it.
  When the card fails a read of the book during a chapter's import, the book importer begins the chapter again, once ([Importing a book](book-importer.md)).
  If the card fails another read, or a read as the importer opens the EPUB, the bundle records nothing about the chapter, and the note states that the device could not read the book's EPUB file from the memory card, and that opening and closing the menu tries again.
  While the importer imports a chapter, a press in the other direction cancels the import, just as it abandons a pending page, and putting the panel to sleep also cancels it.
  Any other request waits for its page.
- **The viewer imports chapters ahead** while the reader reads the page shown, every chapter that has not been imported, so that the reader seldom waits for an import ([Importing ahead](#importing-ahead)).
- **The viewer lays out a book's text by the book's body class**, which decides the faces of text that the book sets in a serif or a sans ([The face setting](face-setting.md)).
  The bundle's counts give the class when the viewer opens the book, and a book with too little text imported has none yet: all its text is then in the typeface that the reader chose.
  A chapter that the viewer imports at a press contributes to the class before the viewer lays out its first page.
  Background imports update the bundle totals while the page on the panel, its layout, and its count stay together.
  The viewer checks the latest totals when it can change faces, once the importer has returned any memory it borrowed.
  Several imports can change the class and change it back without any work on the count.
  On Down, the viewer can change faces if the next page starts at the beginning of a block (`page_.next.into == 0`).
  On Up, the current page must start at a block boundary instead.
  The viewer then fills the previous page upward, since replaying an earlier page in different faces could change where it ends.
  In either direction the viewer checks that the pages meet at exactly the requested place, and retries in the old faces if they overlap or leave a gap.
  A chapter jump, a contents selection, or a reflow such as a change of text size can use the new class immediately.
  When the viewer tries the new faces it discards pages prepared in the old ones but keeps the page history until it accepts the new layout.
  It then clears the history, switches to the [pagination key](pagination-key.md) for those faces, and looks for a matching saved count before counting again.
  A press that reverses the turn before the panel refreshes restores the class of the page still on the panel.
  It logs the change (`book: its body serif: the viewer lays its text out by that`).
- **The viewer makes a bundle for a book that has no bundle it can use when the book is opened** ([Books without a usable bundle](#books-without-a-usable-bundle)), and then opens the book like any other: at the place where it was left, if one was saved for the same EPUB, and from its start otherwise.
- **The drawer draws a page by reading the chapter again** ([The page drawer](page-drawer.md)).
  The pager records which lines are on a page but not their text, so the drawer reads the blocks of those lines again and places each line's glyphs where the block and the line's top put them.
  It also draws a drop cap of letters or of a picture beside its lines, the marker before a list item, a rule's line, the lines under and through text, and a picture that stands by itself, each as the face setting lays it out.
  The drawer does not draw a capital or a marker that there is no room left for, and a log line after the page's line reports it.
- **The viewer makes a page's pictures before it shows the page.**
  Once the drawer has placed the page's glyphs, the viewer makes the page's pictures that the picture cache does not have from the book's EPUB, one step at a time, and then shows the page with them ([Page pictures](page-pictures.md)).
  The viewer first reads each small picture among the words into the page's own bytes, once per size, and the glyph panel places it with the glyphs.
  It then prepares the pictures placed as boxes and keeps them in the cache so the glyph panel can read their rows as it makes the page's bands.
  The viewer handles a press while it makes them as it handles one while a page is pending ([How it works a turn at a time](#how-it-works-a-turn-at-a-time)).
  The viewer logs a line about what happened to each picture, and one after them with how many pictures the page had and how long they took to be ready.
  The line about a picture among the words says so, and reports how long making it took, without the details of its file.
  For a progressive JPEG made from a copy, a separate line reports how long copying took and how many scans the JPEG reader decoded and left out.
  For a newly drawn SVG in a picture box, the viewer reports how many shapes the renderer filled and stroked, and what it left out.
  A long list continues on another line with the same picture number.
  A page has up to 32 distinct small pictures among the words, subject to the [space available](limits.md#pictures).
  Any that do not fit compete with larger pictures for the page's eight boxes.
  The viewer counts a picture with no box available or no known size as not placed in the log after the page's line.
- **It reads the fonts image one face at a time**, as a device must ([Reading the image](fonts.md#reading-the-image)).
  When the finder begins a page with more than eight faces held, it releases them all ([The page finder](page-finder.md)), and the page then holds the faces it needs again.
  It does the same before the viewer draws its menu, a note, or a screen for sleep that takes the page's place.
  The viewer logs which faces are held whenever that changes.

The drawer's own document lists what it does not draw ([The page drawer](page-drawer.md)).

## Reading statistics

The viewer measures [reading time and characters](reading-stats.md) from the pages that reach the panel.
It pauses timing at the press that requests another page or opens the menu.
Choose [Reading statistics](book-menu.md#reading-statistics) to see the session and book totals, reading speed, and estimated time left in the chapter and book.
When the device knows the local date, [Daily reading](book-menu.md#daily-reading) shows the last week, offers 30 days of history, and lets the reader choose a daily time goal.

## Where a book was left

[Saving reading progress](reading-progress.md) describes how the viewer schedules a save after a page reaches the panel.
The shelf keeps where each book was left, in a file on the card for each book ([The book shelf](book-shelf.md)), and does not save a place that is already the saved place.
The viewer saves its settings at the same moments, if they changed ([The reader's settings](settings.md)).
If the card fails to store the place, the shelf keeps it, and the viewer tries again before the panel goes to sleep or another book opens, but not while the page rests.
A page's place is where the page begins, and the viewer saves it:

- **once the page has been shown, including its grays, and half a second has passed** with no other request.
  The viewer does not save each of the pages turned one after another, only the page the reader stops at; losing power loses at most the page shown in the last half second;
- **before the panel goes to sleep**, and **before another book opens**, if the page shown has not been saved by then.

The half second can end while the menu is open, or while the viewer imports a chapter that a press reached.
The viewer saves the place then too, once the panel is at rest, except while the importer commits the chapter.

The viewer reports that it waits for nothing but a press (`Idle()`) only once the place and the settings are saved, so a device that sleeps lightly meanwhile stays awake for that half second, and a restart while it sleeps loses no page turned ([Light sleep while reading](power.md#light-sleep-while-reading)).

A note is not a place in the book, and the viewer saves no place on one: the saved place stays that of the page shown before the note.
A page that stays on the panel because the card failed to read another keeps its saved place too.

The viewer opens a book where it was left if the saved place belongs to the book ([The book shelf](book-shelf.md)), and the finder finds the place again in its chapter ([The page finder](page-finder.md)); otherwise the viewer opens the book from its start and logs why.
It opens a book at its saved place by searching forward from that place for a page to show.
If the chapter where the book was left and every chapter after it have nothing to show, as can happen once the book's bundle has been made again, the viewer opens the book at its start and logs this (`book: nothing to show from where it was left: the viewer opens it at its start`).
Each run begins in the size and typeface that the settings keep, which are the same for every book, whatever size and typeface a book was left in ([The reader's settings](settings.md)).
The viewer resolves the saved name in the current font image before choosing the available size nearest the requested pixels, so changing the order of families preserves the choice.
The page then begins with the line that holds the place, so for a book left in another size, the viewer saves the place again as that line's place.
On a tour the viewer neither reads nor saves a place or its settings, so that every tour is the same.

## Going to sleep

The reader can hold [Power](panel-and-buttons.md#sleep) or choose Sleep on the T5 or PaperS3.
The application also puts the device to sleep [after ten minutes without input](power.md#sleep-when-nobody-uses-the-device).
In each case, the viewer saves the reading position and settings and shows the picture chosen in the Sleep screen list before the panel sleeps.
It does the same when the application [switches the device off because its battery is empty](power.md#switching-off-when-the-battery-is-low), and the screen then says that, and what to do.
[`reader::ViewerSleep`](viewer-sleep.md) manages this final screen, waits for its refresh, and puts the display to sleep.
`reader::SleepDrawer` draws each screen, which says how to wake the device ([The sleep drawer](sleep-drawer.md)).
The device sleeps on the page shown: the viewer drops any press that it has not acted on yet.
The desktop's simulated devices, the X4, the T5, the PaperS3, the Metalio E-Ink 4 Plus, the Eegoread A4, and the Metalio E-Ink 4 can sleep and show these screens ([The Metalio E-Ink 4 Plus](metalio4plus.md#power), [The Metalio E-Ink 4](metalio4.md#power)).

- **The book's cover**, which the viewer shows unless another screen is chosen, as large as fits above the line that says how to wake the device.
  For a book with no cover, a cover that it cannot show, no book with pictures open, or an empty battery, it shows the plain page instead, and logs why.
- **A band over the page**: the page that the panel shows, with that line in a band across its foot, and without the battery's charge above it.
  The band goes over a page of the book: where a note is on the panel in place of a page, the viewer shows the plain page instead, and logs why.
  The viewer first draws the page shown again where the panel shows something else in its place, or where the viewer has drawn another page or abandoned one since, and the band goes over that page.
  It also draws that page again where more than eight faces are held, since the band's own may not fit beside them, and the page on the panel still needs them.
  The panel shows something else while the menu is open, and where sleep cancels a chapter's import: the note that a chapter is being prepared, or the menu in which the reader chose an entry of the contents.
  The viewer draws another page when it draws the page after ahead, and it abandons a page for a press the other way and when sleep cancels an import, and then keeps no pictures of the page shown.
  Where the viewer cannot draw the page again, it shows the plain page instead, and logs why.
  The viewer shows it with a fast refresh, which drives only the pixels that change.
- **A plain page**, with the book's title, which chapter is open and how many the book has.

The viewer shows the cover and the plain page with a half refresh.
It waits for the screen's gray pass before the panel sleeps, so that a cover keeps its grays.
It logs which screen it showed: `book: asleep, the screen shows the cover`.
Waking is a fresh start, which opens the book where it was left.
After a sleep in the library, it [shows the library](screens.md#waking-in-the-library).

## Books without a usable bundle

When the viewer cannot use a book's bundle (`BookShelf::ToBeMade()`), the shelf importer makes a bundle for the book with the book importer when the viewer opens it ([The shelf importer](shelf-importer.md), [Importing a book](book-importer.md)), with none of its chapters imported:

- **an EPUB with no bundle yet**: the importer makes its bundle in the viewer's folder, which the viewer creates if it is missing;
- **a bundle of another version of the format, or a damaged one**: the importer rebuilds it from the book's EPUB.
  A bundle is damaged where its header page or one of its tables does not match its checksum, where neither of its slots does, or where it holds values that cannot be valid ([The bundle](bundle.md)); the shelf checks the tables each time the book is chosen;
- **a bundle made from the EPUB before it changed**: the EPUB does not have the length the bundle records, or its ZIP directory has a different checksum, and the importer rebuilds the bundle from the EPUB.
  The shelf checks a book's EPUB each time the book is chosen ([The book shelf](book-shelf.md));
- **a bundle made under other import rules**: the bundle records other text rules or another import version than the importer has ([Importing a chapter](chapter-import.md)), as it does after a firmware update that changes how the importer imports books, and the importer rebuilds the bundle from the EPUB.
  Every chapter of a book then shows as the firmware imports it now.

The viewer then opens the book like any other: where it was left, if a place was saved for the same EPUB, and it imports the chapters as the reader reaches them.
A place belongs to the same EPUB if the EPUB has the same length and its directory has the same checksum, whenever the EPUB was written ([Where a book was left](place-file.md)).
So a book whose bundle was made on a computer and rebuilt on the device from the same EPUB opens at its place, even though the card records a different time for the EPUB than the computer did.
The bundle records that the book viewer made it, and that the EPUB was last written at the time the card records.

The viewer handles memory and sleep, and shows the note once the work has lasted a second ("Preparing" and the book's title, or "Preparing the book" before the importer has read the book's package whole), as it does for a chapter (above).
Any other request waits, as it does while any book's first page is pending, since there is no page of the book to go back to.
If the importer begins a bundle and does not finish it, because sleep canceled it or it failed partway, the viewer removes the bundle, so that it is not mistaken for a finished one.
A book whose bundle cannot be made shows a note with no page of the book, titled with the book's name ("Dune cannot be opened"), that states the reason: there is not enough free memory now, the card is full, the card failed to read the EPUB, the book is too large for the device, the import failed, or, for an unusable bundle whose EPUB is not on the card, the device needs the EPUB and the reader should copy it back to the card.
In that last case the viewer leaves the bundle unchanged.
The book is too large for the device where its package needs more memory than the importer's package reader has (`BookImporter::OutOfMemory()`, [Importing a book](book-importer.md)).
Trying again with the same memory fails the same way, so that note does not say "now", as the note for memory that is not free does.
The card is full, too, where it has no room to create `/.biblionaut/bundles`, which the viewer creates before it makes the first bundle.
The notes call importing "preparing": a reader should not have to know what importing a book is.
On this note, the buttons that move through a book do nothing, and closing the menu on it tries again.
A file named as an EPUB that is not a ZIP file is not a book, and shows a note that states this (above).

## Importing ahead

[Foreground imports](foreground-import.md) describes how the viewer takes over a chapter already in progress.
An import at the press makes the reader wait at a chapter's start for as long as the import takes.
So the viewer imports chapters while the reader reads:

- **When**: once the page shown has rested.
  The panel is at rest, the menu is closed, nothing else is left to do ahead for the page (the page after is laid out, drawn, and written, and the page before laid out), and no press has come for two seconds since the last press or the last page shown (`kImportAheadAfterUs`).
  The wait keeps a reader who turns pages quickly from setting off imports that the next press would abandon.
  The rest of a chapter of which only the start is imported does not wait for the two seconds, because the reader needs it a page or two later.
  A tour does not wait: it presses nothing until the import is over, and requests its next page only then.
- **Which chapters**: first the chapter shown, where only its start is imported, and then every chapter that has not been imported, outward from it: those after it, nearest first, and then those before it (`kImportAheadReach`).
  `reader::ImportAheadChooser` chooses each chapter from the chapters' records, which the [import coordinator](import-ahead.md) reads for it, and `ImportAhead()` can set a shorter reach ([The chooser of chapters to import ahead](import-ahead-chooser.md)).
  Once every chapter is imported, or the viewer could not import the rest, it does nothing more ahead.
- **How**: as an import at the press does (above), a step at a time between the viewer's other work, and with no note.
  The viewer keeps the importer from one chapter to the next, with the EPUB open, so the importer opens the EPUB and reads the book's package once for all the chapters it imports in a row ([The shelf importer](shelf-importer.md)).
  The viewer logs each chapter that it imports ahead (`book: chapter 2 has not been imported: the viewer imports it ahead`), and the shelf importer logs how long the chapter took, pauses included (`book: chapter 2 imported in`, then the milliseconds and the result).
  With PSRAM, the importer fits beside the viewer's memory, and the viewer frees nothing.
  Without PSRAM, the viewer frees its pages' memory first, as for an import at the press, and so stops the finder.
  It keeps what Down needs without the finder: the page after, which the panel wrote ahead into its spare plane, and where the chapter shown ends.
  After the import, it allocates its pages' memory again, and the finder opens the chapter shown again, so that the viewer can lay out, draw, and write the pages around the page shown ahead as before.
  The finder does not lay out the page shown again, since the panel shows it and nothing reads its lines.
  `reader::ImportAhead` tracks the run from the first search through any recovery.
  It keeps the importer while it works on a chapter, while a press pauses that work, and while it looks for the next chapter.
  Sleep releases the importer in all three states, but counts an abandoned chapter only in the first two.
- **A press during the import pauses it, continues it, or abandons it.**
  The viewer identifies the requested destination and `ImportAhead::Press()` decides how the run responds.
  `TakeAskedAhead()` applies that decision and tells the viewer whether to handle the press through normal navigation.
  - With PSRAM, any press pauses it: the viewer handles the press as usual, and continues the import at the next rest.
    The finder then reads the bundle through the file that the importer has opened for update, between the importer's steps.
    The importer writes a chapter after every chapter committed, so the finder reads nothing that the importer writes.
    The viewer lets nothing read the bundle while the importer commits a chapter, so a press made then waits for the commit, which takes a few steps.
  - Without PSRAM, Down also pauses the import if the panel wrote the next page ahead and the page has no picture boxes.
    The panel shows that page from its spare plane with the memory that the viewer kept, and the viewer continues the import at the next rest.
    Once that chapter is imported, the viewer frees the importer, allocates its pages' memory again, and lays out the pages around the page shown ahead, and imports the next chapter at the next rest.
    The viewer keeps the page's own pictures with the letters and reports them and their preparation time when Down shows the page.
    A picture box still needs the buffers the viewer freed, so Down onto a page with a box abandons the import.
  - Down from the chapter's last page or its note, or Right, where it reaches the chapter being imported, continues the import at the press, as an import at the press.
    So does Down past the prepared page, where the viewer is importing the rest of the chapter shown.
    The reader waits only for what is left of the chapter, or of its start if that is enough for the page, and sees the note that the chapter is being prepared once the wait has lasted a second.
  - The panel can show the prepared page only once.
    If a second Down arrives before the import resumes, it continues the import when the prepared page ended the chapter and the importer is working on the next chapter.
    If the current chapter has another page, the viewer releases the importer so the finder can lay out that page.
    A chapter that was cut short still has a note after its last page.
  - Without PSRAM, other presses that need the finder's memory abandon the import, including Up, a request for a different chapter, the menu, and Down onto a page with a picture box.
    The viewer frees the importer, commits nothing of the chapter, allocates its pages' memory again, and handles the press as a request with nothing laid out ahead.
  - With PSRAM, a search that reaches another chapter that has not been imported abandons the import, since the viewer has one importer.
  - On every device, another book and sleep abandon it.
  - The viewer begins an abandoned import again at the next rest, from the chapter's start; the chapters that it imported before stay imported.
    It logs what each press did to the import (`book: chapter 2: a press abandons its import ahead`).
- **A failure ahead shows nothing**: a note would interrupt a page that has nothing to do with it.
  The shelf importer logs the failure (`book: chapter 2: the viewer could not import it`, then the reason), and the viewer imports the chapter when the reader reaches it, where any note appears.
  The chooser does not choose that chapter again until a book is opened, and goes on with the other chapters.
  Where the reason holds for every chapter, or more than eight chapters failed, the viewer imports nothing more ahead in the book ([Chapters that could not be imported](import-ahead-chooser.md#chapters-that-could-not-be-imported)).

## How it works a turn at a time

Nothing in the viewer waits.
In each turn of the loop the viewer works for about 20 ms.
The [shared loop for a turn](architecture.md#the-job-executor) checks the deadline between steps.
Opening a book, seeking, paging, finding a note, drawing and importing in the foreground can also end their slice when input arrives.
For example, a press in the opposite direction can cancel an import on the next turn without waiting for the full 20 ms.
The application still owns dispatch and the viewer still decides what can be canceled.
When a picture needs a worker to finish, the viewer returns to input handling.
A worker that can wake the loop lets it pause between turns while the viewer still reports that it is busy.
It divides its work into small pieces:

- it opens a bundle and a chapter in steps, a turn's worth at a time;
- it steps the pager;
- it reads a block one item per step, and passes the block's text to the placer 512 bytes per step;
- it passes the panel one band of the page per step.

The viewer handles a request first.
A due progress save gets its own turn before the viewer starts work ahead.
Otherwise `NextRestWork()` chooses page preparation, then an import, then a tour request.
`Tick()` and `WorkWaiting()` use the same order.
A drawing that waits for the panel keeps its turn, even though the loop can pause until the panel answers.
A pending save keeps the device awake until the viewer saves the place or settings.
During the delay before an import, the device can sleep lightly.

**The viewer lays out, draws, and writes the next page ahead.**
[Page preparation](page-preparation.md) keeps the drawing in progress and the chapter count together so that a new page number can invalidate the drawing.
While nothing else is requested, and the panel is refreshing or showing the page, the finder lays out the page after the one shown, in turns of 5 ms ([The page finder](page-finder.md#laying-out-the-next-page-ahead)).
During a refresh, the [scheduling policy](architecture.md#the-job-executor) limits that work to the time left in the foreground turn.
If the panel used the whole turn, layout waits for another.
Once that page is laid out and the panel has released the page shown, the viewer draws the next page in the same turns, into the glyph list that the page shown no longer needs ([The page drawer](page-drawer.md)), and makes its pictures.
Once the panel is at rest, the viewer has the panel write the next page into its new-image plane before it is shown ([The glyph panel](glyph-panel.md#writing-a-page-ahead)).
Down then only has to start the refresh, or to continue the work on the page after from where that work stopped.
Laying out the page, which in a long paragraph is the longest part of the work, drawing it, making its pictures, and writing its planes all happen while the reader reads the page shown.
A press waits behind at most one 5 ms turn of this work and one step of the pager, the drawer, or the picture maker, or one band of the panel.
If laying out the page ahead would release the faces held, the viewer waits until the panel has released the page shown, whose glyphs are in those faces.
The viewer does all of this for every fifteenth page turned too, which it shows with a half refresh.
Any other request, and any change to how pages are laid out, discards what was laid out or drawn ahead.
The viewer draws the list again for the request, and if the panel is still writing the page after, the panel stops writing it and writes the requested page like any other.
The viewer does not lay out ahead a note, or any page after a note.
Once nothing else is left to do ahead, it imports chapters ahead, if any has not been imported ([Importing ahead](#importing-ahead)).
A tour requests its next page once nothing more is left to do ahead, imports ahead included, as a person reading would turn it.
`DrawAhead(false)` keeps the list holding the page shown, for the tests that inspect it.

**The viewer saves or counts the chapter's pages next** ([The lines above and below a page](#the-lines-above-and-below-a-page)).
Once the viewer has prepared the next page, it can advance a [pending count save](page-preparation.md#saved-counts) by one step per turn.
When the viewer still needs a count, the finder lays out the chapter's pages one after another in its pager.
A press abandons the page being counted, and the count goes on from that page once nothing else is left to do ahead.
The viewer checks the time spent counting between turns.
After two seconds of work on the same displayed page (`BookViewer::kCountPerPageUs`), it pauses until it shows another page.
The same budget covers finding missing starts in a long chapter.
The viewer can then prepare the previous page, import ahead, continue a tour, or [sleep lightly](power.md#light-sleep-while-reading).
It resumes at the first page it has yet to count.

**On a chapter's last page, the viewer prepares the first page of the next chapter.**
Once the viewer has finished or paused counting the chapter shown, the finder looks for that page in the same turns, as it would after the press ([The page finder](page-finder.md#finding-the-first-page-of-the-next-chapter-ahead)).
The viewer then draws the page and writes it into the panel's spare plane, as it does the next page of a chapter, with its own chapter's title and saved page number, so Down only has to start the refresh.
Where the next chapter has not been imported yet, the viewer imports it ahead first, and then prepares its first page.
A press that arrives while the finder is looking for the page goes on from where the search stopped.
The finder keeps one chapter open, so it closes the chapter shown for this.
Up on a chapter's last page therefore opens that chapter again, and lays out the page before after the press.

**The viewer lays out the page before ahead too.**
Once the viewer has laid out, drawn, and written the page after ahead, or where there is no page after to lay out, and has finished or paused counting, the finder lays out the page before the one shown in the same turns ([The page finder](page-finder.md#laying-out-the-previous-page-ahead)).
It lays out the page that Up would request: the page as it was shown, where the history has it, and otherwise the counted page that holds the line above, or without a count the page filled up to the top of the page shown.
Up then uses that page, as Down uses the page after, and the viewer only draws it and writes its planes.
The page's log line reports how long laying it out took before the press (`laid out ahead in`), as it does for the page after.
The finder lays out the page before only in the chapter of the page shown, so Up from a chapter's first page lays out the last page of the chapter before after the press.
On a chapter's last page, the finder has the next chapter open instead (above), and lays out no page before unless the page after is a note, or there is none.
When the finder begins a page while more than eight faces are held, it releases them all, and the viewer drew the page after in some of them.
So the viewer lays out the page before ahead only while no more than eight faces are held, and otherwise lays it out after the press.
With drawing ahead off (`DrawAhead(false)`), the viewer does not lay out the page before ahead.

**Every press counts.**
The viewer handles presses in the order they arrive, and keeps up to 16 presses waiting while it cannot handle them yet.
It drops a press that arrives while 16 wait, and logs `book: the viewer drops a press: 16 presses already wait`.
A requested page is pending until the panel shows it: while the viewer lays it out and draws it, and while the panel writes it.
While a page is pending, the viewer handles a press as soon as it can:

- A press the same way as the one that requested the page (Down after Down) waits until the pager has laid out the page, because the next page begins where that page ends.
  The viewer then skips the page without drawing or showing it.
- A press for a chapter waits until the pending page is laid out, and the viewer handles it from that page.
- A press the other way (Up after Down, Left after Right) abandons the pending page, and the viewer logs a line.
  If the viewer skipped pages on the way to it, it lays out the last of them again, as it laid out that page before, and shows it.
  Otherwise it keeps the page shown and leaves the panel alone.
  If the panel shows something else in place of that page, the viewer draws and shows the page again.
  That is the note that a chapter is being prepared, after the viewer has imported a chapter for the abandoned page, or the menu, after the reader chose an entry of the contents in it.
- When the viewer has opened a book and has not yet shown a page of it, a press the other way has no page to return to, even when the reader chose the book that was already open.
  The viewer handles every press from the pending page once it has drawn that page, until it shows a page of the book.
- The menu waits until the page is on the panel, and opens from it.
- As the device starts, only the keys on the case can press anything before the first page is shown: the input ignores the glass until then ([Touches as the device starts](panel-and-buttons.md#touches-as-the-device-starts)).

So presses made during a refresh end where the reader expects them to.
Down three times shows the third page on, Down and Up show nothing new, and Down, Down, and Up show the page after the one shown.
[The page route](page-route.md) translates turns into finder goals and decides when another press can supersede a pending turn.
The viewer keeps a route of up to 16 requests, one for the pending page and up to 15 for pages skipped on the way.
Each request keeps the goal the finder used, what the reader asked for, and whether the page was to match one shown before.
A press that would extend a full route waits until the pending page is shown, even while a book is opening.
A press that reverses a turn from a page on the panel can still go back along the full route.

The viewer lets a refresh that has begun finish, and skips the page's grays.
On the X4, if another page turn is waiting during a fast refresh that keeps power on, the panel can release the page and maintain its drive voltages for at most 200 ms.
The wait allows time to lay out several skipped pages and draw their destination.
Further presses during layout do not restart the deadline.
The viewer ends the wait early when the turns cancel with no request left, or a foreground import begins.
A page ready in that time can use the old plane directly.
If the wait expires, the panel switches off and the next turn needs a half refresh because the released page can no longer supply its strips.
A request for sleep ends the wait.
While a book's first page is pending, there is no page of the book to return to, so the viewer waits until that page is drawn, and then handles the press from it.
While the menu is open, the menu handles each press in order once the panel is at rest, and the viewer then draws and shows the menu once.
Until the panel is at rest, the presses that wait give the viewer nothing to do, so the loop pauses between its turns (`Screen::WorkWaiting()`), and the end of the refresh ends the pause.
For example, Down twice and Confirm choose the item two below the mark.
A press after the one that closes the menu waits for the page that the menu closes on.
If a request leads nowhere, as a request for the page after a book's last page does, the viewer lays out again the page that it abandoned or skipped for that request, and shows that page.
It does the same with the page shown where the panel shows something else in its place, such as the note of an import on the way whose chapter has nothing to show, or the menu, unless it shows the end of the book.

The viewer keeps the page in a glyph panel (`ui/glyph_panel.h`), as every screen that draws with the fonts image does.
The page is a list of its glyphs, 12 bytes each and at most 3,072, from which the glyph panel makes the panel's bands, 16 rows at a time, as the panel requests them: once for the black-and-white refresh, and on a panel with four levels once more for the gray pass ([The glyph panel](glyph-panel.md) explains more).
The faces of a page's glyphs stay held until the page is shown.
The reader and the panel take their refresh settings from `hw::SystemRefreshPolicy()`.
Only the X4 uses the queued turn wait, fast book selection, and fast chapters by default.
For the desktop simulator, set `BN_REFRESH_TRIAL` in the environment to compare policies.
On test firmware, use `-DBN_REFRESH_TRIAL=` with one of the values below when building with `BN_BOOK_RESPONSIVENESS`.
Clear the cached setting with `-DBN_REFRESH_TRIAL=` before building regular firmware.

| Trial | Queued turn wait | Fast book selection |
| --- | --- | --- |
| `baseline` | Off | Off |
| `turns` | 200 ms | Off |
| `books` | Off | On |
| `both` | 200 ms | On |

No trial shows another chapter with a fast refresh, so `both` on the X4 differs from its default in that alone.
The trials apply to the X4, X3, Metalio E-Ink 4, A4, and A4 Lite.
The X3 and A4 controllers copy the displayed image to the old plane and retain it across power-off.
Their next turn can still use a fast refresh after the wait expires.
The X4 and Metalio E-Ink 4 swap planes and can need a half refresh after the wait expires.
On the T5 and [PaperS3](x4-responsiveness.md#papers3-baseline), `books` and `both` enable fast book selection alone.
The [T5 trial](x4-responsiveness.md#t5-baseline) left traces of the library on the page, so the default keeps the half refresh.
Both readers power down the panel on every refresh without waiting for a queued turn.
The Metalio E-Ink 4 Plus keeps its normal settings in every trial.

The viewer shows a page on the panel with:

- a fast refresh for another page of the chapter, but a half refresh for every fifteenth;
- a half refresh for the first page of another chapter or another book, with two exceptions on the X4.
  A turn from a page of one chapter to a page of another, in either direction, uses the fast refresh of a page turned within a chapter (`UseFastChapters()`).
  A chapter chosen in the menu keeps the half refresh, because the menu covers the page.
  When reading a page, choosing a book from Books can use the same fast refresh as returning from a menu.
  For both, an intervening preparation notice, a note before the page, or a destination that is itself a note keeps the half refresh.
  The fifteenth refresh and a panel without the correct old image still require a half refresh;
- a full refresh for the first page of all, or on an X4 a half refresh, where the run before ended in order ([Sleep](panel-and-buttons.md#sleep)).

After the gray pass, or, on a panel that swaps its planes as the X4's does, after every switch-off of the drive voltages, the panel requests the page once more and writes it into the old-image plane in black and white before the next page begins, so that the next fast refresh leaves no trace of this one.

When a page has picture boxes, the glyph panel makes bands of the page's rows from the top so it reads each box's rows from the cache once per pass, in order.
On a panel turned a quarter turn, as the X4's is, a band of 16 of the page's rows is 16 of the panel's columns, the panel's full height, and the X4's panel writes it as a window two bytes wide, which takes about 0.16 ms more than writing the same bytes as part of whole rows ([Windows of a plane](panel-and-buttons.md#windows-of-a-plane)).
When a page has no picture boxes, the glyph panel makes bands of the panel's rows, even if the page has small pictures among the words.
If the panel requests the page again, the glyph panel reads the boxes from the cache again.

For each note shown, the viewer logs a line that states the chapter, the note, the reason that the chapter's record holds, as `bn-bundle` names it, and how long finding the chapter took: `book: chapter 2: the note that it is refused (no memory), made in`, followed by the milliseconds.
For each chapter it imports, the viewer logs that the chapter is not imported, which EPUB it imports the chapter from, and how long importing took and the result (`book: chapter 2 imported in`, the milliseconds, `whole`, and its blocks, or `book: chapter 2: its start imported in`, the milliseconds, `started`, and its blocks), or why it could not import the chapter.
It logs that the importer began a chapter again after the card failed a read (`book: chapter 2: the card failed a read, and the importer began the chapter again`).
It logs that the panel failed (`book: the panel failed: the next press starts it again`), whether a press then started it again (`book: the panel started again`) or it did not start, and that the device went to sleep while the panel was down.
It also logs whether it freed all the memory it could for the import, and whether a press or sleep canceled the import.
For the import ahead, it logs each chapter that it imports ahead, and what a press, another book, or sleep did to the import ([Importing ahead](#importing-ahead)).
For each book whose bundle it makes, the viewer logs why (`book: book.epub: no bundle yet: the viewer makes a bundle from its EPUB`), which EPUB it makes the bundle from, and how long making it took and from how many documents (`its bundle made in`, the milliseconds, `of 3 documents, none imported yet`), or why it could not make the bundle, and that it removed a bundle it had begun.

[Book viewer diagnostics](viewer-diagnostics.md) describes when these reports are made.
For each page shown, the viewer logs two lines, since the two together would be more than a line of log text holds (192 bytes):

- The first line reports where the page is and how long making it took: opening its chapter, paging it, and drawing it.
  For a page shown before and laid out again as it was, the line reports that.
  When the viewer shows the page on the panel again, in place of an import's note or the menu, the line reports only what showing it again took.
  For a page laid out ahead, the line reports the paging time that remained once the page was requested, followed by how long laying it out took before it was requested; for a page drawn ahead, it reports the same for drawing.
- The second line reports how long the panel spent: writing its planes (for a page written ahead, the writing time that remained once the page was requested, followed by how long writing took before it was requested), the refresh that showed the page in black and white, its grays, and rewriting the old-image plane, if the panel rewrote it.

The viewer also logs:

- for a page that a button requested, how long after the press its refresh began and the page was on the panel in black and white, as the viewer saw it, which can be a turn of the loop after the panel finished; for a page that a tour requested, the same, from when the tour requested it;
- for a book, what it is;
- for a picture, what happened to it, logged with the page it is on, and for a page's pictures made ahead, how long making them took before the page was requested;
- for a saved place, how long saving took.

The drawer logs a line for each drop cap beside a page's lines when it fills the capital, with how long filling took.
It logs this line as it draws the page, so for a page drawn ahead, the line comes before the page is requested, whether the viewer then shows the page or abandons it.
The trace records the same two times for a press as the spans `press_to_refresh` and `press_to_shown`, and for a tour's request as `asked_to_refresh` and `asked_to_shown`.

At trace level 3, [the work within a turn](viewer-work-timing.md) also appears on the timeline.

This run is from the desktop as an X4 (`BN_DEVICE=x4`), with two books from `corpus/` on a card with no saved place and no cached picture, each EPUB with its bundle made and every chapter imported, and the image of the `noto` preset.
It shows the first book's first page, once the book is chosen in the library, the first page of the next chapter, the page after that, that page again in the next size, and the second book:

```
book: 1-pg11-images-3.epub: 15 chapters, its body serif; laid out in the serif at 30 px
book: the viewer reads its pictures from /books/1-pg11-images-3.epub
book: picture 1 of 1, 464x640: made from a JPEG, 4:2:0, read at 800x1104 in 12 ms: reading 3 ms, scaling 1 ms, dithering 4 ms, caching 1 ms
book: 1 picture on the page, ready in 12 ms
book: chapter 1 at 0+0, 1 line, 31 glyphs: opened 0 ms, paged 0 ms, drawn 0 ms
book: the panel: planes 1 ms, half refresh 1583 ms, gray planes 2 ms, gray pass 221 ms, old plane 1 ms
book: from the press, 24 ms to the refresh and 1607 ms to the page
book: 4 faces held, 650 KB of the image; 896 KB mapped; 0 runs in their block's own face with every number in use, 0 with no room to hold their face
book: chapter 1: 1 page, counted in 0 ms
book: its place is saved, chapter 1 at 0+0, in 0 ms
book: its settings are saved, in 0 ms
book: chapter 2 at 0+0, 12 lines, 251 glyphs: opened 0 ms, paged 0 ms (laid out ahead in 0 ms), drawn 0 ms (drawn ahead in 0 ms)
book: the panel: planes 0 ms (written ahead in 0 ms), fast refresh 424 ms, gray planes 0 ms, gray pass 218 ms, old plane 0 ms
book: from the press, 4 ms to the refresh and 428 ms to the page
book: 7 faces held, 1458 KB of the image; 1920 KB mapped; 0 runs in their block's own face with every number in use, 0 with no room to hold their face
book: chapter 2: 7 pages, counted in 0 ms
book: its place is saved, chapter 2 at 0+0, in 0 ms
book: chapter 2 at 1+204, 14 lines, 287 glyphs: opened 0 ms, paged 0 ms (laid out ahead in 0 ms), drawn 0 ms (drawn ahead in 0 ms)
book: the panel: planes 0 ms (written ahead in 0 ms), fast refresh 425 ms, gray planes 0 ms, gray pass 211 ms, old plane 1 ms
book: from the press, 6 ms to the refresh and 430 ms to the page
book: 9 faces held, 2051 KB of the image; 2624 KB mapped; 0 runs in their block's own face with every number in use, 0 with no room to hold their face
book: its place is saved, chapter 2 at 1+204, in 0 ms
book: menu: Menu, 4 items, the mark on 1
...
book: laid out in the serif at 34 px
...
```

The viewer laid out, drew, and wrote the next chapter's first page ahead while the book's first page was shown, and that page's lines report it: once Down came, the panel only had to refresh it, with the fast refresh of a page turn.
The page after it came in the same way.

The next run, with nothing pressed, reads the settings and opens the book that was open, the second, where it was left, in the size chosen in the menu ([The reader's settings](settings.md)):

```
book: its settings are read: 34 px at 217 ppi, the serif, ragged; asleep, the cover
book: 2-jane-austen_pride-and-prejudice.epub: 65 chapters, its body serif; laid out in the serif at 34 px
book: where it was left: chapter 1 at 0+0
book: chapter 1: restored 1 page
book: picture 4 of 5, 461x145: from the cache
book: 1 picture on the page, ready in 0 ms
book: chapter 1 at 0+0, 1 line, 31 glyphs: opened 0 ms, paged 0 ms, drawn 0 ms
book: the panel: planes 3 ms, full refresh 3587 ms, gray planes 0 ms, gray pass 216 ms, old plane 0 ms
book: 4 faces held, 742 KB of the image; 1024 KB mapped; 0 runs in their block's own face with every number in use, 0 with no room to hold their face
```

(In a build with the sanitizers, the refreshes are the simulated panel's, and the other times are no measure of a device.)
A place is a block of the chapter and a count of characters into it, in the form that [`bn-pages`](pages.md) uses, so `bn-pages` can print a page shown here.
The first page of each book is a picture that stands by itself: Alice's cover, an 800 by 1104 JPEG scaled to the page's width, and Pride and Prejudice's title, a 1400 by 440 PNG scaled to a third of that.
The viewer makes each picture from its EPUB the first time and shows it from the cache after that, as a third run that goes back to the first book's cover shows:

```
book: picture 1 of 1, 464x640: from the cache
book: 1 picture on the page, ready in 6 ms
book: chapter 1 at 0+0, 1 line, 0 glyphs: opened 0 ms, paged 0 ms, drawn 0 ms
book: the panel: planes 17 ms, half refresh 1591 ms, gray planes 26 ms, gray pass 226 ms, old plane 17 ms
book: from the press, 43 ms to the refresh and 1629 ms to the page
```

Writing the planes of a page with a picture box takes longer, because the page's bands are windows, and the glyph panel reads the picture's rows from the cache as the panel writes the planes.

With `-DBN_BOOK_TOUR=ON` as well (`BN_BOOK_TOUR` on the desktop), the viewer pages through the books by itself, so that it can be timed with nobody at the buttons ([The tour of the books](book-tour.md)).
The viewer times each page except the first page of all from when the tour requested it, as it times a page that a button requests from the press, so the tour's log reports how long after the tour's request each page's refresh began.
This run is on an X4, with a firmware that prepares no chapter's first page ahead and shows it with a half refresh, with the image of the `noto` preset in its partition, and with the books on its card made into bundles in the viewer's folder by the [import check](import-check.md), Alice among them as `pg11-images-3.epub`, with its cover in the cache from an earlier run.
The log below runs as far as the first page that the viewer showed with a fast refresh, and the viewer logged the rest of the pages in lines of the same form:

```
book: pg11-images-3.epub: 15 chapters, its body serif; laid out in the serif at 30 px
book: picture 1 of 1, 464x640: from the cache
book: 1 picture on the page, ready in 12 ms
book: chapter 1 at 0+0, 1 line, 0 glyphs: opened 19 ms, paged 2 ms, drawn 0 ms
book: the panel: planes 280 ms, half refresh 1565 ms, gray planes 296 ms, gray pass 202 ms, old plane 246 ms
book: from the tour's request, 331 ms to the refresh and 1896 ms to the page
...
book: chapter 2 at 0+0, 14 lines, 264 glyphs: opened 8 ms, paged 18 ms, drawn 12 ms
book: the panel: planes 68 ms, half refresh 1565 ms, gray planes 77 ms, gray pass 202 ms, old plane 52 ms
book: from the tour's request, 109 ms to the refresh and 1674 ms to the page
...
book: chapter 2 at 1+256, 16 lines, 273 glyphs: opened 0 ms, paged 0 ms (laid out ahead in 22 ms), drawn 0 ms (drawn ahead in 13 ms)
book: the panel: planes 0 ms (written ahead in 38 ms), fast refresh 503 ms, gray planes 75 ms, gray pass 202 ms, old plane 51 ms
book: from the tour's request, 0 ms to the refresh and 503 ms to the page
...
```

The pages are the ones the desktop shows for the same bundle, and so are the refreshes, except the first: on the desktop that page is the first page of all, which the viewer shows with the refresh for a start.
Over the tour's 16 pages of Alice and of Pride and Prejudice, the work took these times:

- Once a page was requested, opening a chapter, choosing a page, and placing its glyphs took 0 to 71 ms together, and no time for the seven pages turned forward in a chapter, which the viewer had laid out, drawn, and written ahead.
- Once a page was requested, the panel took 37 to 86 ms to write a page of text into its planes; writing one ahead took 28 to 46 ms.
- For a page of text, the panel took 58 to 89 ms for the marks of its grays, and 34 to 64 ms for the old-image plane after them.

Over the whole tour of 280 pages, the viewer had written ahead each of the 111 pages turned forward in a chapter.
The refresh of each of those pages began within 3 ms of the tour's request, and the page was on the panel in black and white 503 to 506 ms later.
The viewer showed 55 pages up with a fast refresh, and had laid out 53 of them ahead; it left the other two to the request because more than eight faces were held.
The refresh of a page up began 46 to 171 ms after the request, with a median of 69.
A page with a picture box takes longer, because the glyph panel reads the picture's rows from the cache for each write.
Writing the planes of Alice's cover, a picture across the page, took 280 ms, and each of the other two writes, the marks of its grays and the old-image plane, took about as long again.
The rest is the panel's own time.
A fast refresh, which shows a page of the same chapter as the page before, took 503 ms.
That is longer than the panel's 417 ms because the drive voltages, which switch off after each page, come on again.
A half refresh, which showed the first page of each chapter, took 1.57 seconds, and a gray pass took 0.2 seconds.
When the finder fills a page up anew, it lays the page out twice, up from its end to find where it begins and then down from there, so the pager can take twice as long for it as for a page down.
The finder lays out a page up that was shown before only once, the way it was shown.
Every page up on the tour was one that the viewer had shown before, and once the tour requested it, the pager took 0 to 21 ms for it.

With somebody at the buttons, on an X4, the viewer had laid out, drawn, and written ahead each page that the reader turned forward in a chapter while the panel was at rest.
Where the viewer had finished writing the page ahead, its refresh began 5 to 7 ms after the press (10 presses), and the page was on the panel in black and white 509 or 510 ms after the press.
Where the press came before the viewer had finished writing the page ahead, the refresh began 58 and 81 ms after the press (2 presses).
For a page up with the panel at rest, the viewer had laid out the page ahead, and its refresh began 74 to 92 ms after the press (10 presses), with the page on the panel 577 to 596 ms after the press.
Up pressed just after a page was shown, before the viewer had laid out the page before, began its refresh 191 ms after the press.
A press that came while a page was still pending waited for that page's refresh and its old-image plane, and its refresh began up to 0.81 seconds after the press (1.12 seconds behind a half refresh).
The first page of another chapter or book, not prepared ahead and shown with a half refresh, was on the panel 1.65 to 2.32 seconds after the press.
Seven presses of Down and eight of Up within 7.5 seconds ended on the page before the one where they began, so the viewer handled every press.

This run shows drop caps on the same X4, in a book written for the purpose whose paragraphs float their first letters at five times and at three times their text size.
Its EPUB is `capitals.epub`, with the others on the card, and the viewer made its bundle from it:

```
book: capitals.epub: 1 chapter, its body undetermined; laid out in the serif at 30 px
...
book: a drop cap beside 3 lines, 92 pixels across at 144 to the em: filled in 9723 us
book: chapter 1 at 0+0, 18 lines, 434 glyphs: opened 49 ms, paged 22 ms, drawn 21 ms
book: the panel: planes 81 ms, half refresh 1565 ms, gray planes 91 ms, gray pass 202 ms, old plane 66 ms
...
book: a drop cap beside 2 lines, 91 pixels across at 87 to the em: filled in 6083 us
book: chapter 1 at 0+539, 18 lines, 416 glyphs: opened 0 ms, paged 0 ms (laid out ahead in 40 ms), drawn 0 ms (drawn ahead in 18 ms)
book: the panel: planes 0 ms (written ahead in 46 ms), fast refresh 503 ms, gray planes 89 ms, gray pass 202 ms, old plane 63 ms
...
```

Filling a capital beside three lines of text at 30 pixels took 9.7 ms, and filling one beside two lines took 2.0 to 6.1 ms.
The drawer drew a page with a drop cap in 14 to 21 ms, where a similar page without one took 11 to 12 ms.
The pages are the ones the desktop shows for the same bundle.

## Clearing the cache for a cold tour

With `-DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=ON`, the firmware accepts a cache request over USB before it opens the first book.
Use the Python environment from ESP-IDF or install `pyserial`.
Wait for the tour to finish and close the program recording the serial port.
Choose one of these commands, replacing `COM3` with the reader's port.

```sh
python tools/clear-tour-cache.py COM3 --book 01a.epub
python tools/clear-tour-cache.py COM3 --all
```

The first command takes the exact filename of one visible EPUB in `/books`, including its extension and case.
The second visits every visible EPUB at the top of that folder.
Each command removes the matching bundles, saved contents locations, page counts for every layout, and [files of pictures](picture-cache.md).
The EPUBs, saved reading positions, settings, and unrelated files stay in place.

The tool resets the reader, waits for the tour firmware to identify itself, and asks it to clear the selected cache.
A successful request prints `Cache cleared` and leaves the reader idle.
Start a new capture with [bn-trace](diagnostics.md) to reset the reader and record the cold run.
Reset again without clearing to measure a warm run.
If the command fails, some files may already have been cleared.
Check the card and repeat the command before recording.

Only a USB reset of tour firmware opens the one-second command window.
The wait is part of elapsed time from boot, before the viewer starts.
The clearing work runs in a separate boot and does not enter the measured trace.

## Its limits

- **The first page of the next chapter**: every device but the X4 shows it with a half refresh, although the viewer prepares it ahead.
  A half refresh takes about three times as long as a fast one on an X4 ([How it works a turn at a time](#how-it-works-a-turn-at-a-time)).
  A fast refresh leaves more of the page before behind, most visibly in the empty space above a chapter's heading.
- **A long chapter imported ahead without PSRAM** can take longer to import than the reader pauses between presses.
  A press that needs the importer's memory abandons the import unless it reaches the chapter being imported.
  The viewer may have to import the chapter when the reader reaches it.
- **The lines above and below a page**:
  - A first visit, a jump between retained starts, or a quick turn during a save can leave the first footer blank.
    The number appears the next time the viewer draws that page with a known number.
  - The viewer keeps the current document's count and can restore other completed counts from the card.
    It uses one temporary count at a time for a [section spanning several documents](section-pages.md), or for a gap at a section boundary.
    A section that needs a document still to be imported has no number until the viewer can count it.
    A failed save leaves the current count usable in memory.
  - Counting costs as much of the processor as laying out every page of the chapter going down ([Timing pages on a device](pages-check.md)).
    On the desktop, in a build with the sanitizers, counting a chapter of 393 pages, of a book in `corpus/` in the image of the `noto` preset, took 622 ms.
    Up pressed during a count lays out the page before after the press.
    So does Up after a count of a chapter that uses more than eight faces, since the count holds them all.
  - A chapter of more than 15,360 pages shows no number, and neither does a chapter where a page begins past its 262,144th block.
    A card read failure during the initial count leaves the chapter without numbers until the viewer counts it again.
    If a read fails while the viewer fills a gap, it keeps the total and the numbers it already knows.
  - A chapter that uses more faces than the fonts image holds at once shows no number: more than sixteen, or fewer at large sizes on a device, where they fill its room for mapping the image ([Fonts on a device](fonts.md#fonts-on-a-device)).
- **Memory**: the viewer occupies about 30 KB on the device, with the desk that it draws at, which is about 2.5 KB of that ([Screens](screens.md)).
  Most of that is the three page buffers through which it reads a bundle's file, its records, and a chapter: the first two are the shelf's ([The book shelf](book-shelf.md)) and the third is the finder's.
  About 1.2 KB is the file through which the shelf reads and saves a book's place, about 1.4 KB the settings file and the settings last saved, about 0.8 KB holds the pages shown that the viewer keeps for going back, and about 0.8 KB holds the presses that wait and the route of pages that the viewer skipped.
  About 1.5 KB holds what the [lines above and below a page](page-chrome.md) show.
  4 KB holds where each page of the chapter shown begins, for the pages' numbers, and about 0.6 KB holds the index of the contents for the menu ([The contents in the book's menu](menu-contents.md)).
  `SectionPages` keeps the contributions of up to 128 documents, in about 0.4 KB.
  Its [temporary allocations](section-pages.md#when-the-number-is-available) depend on the section's boundaries.
  On the X4 and X3, the switcher reserves about 172 KB for the [reader workspace](import-memory.md#reader-workspace) at startup, which occupies 178,432 bytes of heap.
  It keeps all three blocks while reading text, showing pictures, and browsing the library.
  While reading, the [finder](page-finder.md) uses about 24 KB for layout and the [drawer](page-drawer.md) uses 12 KB for its painter.
  [Page pictures](page-pictures.md) use about 4.5 KB to read pictures and about 106 KB more to make them on the X4.
  The shelf can use about 8 KB to check a book's EPUB at the same time.
  These buffers all fit in the reservation.
  Outside it, the X4 uses about 40 KB for the glyph list and a band, 16 KB for drop caps, markers, and small pictures among the words, and about 2.2 KB for the page's picture records plus a row as wide as the page.
  The [device reader](render-check.md#page-pictures-across-four-sizes-on-x4) reserves the last 12 KiB of that 16 KiB for runtime glyphs, leaving 4 KiB for drop caps, markers, and small inline pictures.
  [Large glyph pictures](render-check.md#large-glyph-pictures-on-x4) and [extra handles](render-check.md#pages-with-many-distinct-glyphs) can also use spare bytes at the end of the panel’s placement list until the page clears.
  The panel releases the glyph references before the viewer returns this allocation.
  The [larger font budgets](render-check.md#font-memory-budgets) on devices with PSRAM give the reader its own cache and leave the viewer all 16 KiB.
  Each built-in hyphenation table also needs about 0.5 KB for its hyphenator.

  The application calls `GiveUpMemoryToImport()` on a device without PSRAM.
  Once the panel stops reading the page, the viewer releases the finder, painter, and picture buffers so the [importer](book-importer.md) can use the same blocks.
  It keeps the glyph list, band, and 16 KB of the page's own pictures so it can draw a note.
  If the panel is busy or the importer does not fit, a foreground import shows a preparation note, waits for its refresh to begin, releases those remaining buffers, and tries again.
  An import ahead keeps the panel buffers and stops if the importer does not fit beside them.
  The viewer restores the page buffers after the importer finishes or the reader cancels it.

  If the reservation fails or leaves too little memory to start, the viewer releases the reservation and allocates individual buffers on the heap.
  In that case the shelf allocates its check only while checking the EPUB, and the viewer allocates the picture buffers on demand.
  With PSRAM the viewer uses separate allocations and first tries to keep its page buffers during an import.
  If the importer still cannot fit after the retry, the viewer shows a note that there is not enough memory.
- **Flash**: about 61 KB of the viewer's own code, as compiled for the device, of which the functions of the import ahead are about 4 KB; and besides that:
  - about 25 KB for its menu's lists and pages ([The book viewer's menu](book-menu.md));
  - about 4 KB for the device's settings in that menu ([The device's settings in a menu](settings.md#the-devices-settings-in-a-menu));
  - about 12 KB for its books and where each was left, including about 1 KB for the file of a book's place ([The book shelf](book-shelf.md));
  - about 6 KB for importing chapters and making bundles ([The shelf importer](shelf-importer.md));
  - about 8 KB for finding its pages ([The page finder](page-finder.md));
  - about 1 KB for reading the entries of the contents ([The index of the contents](contents-index.md));
  - about 7 KB for drawing its pages, plus the code that fills a drop cap ([The page drawer](page-drawer.md));
  - about 13 KB for the menu, its drawing, its controls, the text of a screen, and the actions ([Actions and menus](menus.md), [The text of a screen](screen-text.md));
  - about 6 KB for the screen that the device shows while it sleeps ([The sleep drawer](sleep-drawer.md));
  - about 6 KB for the glyph panel;
  - about 9 KB for a page's pictures, including the picture maker, the picture readers, the scaler, and the ditherer that it combines, and the ZIP entry reader.

  The X4 firmware built with the viewer is about 1,090 KiB.
- **What a book can do to it**: make it show the book wrongly, and nothing worse.
  A chapter that the importer refused or cut short has a note on the panel that states this (above).
  The viewer logs a chapter that it cannot open or lay out, and skips it.
  If it cannot read a chapter again for drawing, it treats the page as one that the card failed to read (above).
  It leaves out the glyphs of a page beyond what the list holds, and the page's log line reports it.

## Tests

The unit tests pass the viewer images and bundles written for them, on a simulated panel.
They are in `tests/unit/reader/`, a file for each area, and share the viewer and the books of `tests/support/viewer_fixture.h`, and the faces of `tests/support/desk_fixture.h`:

- `book_viewer_test.cpp`: turning pages, notes, books and chapters, the size and the typeface, and a tour;
- `book_viewer_page_chrome_test.cpp` and `book_viewer_page_numbers_test.cpp` cover the lines above and below a page and counting a chapter's pages;
- `book_viewer_text_test.cpp`: placing a page's text, with its markers, rules, and underlines;
- `book_viewer_pictures_test.cpp`: pictures and drop caps;
- `book_viewer_presses_test.cpp`: presses, touches, and the menu;
- `book_viewer_contents_test.cpp`: the table of contents in the menu, and the pages that its entries lead to;
- `book_viewer_footnotes_test.cpp` checks which references appear, where notes end, and how the viewer returns from nested notes.
- `book_viewer_places_test.cpp`: the place where a book was left, and the pages shown before;
- `book_viewer_draw_ahead_test.cpp`: pages laid out, drawn, and written ahead;
- `book_viewer_import_test.cpp`: chapters imported at the press, and making bundles;
- `book_viewer_import_ahead_test.cpp`: chapters imported ahead;
- `book_viewer_body_class_test.cpp`: the body class of a book that the viewer is still importing;
- `book_viewer_failures_test.cpp`: a card or a panel that fails;
- `book_viewer_settings_test.cpp`: the settings, the light, its warmth, and the vibration;
- `book_viewer_sleep_test.cpp`: the screen for sleep.

Every one of them belongs to the suite `BookViewer`, so `--gtest_filter='BookViewer.*'` runs them all.

The tests of the suite `BookViewer` check:

- that each line's glyphs are where its block's margin, indent, and alignment and the line's top put them, at pen positions that the test works out;
- pages laid out with a margin of 24, of 8, and of none, and a margin limited to a quarter of the panel's narrower side;
- the lines above and below a page:
  - the centered titles, battery charge at the top right, and book percentage at the bottom right, all in the smaller size, and the space they take from the text;
  - the book percentage alone when the book lacks titles and the battery level is unknown;
  - 100% on the last page of a book whose last line ends before the chapter does;
  - a page written into the panel ahead of the last import: Down after that import shows the exact percentage;
  - the band for sleep over a page with the battery's charge, which leaves the charge out and keeps the book's title;
  - a title cut short with an ellipsis, and a title longer than the line reads;
  - which entry of the contents titles each page: with two entries at one id, an id that the chapter does not have, an entry placed at the chapter's start beside entries that the viewer could not place, a chapter with no entry of its own, and a chapter with more entries than the window holds, listed in the contents in the chapter's order and in reverse, read down to its end and back;
  - no extra refresh after counting or jumping, the next page drawn ahead with its number, and a page that begins inside a counted page numbered as the one that holds its last line, up to the chapter's last;
  - the counted pages, each with its own number, where Up enters a chapter counted before, after a change of size and back, where a book was left between counted pages, and where Up leaves the page of an entry of the contents;
  - the page after a change of size begins with the line that was at the top, where counting up to that line takes longer than the viewer waits;
  - numbering through a section that crosses document boundaries, including partial documents at both ends, headings within a page, and a continuation awaiting import;
  - the correct numbers on forward and backward turns, and either the correct number or a blank after rapid presses;
  - no extra layouts for numbering while turning forward through long paragraphs after the count;
  - recovery of page numbers without recounting a long chapter after a card read fails while the viewer fills a gap;
  - reuse of counts after restarts, chapter and size changes, and recovery from interrupted lookups and contradictory records;
  - no count of a chapter that uses more faces than the image holds at once, though Down shows each of its pages with all of that page's faces held;
  - that a long count pauses for the device to sleep and resumes on the next page;
- the count of a chapter's pages: a page's number from where the counted pages begin, no number before the count is done or for another chapter, and no count for a page that does not move on, for more pages than it counts, or for a page that begins too far into the chapter to keep;
- in chapters of 1 to 15,360 pages, exact numbers for the next page and those just before it, wherever they begin and end, at most two stretches of work after a jump, and no second layout when Down supplies the next start;
- that a list item whose marker would pass the panel's edge moves in so that its marker begins at the edge, at either margin;
- that the marker of an item with a drop cap stands a space outside the capital, whatever the item's indent, at either margin;
- that the markers of outer items stand on the item's first line, each outside its own item and the marker inside it;
- that each run is in the face that its style specifies;
- a page that begins part of the way down a block;
- paging forward and back across chapters and over documents with nothing to show;
- cycling through the chapters, the sizes, the typefaces, and the books;
- that a refused chapter shows as its note, and a chapter that was cut short as its pages and then its note; each note's words for its reason; that the reader can page to each note and past it in either direction; that the note is shown again when the menu is closed on it and after a change of size; that its words are on lines between the margins; and that no place is saved on it;
- that repeated visits to a menu and a footnote restore every pixel of the original page with drawing ahead enabled;
- that a page of the chapter is shown with a fast refresh, and the first page of another chapter or book normally with a half refresh;
- that with fast chapters, a page turned into another chapter is shown with a fast refresh, and a chapter chosen in the menu, a page after a note, and a page after an import's notice with a half refresh;
- that the X4 can switch books directly from the library with a fast refresh and still clears the screen for a refusal or the next chapter;
- the times from a press, and none on a tour;
- a page that the viewer abandons for a request that arrives meanwhile, and shows again when that request leads nowhere;
- faces released and held again;
- a card that stops reading;
- a tour, also past a book that the viewer cannot open, and where the card fails to read a page.

The tests of chapters that have not been imported yet use bundles that the book importer makes from EPUBs that the tests write.
They check that:

- the viewer imports each chapter when the reader reaches it, and only once;
- the viewer imports a chapter into the bundle that the shelf has open, reading nothing of the bundle's first page and no more of the EPUB than an importer that does not compute the checksum of its directory;
- where the card failed a read of the shelf's check of the EPUB, the importer checks the EPUB itself, and imports no chapter from an EPUB of the same length that the bundle was not made from;
- where something else has the bundle open, so that the shelf cannot open it for update, the chapter's note states that it cannot be opened, and the viewer imports the chapter when the reader next reaches it;
- with the card failing each write to the bundle of a chapter's import in turn, in its segment or in its commit, the viewer shows the chapter's note, reads the bundle again, shows the page before, and imports the chapter when the reader next reaches it;
- the viewer imports the chapter that holds the saved place first, and opens the book at that place;
- a chapter whose EPUB is not on the card shows a note, the reader can page past it, and the viewer tries the import again when the reader returns to the chapter;
- with the card failing each read of paging on into a chapter that is not imported, in turn, the bundle never records the chapter as refused or cut short, and the viewer shows the chapter where the importer began it again;
- with the card failing two reads in a row, a failure during the chapter's import shows the note that the device could not read the EPUB, the bundle records the chapter as not imported, and opening and closing the menu imports and shows the chapter;
- told to give up its memory to import, as the application tells it on a device without PSRAM, the viewer frees its pages' memory for each chapter and keeps the panel's, shows no note for a quick import and the note once a slow one has lasted a second, allocates the memory again afterward, and lays out and draws pages as usual;
- where the importer does not fit beside the panel's memory, the viewer shows the note at once, then frees all the memory it can, and shows the note that there is not enough memory where the importer does not fit even then;
- the viewer shows the note that it is preparing a chapter once the import has lasted a second;
- a press in the other direction cancels a chapter's import, and the viewer draws the current page again; sleep also cancels the import, and the band then goes over the page shown, whether the panel shows that page, the import's note, or the menu;
- a press in the other direction after a chapter's import abandons the chapter's first page, and the viewer shows the current page again in place of the note, with a log line that reports only what showing it again took;
- the band goes over the page shown, with its pictures, after the viewer has drawn the page after ahead or abandoned another page, and the viewer does not draw the page again where it has drawn nothing since;
- where a slow import ends in a chapter with nothing to show, the viewer shows the page before again in place of the import's note: where no chapter follows, and where a press cancels the import of the next one;
- when the card fails after an import that showed its note, the viewer shows a note in place of it.

The tests of chapters imported ahead turn the import ahead on, which the other tests turn off (`ImportAhead()`), and check that:

- the viewer imports nothing ahead, and has no work waiting, until the page has rested for two seconds; going as far as the next chapter, it then imports the chapter that Down reaches, and only that one, with the importer beside its memory, Down shows that chapter's first page with no import at the press, and from a book's last chapter the viewer imports nothing ahead;
- going through the rest of the book from a chapter in its middle, the viewer imports the chapters after it and then those before it, nearest first, with the EPUB opened once, then has nothing more to do, and Down and Up reach those chapters with no import at the press;
- without PSRAM, Down while the importer has written part of the chapter into the bundle shows the page written ahead, the import continues at the next rest, and the pages and the panel after each press, through the chapter imported ahead and back, are the same as with no import ahead;
- without PSRAM, Down shows the small pictures among the words on a page kept during import and logs their status and preparation time once;
- without PSRAM, after that Down, the viewer frees the importer and allocates its pages' memory again before the next chapter, imports that chapter with its pages' memory freed again, and then shows the next page laid out and drawn ahead when the layout stays the same;
- with the importer beside the viewer's memory, the presses that pause an import ahead that has written part of the chapter turn pages in the chapter shown, and the pages and the panel after each press, through the chapter imported ahead and back, are the same as with no import ahead;
- without PSRAM, where opening the chapter shown again after an import takes several turns, Down and Up each show a page laid out ahead;
- without PSRAM, after such an import, where the pages around the page shown need more faces than the finder keeps, Down shows the page drawn ahead with its header and footer in gray, and the next Down leaves nothing of the old page number on the panel;
- without PSRAM, Up abandons the import, commits nothing, and leaves only the bundle open, and the viewer begins the import again at the next rest;
- during an import of a later chapter, Down from a chapter's last page shows the next chapter's prepared first page;
- the viewer prepares the first page of a chapter that it has just imported ahead;
- after Down shows the prepared page, a second Down continues the import at the chapter boundary or releases the importer to lay out another page of the same chapter, and restarting opens the book at the page shown in either case;
- Down from a chapter's last page continues the import at the press, with the importer beside the viewer's memory and without PSRAM, and shows the chapter with a half refresh;
- a failure ahead shows nothing, the import at the press shows the chapter's note, and without the book's EPUB the viewer tries no other chapter ahead;
- where the card fails a read as the importer opens the EPUB ahead, the viewer imports the chapter after that one ahead, and that one at the press;
- where a write to the card fails during a chapter's import ahead, the viewer shows nothing, imports the next chapter ahead, does not try that chapter ahead again, and imports it at the press;
- where a commit ahead fails, a press waits until the shelf has opened the bundle again, the viewer imports the chapter at that press, and it imports the next chapter ahead at the next rest;
- after an import ahead fails because the book is too large for the importer's memory, the viewer tries no other chapter ahead;
- sleep during a chapter abandons the import and leaves only the bundle open;
- sleep between chapters releases the importer, preserves the committed chapter, and leaves the next chapter untouched;
- the viewer is idle while a page rests before an import ahead, is not idle while it imports ahead, and is idle again once every chapter is imported, with the importer beside its memory and without PSRAM ([Light sleep while reading](power.md#light-sleep-while-reading));
- with the importer beside the viewer's memory, opening the library abandons a paused import ahead, and the first book's bundle counts nothing that the importer wrote;
- with the importer beside the viewer's memory, a press that reaches another chapter that has not been imported abandons the import ahead and imports that chapter at the press, and the viewer imports the abandoned chapter ahead again from its start at the next rest;
- on a tour, the viewer imports the rest of the book before the tour's first page turn, with the EPUB opened once.

The body class tests use chapters with sans openings and a font image whose different letter widths change the line breaks.
They check the following behavior.

- The viewer uses the reader's face while it has too little text to identify the body class.
- A chapter imported at a press can settle the class for its own first page.
- An import ahead leaves the page on the panel alone, even when the viewer lends the importer its memory.
- A press immediately after the import can use the new class.
- Down and Up preserve the text at a page break inside a paragraph and adopt the new class at a block boundary.
- After Down adopts the new class, Up fills the previous page anew, and that page ends where the page on the panel begins.
- If a table row fits on one page in the new faces, the viewer retries a turn inside it in the original faces.
- A reversal keeps the displayed page and its layout, and changing the text size applies the new class immediately.
- The viewer reuses saved counts, fills gaps in a sparse count using the matching layout, and avoids recounting for intermediate classes during import.

The tests of pages up check that:

- each page back, and down again, is the page that was shown there on the way down, glyph for glyph, including where a page ended early to keep a block together, and the viewer logs the line that reports it;
- where no page was shown before a page and the chapter has no count, the finder fills the previous page upward, and the viewer shows that page again as it was;
- the page before a chapter's start is the last page of the previous chapter as it was shown;
- going back, the reader reaches the note after a chapter that was cut short, and then that chapter's last page as it was shown;
- the viewer forgets the pages shown when the size changes;
- the viewer shows as many earlier pages as it keeps, other than the one shown, as they were shown, however far the reader goes back.

The tests of pages laid out ahead check that:

- each page of a book whose lines end inside long words is the same, line for line and glyph for glyph, when laid out ahead as when laid out after its press;
- the finder lays out a page far down a long block ahead in turns of no more than 5 ms and a step.

The tests of pages drawn ahead check that:

- the panel's first command after Down starts the refresh;
- after pages turned down and up, chapters changed in either direction, and a size chosen in the menu, the panel shows the same pixels as with nothing drawn ahead;
- Down shows the same page, pixel for pixel, whether the viewer was laying out the page after, drawing it, making its picture, or writing it, or had finished;
- with the card failing a read while a page rests, the panel keeps that page, the next Down shows the page after it exactly as on a card that fails nothing, also where the card fails that press's first read, and a page whose drawing ahead failed is not reported as drawn ahead;
- when a second Down skips a page that the first Down claimed from the work ahead while the viewer was still drawing it, the log line of the page after it does not report `drawn ahead in`;
- Up while the panel writes the page after ahead stops that writing, and the viewer writes and shows the page before as it would with nothing written ahead;
- Down while the panel writes the page after ahead continues that writing: the panel writes each band of the page once, shows it with a fast refresh, and the page's log line reports `written ahead in`;
- the viewer writes every page turned ahead, the fifteenth, which it shows with a half refresh, included, and after each press the panel shows the same pixels as with nothing drawn ahead;
- the viewer logs a page's pictures when it uses the page, before the page's own line, and not when it abandons the page;
- pages turned through chapters that the viewer imports as the reader reaches them, freeing all the memory it can for each import, match the pages with nothing drawn ahead;
- a tour requests each page once the viewer has drawn the page after ahead;
- the viewer lays out the page before ahead once it has drawn and written the page after, and Up uses that page, whether it is the page as it was shown or the page filled up, and the page's log line reports `laid out ahead in`;
- the viewer does not lay out ahead the last page of the chapter before;
- on a chapter's last page, the viewer prepares the first page of the next chapter, and Down only starts its refresh;
- pages turned across chapters in either direction, with page numbers and titles, show the same pixels whether each press waits for the work ahead or not, at whatever stage of the search the press comes, and where the card fails any read of the work ahead;
- on a chapter's last page, the viewer lays out the page before ahead only where the page after is a note, or there is none;
- after pages turned down and up, chapters changed in either direction, and a size chosen in the menu, the panel shows the same pixels with the page before laid out ahead as with nothing laid out ahead;
- Up shows the same page, pixel for pixel, whether the viewer had not begun the page before, was laying it out, or had laid it out;
- the viewer does not lay out the page before ahead where that would release the faces it drew the page after in.

The tests of presses while a page is pending check that:

- Down while the viewer is still looking for a page skips that page, and the viewer never makes its picture;
- Up while the viewer draws a page, or while the panel writes its rows, abandons the page, and the page shown stays without a refresh;
- when a press in the other direction abandons the page that follows a chapter's import, with the import's note on the panel, the viewer shows the current page again;
- when it abandons the note that such an import ends in, and the current page is a note too, the viewer shows the current note again with its own words, and logs its own reason, also where the shelf could not open the bundle again;
- Right while a page is pending goes to the chapter after that page, and waits until the viewer has laid out that page;
- Down three times during a refresh shows only the third page on, and Down and Up during a refresh show nothing new;
- Down, Down, and Up during a refresh show the page after the one shown, and Up, Up, and Down the page before, as it was shown;
- the viewer drops a press that arrives while 16 wait, and shows the pending page once it has skipped 15 pages;
- with a full route while a book opens, Down past the last page shows that page and then the end of the book, and saves the page's place;
- with a full route from a page already shown, Up after Down shows and saves the last page skipped;
- Up while the viewer imports a chapter that it reached by skipping a page abandons the import and shows the skipped page;
- the menu handles each press made before it is on the panel, in order, and the viewer shows the menu once after them; a press after the one that closes the menu turns the page;
- a press made while the panel shows the menu leaves the viewer no work until the panel is at rest, and is then work for the next turn;
- the menu, requested while a book's first page is pending, opens once that page is shown;
- the viewer handles Up, Right, and Left pressed while it has laid out part of the page after the one shown, and Left pressed while it opens the next chapter or lays out its first page, and turns pages as usual afterward.

The tests of the end of the book check that:

- Down on the last page, Right in the last chapter, and Down on the note of a last chapter that cannot be shown each show it, with one refresh and no read of the card before it, and a press before the first page shows nothing;
- each press, tap, and swipe that goes back returns to the same page, pixel for pixel, and Books opens the library, which names the part of the book shown, and from which Back returns to the page;
- a tap made before the panel shows it chooses nothing;
- the menu opens from it and closes to the page, in the size chosen there;
- the place saved is the last page's, also across sleep and a restart;
- the last page comes back after the panel fails to show it and while the card fails;
- a tour goes past the end of a book without it;
- a press for the menu made while the viewer still searches for a page after the last opens the menu, and a request for sleep then puts the device to sleep without it.

The tests of the menu check that:

- the reader can open each of its lists and pages and choose sizes, typefaces, alignments, and books in them, and the viewer lays out the page again with each choice;
- where the image has one typeface and one size, the Text page has no other to choose;
- choices made on the Text page while the panel refreshes are laid out once, when the page is drawn again, and none is lost when the reader leaves the menu or the device goes to sleep before that;
- the Text page's sample is laid out as a page is, with its lines justified where the reader chose that, and the pages turn as before once it has been;
- choosing an entry of the contents, with a button or a touch, shows the first page of its chapter or the page about its id, in the size chosen in the same menu, from which pages turn as usual, and the viewer saves the place;
- the Contents list opens at the entry that titles the page shown, also with the page after drawn ahead, and at the one nearest to the start of the page's chapter where the viewer draws no lines around its pages, and a book without a table of contents has no Contents in the menu;
- an entry that leads to no document shows the first page of an entry under it, or leaves the menu on the list where there is none;
- the viewer reads the table of contents while the panel shows the menu, the presses made before it has read a long one wait for it, and each press made while a chosen entry's page is pending counts;
- choosing an entry whose chapter has not been imported imports that chapter and no other, and shows the page about its id;
- of two entries that point to ids in one chapter, each shows the page at its own saved location;
- where a chosen entry's chapter and every chapter after it have nothing to show, the viewer shows the page shown before the menu again, at the size chosen in the menu, also after presses that cancel each other out on the way, and after one that cancels a chapter's import;
- after the card failed a read, before the menu opened or as the reader moved through the Contents list, choosing an entry still goes to its page;
- when the card fails on the way to a chosen entry's page, the viewer shows a note, and closing the menu on it opens the book where it was left;
- when the panel fails to show a chosen entry's page, the next press shows that page;
- a tap turns the page, including a tap in the middle, and the menu opened by a swipe has Back;
- a finger that slides down from the top edge of a page opens the menu once it has slid far enough, before it lifts, and its further moves and its lift do nothing more;
- a finger on the top edge that lifts before it swipes, or slides further across than down, acts by where it landed once it lifts, and one whose lift never came acts when the next finger lands;
- a second swipe that reaches the menu that the first opened does nothing, even one that begins where Back stands;
- the menu has Back before the first touch on a device without a row of buttons below the page, and never on a device with one;
- a touch in the menu chooses what it lands on; a touch made before the panel shows the list that the touch before it opened lands on that list; and Back goes up a list, and from the top closes the menu;
- a finger on the Text page's slider chooses the size where it lifts, and each touch on a typeface goes on to the next;
- the sample on the Text page is in the typeface that the reader chose, as the page is, in a book whose body is in a serif and in one whose body is in a sans;
- the menu, a chapter's note, the note that a chapter is being prepared, and the plain page, the cover's line, and the band for sleep are drawn in their own faces after a chapter that leaves the image holding every face it can;
- a device without a light has no Light in the menu; on one with a light, Light shows the light's position, its page opens at the light's position as it is, Up, Down, and Left step the light at once and draw the page again, and Back returns to the top list;
- a shortcut updates the light in the top list and on the brightness slider, and the next button press steps from the new level;
- a finger that slides along the light's slider sets the light at each move, and the viewer logs and draws the page only once the finger lifts; a touch on Light in the menu opens the page, with Back for a touch screen;
- the settings keep the light's position the reader set, a new start sets the light to it, and a start on a device without a light still keeps it;
- on a light of two colors, the page has Warmth under Brightness, a button sets the warmth and leaves the brightness alone, the settings keep it, a new start sets it, and a start on a device whose light has one color still keeps it;
- the settings keep the vibration the reader chose, a new start turns the vibration on or off as kept, and a start on a device without a motor still keeps it;
- Back on a page, a held button, and a released button request nothing.

The tests of notes in place of a page check that:

- a file named as an EPUB that is not a ZIP file, and a book with nothing in it, each show a note that names the book and states that it cannot be opened, with the reason;
- the switcher yields after 16 entries including skipped files, or earlier when a read uses the time budget;
- a menu press during a listing waits for the complete list, and sleep cancels a listing without opening a book;
- the library reports a missing card, an empty folder, or a failed folder read and retries on Confirm or a tap.
- a card taken out while the menu is open, so that the page cannot be laid out again, and then put back, has its book opened where it was left when the menu closes on the note.

The tests of books that have no bundle the viewer can use check that:

- the viewer makes a bundle for an EPUB that has none when it opens the book, imports its first chapter, records in the bundle what made it and when the card records that the EPUB was written, and at the next start opens the book where it was left without rebuilding the bundle;
- the viewer rebuilds a bundle of another version from its EPUB, and opens the book where it was left, even though the card records a different time for the EPUB than the bundle did;
- the viewer rebuilds the bundle when its EPUB has changed;
- the viewer rebuilds a bundle made under other import rules, logs why, and opens the book where it was left;
- if the EPUB reappears after the viewer opens a bundle made under other rules, the viewer keeps its chapters readable and adds none until the reader reopens the book from the library;
- the viewer rebuilds a bundle in which one bit has changed of what the spine table records about a chapter's file, and imports that chapter whole;
- an EPUB that is not a ZIP file shows a note and leaves no bundle behind, the buttons do nothing on the note, and closing the menu on it tries again;
- a book whose package needs more memory than the importer has shows the note that the book is too large for the device, both when the viewer makes its bundle and when it imports a chapter of a bundle made elsewhere;
- a bundle of another version whose EPUB has been removed since the viewer listed the books shows a note and stays unchanged, and the viewer makes it from the EPUB once the EPUB is back;
- the viewer shows the note that it is preparing a book once making the bundle has lasted a second;
- with the card failing each read of the EPUB in turn as the viewer makes its bundle, the note states that the device could not read the EPUB, no part of the bundle stays on the card, and closing the menu on the note opens the book;
- sleep cancels making a bundle, and the viewer leaves no part of the bundle on the card;
- told to give up its memory to import, the viewer frees its pages' memory to make a bundle, and shows no note where making it takes less than a second.

The tests of where a book was left check that:

- the viewer saves the place half a second after its page is shown and not before, saves none for the pages turned through on the way, and saves it before the panel sleeps and before another book opens, once, and not on a tour;
- the viewer saves the place of the page shown while the menu stays open, and is then idle;
- the viewer saves the place of the page shown while it imports a chapter at a press, with the importer beside its memory and with its pages' memory freed, and the import then finishes; it saves no place while the importer commits a chapter;
- where the card rejects the place's write during such an import, the import fails, and the viewer imports the chapter once the menu has opened and closed;
- the viewer opens the book at the saved place at the next start, also where the place is part of the way down a block, and finds the place by where its page began in the book's source when the text rules have changed;
- the viewer opens the book from its start for a place of another EPUB, or of a chapter that the bundle does not have, and at the next chapter where the chapter the book was left in now has nothing;
- the viewer continues when the card fails to save the place, does not write it again while the page rests, saves it before it sleeps, and sleeps where the card stores nothing;
- when the card fails one read on the way to another chapter, the viewer shows that chapter and saves its place, and when the card fails two, the viewer keeps the page shown and its saved place;
- with the card failing the first read after each press, the panel shows each page exactly as on a card that fails nothing, and with the card failing to draw a page twice, the panel keeps the page before, and the next press shows the page whole;
- when the card fails to draw the first page of a book, the viewer shows a note;
- when the card fails while the viewer lays out the page again after a choice in the menu, the viewer shows a note, keeps the saved place, and opens the book there when the reader closes the menu on the note;
- with the card failing any one read while a book opens, the book opens where it was left or shows a note, and the saved place stays;
- with the card failing any two reads in a row, the saved place stays, and where the viewer opened the book at its start because it could not read the place, it saves a place only once the reader turns the page.

The tests of a panel that fails check that:

- when the panel fails to show the page after, the viewer saves no place for that page, and the next press, whatever its button, starts the panel again and shows the page with a full refresh, after which the buttons work as before;
- a press made while a refresh never ends starts the panel again as soon as the panel gives up, with no other press;
- a finger that landed on the top edge of the page while a refresh never ended starts the panel again when it lifts after the panel gave up, and turns no page more;
- when the panel fails while the menu is open after a choice of size, the next press shows the page laid out at that size, as closing the menu would, and not the menu;
- when the panel fails to show the Text page after the reader chose a size on it, that size is in force once the menu closes, the next press shows the page in it, and neither the menu nor sleep lays text out again later;
- a panel that does not start again stays down until a later press starts it;
- while the panel is down, the viewer saves the place of the page shown when it is due, and Power puts the viewer to sleep;
- when the panel fails to show the note that a chapter is being imported, the import continues, and the next press shows the chapter's page;
- a panel that does not start, a fonts image that is not valid, and one with no serif or sans stop the viewer at its start.

The tests of pictures use books whose pictures are PNG files in their EPUBs, and check that:

- a picture that stands by itself is shown pixel for pixel in its line, in the middle, at the right, and at the left as its block is aligned, with nothing beside it;
- a picture wider than the page is scaled to the page's width;
- the viewer makes a picture once and shows it from the cache after that;
- the viewer does not show a picture whose EPUB it cannot find, and the text after it is where it would be;
- the viewer makes the picture of a page that it abandoned for a press while it made the page's pictures, once the reader comes back to the page;
- each log line reports what happened;
- the viewer shows a page without a picture whose EPUB has been removed since the viewer listed the books.

`e2e.BookViewer` runs the desktop application on an image that `bn-font` makes of Courier Prime, over a bundle that `bn-bundle` writes, and presses its buttons.
The pages that the viewer logs as shown are the pages that `bn-pages` prints for the same bundle in the same image, each beginning where the one before ended there and with as many lines.
Those runs leave out the lines above and below each page (`BN_BOOK_CHROME=off`), so that a page's glyphs and ink are its text's alone.
One run shows the lines: its first page has as many lines as `bn-pages` puts on a page as high as the lines leave, and both right corners show ink within the margins.
The ink in each picture that the simulated panel saves, added up, is the ink that `bn-font info` reports for every character that `bn-pages` prints for that page, in the regular or the bold as its block is, plus a hyphen for each line that ends with one, and nothing else.
A heading stands in the middle, a justified paragraph reaches the right margin on every line but its last, and a paragraph with a margin and an indent begins where they put it.
On a simulated T5, taps on the right and in the middle both turn forward and a tap on the left after each turns back.
A drag down from the top opens a menu with seven items, including Light, Turn light on, and Sleep.
A tap on Back closes it.
Choosing Sleep on battery and waking the simulated T5 opens the book on the page shown before sleep.
Choosing an entry of the contents that points to an id in the first chapter, and then one that points to the third document, shows the pages that `bn-pages contents` prints for those entries.
Choosing the book again from the Books list opens it where it was left; the next run, with nothing pressed, opens it there; and after Down twice and Power at once, the run woken from sleep opens it at the page last shown before the sleep.
With nothing pressed after Down twice, on the battery, the application puts the device to sleep by itself, and the run that Power then starts opens the book at that page too; on USB power, the same run stays awake.
The test also writes a book of one picture, a PNG of the panel's four grays standing in the middle of its page, and its EPUB; `bn-bundle` makes and imports the book, and the test puts its EPUB in the books folder and the bundle where `bn-bundle card-path` says.
The viewer shows the picture at the page's top margin, which `BN_BOOK_MARGIN` makes 20 pixels, and in the middle across, with each pixel at the level it was and nothing else on the page, and logs that it made the picture; the next run shows it the same way from the cache, and logs that.
With that EPUB alone on a card, the viewer makes its bundle and imports its chapter, logs that, and shows the picture the same way, pixel for pixel; the next run opens the bundle the viewer made, rebuilds nothing, and shows the picture from the cache.
The run with the EPUB alone enables both import and picture jobs, with enough comments in the chapter for parsing to use the same worker as dithering.
The desktop rejects a `BN_BOOK_MARGIN` or a `BN_BOOK_SLEEP_MS` that is not a number.
