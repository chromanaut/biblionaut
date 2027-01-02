# The book viewer's menu

`reader::BookMenu` (`reader/book_menu.h`) is the menu that the [book viewer](book-viewer.md) shows over a book.
It defines the menu's lists, the text of each item, the action of each item, and a page of [controls](controls.md) for the book's text.
It also shows the [list at the end of a book](#the-end-of-a-book).

Four classes share the work:

- **The book viewer** decides when to show the menu, and passes it presses and touches.
  It implements `BookMenu::Owner`, through which the menu reads the current choices and applies new ones.
- **`BookMenu`** decides which items each list has and what each item shows, and translates an item or a slider position into a choice.
- **`DeviceMenu`** supplies the items for the device's settings: the sleep screen, the front light, the vibration, and Sleep.
  The settings beside the library use it too ([The device's settings in a menu](settings.md#the-devices-settings-in-a-menu)).
- **`ui::ControlMenu`** keeps the *mark*, which is the highlight on the row that a button acts on.
  It also turns the pages of a list, and passes each press to the list or the page of controls that is open ([A menu with pages of controls](controls.md#a-menu-with-pages-of-controls)).

## Its lists

The top list has these items, in this order:

| Item | Condition | Action |
|---|---|---|
| Footnotes | The page has references to notes | Lists the references in reading order, or opens the note of the only one |
| Contents | The book has a table of contents | Opens [the contents](#the-contents) |
| Text | Always | Opens [the Text page](#the-text-page) |
| Sleep screen | Always | Chooses the book's cover, a band over the page, or a plain page ([Going to sleep](book-viewer.md#going-to-sleep)) |
| Light | The device has a front light | Opens [the light's page](#the-light), or toggles the light at a tap on the row's switch |
| Vibration | The device has a vibration motor | Turns [the vibration](#the-vibration) on or off |
| Reading statistics | Always | Shows [reading times and estimates](#reading-statistics) |
| Daily reading | The device knows the date | Shows [the last days and a goal](#daily-reading) |
| Library | The device has a row of buttons below the page (X4 and X3) | Closes the menu and opens [the library](screens.md#the-library) |
| Sleep | The firmware cannot read the power key (T5 and PaperS3) | Closes the menu and puts the device to sleep |

If an item has a current choice, the menu shows the choice at the right of the item, such as "Serif, medium, left" beside Text.
So every row of the top list has one line.

[Sleep](settings.md#the-devices-settings-in-a-menu) works only on battery power.
If the application cannot confirm that the device runs on its battery, the viewer returns to the book.

On every other device, **Library** is at the right of the top list's title bar instead of in a row.
It stays in the same place whichever items the list has, and never moves to a second page.
Back is at the left of the title bar, where a reader expects it, and Library is at the other end, because it leaves the book.
Its touch area is only the word and a small margin, so that a tap that misses Back does not leave the book.
The lists that open from the top list have no Library.

The menu has neither [About](about.md) nor [Date and time](wall-clock.md#setting-the-clock), because a reader rarely needs them.
They are in the [settings beside the library](screens.md#the-settings-beside-the-library).

While the viewer shows a footnote, the menu opens only if the page has references to other notes.
It then has only the list of these references, and Back returns to the note.

The menu decides which optional items it has when it opens, so the items stay in place while it is open.

## The contents

Contents lists the entries of the book's table of contents, and indents each one by its depth ([Drawing a menu](menus.md#drawing-a-menu)).
[The contents in the book's menu](menu-contents.md) describes how the viewer reads the entries and finds the page of each one.

- **The mark** starts on the entry for the page shown, which the menu draws in bold.
  This is the entry whose title the viewer shows [below the page](page-chrome.md#the-title-of-a-pages-part).
  If the page has no title, the mark starts on the entry nearest to the start of the page's chapter ([The index of the contents](contents-index.md)).
- **Choosing an entry** closes the menu and shows the page where the entry begins.
  If the entry points to an id that the chapter does not have, the viewer shows the chapter's first page.
  If the chapter is not imported yet, the viewer imports it first.
- **An entry without a document**, such as the heading over a part's chapters, leads to the first entry under it that has a document.
  The menu stays on the list if the viewer does not find such an entry, or if the card fails.

The menu handles no press until the viewer has read the positions of all the entries.
It requests labels only for the rows that it draws.
`MenuSingleLine()` reports that every row of this list has one line.
So the menu can turn a page in a list of thousands of entries without visiting each entry.

On the X4 and the X3, Up and Down move the mark by one entry, and Right and Left by a page.
On other devices, every button turns a page.
In a long table of contents, the reader can hold a button that turns a page to [skip pages](menus.md#skipping-pages).
An entry far from the page shown can still need many presses.

## The Text page

Text opens a page with four [controls](controls.md) and a sample paragraph below them:

| Control | Values |
|---|---|
| Typeface | The serif families and then the sans families of the fonts, by name |
| Size | A slider over [the sizes](#sizes) |
| Alignment | Left, As in the book, or Justified |
| Margins | A slider for the margin on all four sides of a page, in pixels |

On the X4 and the X3, Up and Down move the mark, and Right and Left change the marked control.
On other devices, a touch moves the mark, and every button changes the marked control ([Changing a control](controls.md#changing-a-control)).
On a touch screen, the reader drags a slider, taps **−** or **+**, or taps Typeface or Alignment for its next choice.
If the fonts have only one family, Typeface shows "The only one on this device", and a press does not change it.

The sample shows how a page will look with these choices.
The menu lays it out like the text of a book, with the same line breaks and hyphens ([The text of a screen](screen-text.md)).
For "As in the book", the menu aligns the sample left.
The sample is the start of Herman Melville's *Moby-Dick*, which is in the public domain.
For a family that comes in [a range of sizes](#sizes), the menu shows a shorter sample.

### When a choice takes effect

During a refresh, the panel may still draw with the faces of the previous choice, so the viewer cannot replace them yet.
The menu must still accept a press during the refresh.
So a choice takes effect in three steps:

1. **The control changes immediately.**
   After the panel has shown the page, the viewer passes each press and each finger event to the menu as it comes (`TakeEvent()`), even during a refresh.
2. **The menu passes the choice to the viewer once the panel is at rest** (`Apply()`).
   The menu does this before it draws the page again, and before it handles a press that waited.
   The viewer then releases the faces of the previous choice.
   If the reader moves a control several steps between two drawings, the viewer receives only the last value.
   The viewer also calls `Apply()` before the device sleeps and when the panel fails.
3. **The viewer lays out the book's pages again when the menu closes.**

### Sizes

The book viewer's built-in fonts come in every size of a range (`kRuntimeBodySizes`), and the slider changes the size by one pixel.
The menu then shows the size in pixels.

The fonts in a [raster image](fonts.md) come only in the sizes that the image has.
The menu gives these sizes relative names, such as Small, Medium, and Large for an image with three sizes.
It does not show pixels, because the same number of pixels is smaller on a denser panel.
If an image has more sizes than `kSizeNames` has names for, the menu numbers them, such as "3 of 8".
If the image does not have the current size, the menu shows the nearest size that it has.

The [settings](settings.md) keep the chosen size and the density of the panel on which the reader chose it.

## The light

The light's page has a slider for the brightness, from 0 to 100.
On a device whose light mixes two colors, it also has one for the warmth, from 0 (coolest) to 100 (warmest).
A tap on **−** or **+** changes a slider by one, and a button changes it by five.

The light's current is proportional to the square of the brightness position (`core/light.h`): position 10 gives 1% of the full current, and position 50 gives 25%.
The eye distinguishes more levels in dim light, so dim levels get more of the slider.

Several low positions give the same current.
If the light's current matches the saved position, the menu shows that position.
Otherwise, the menu shows the lowest position that gives this current.

During a drag, `DeviceMenu` sets the light at each movement of the finger.
The viewer draws the page again only when the finger lifts (`RedrawDue()`).
The reader watches the light during a drag.
A refresh during the drag would show the slider's position too late to be useful, and would leave a trace of the old knob.

`DeviceMenu` logs each change by a button, and each drag when the finger lifts: `book: light set to 55 by a button`, `book: warmth set to 30 by a finger`.
It also passes the value to `DeviceSettings` for the next save.

The [switch](page-parts.md#rows) in the Light row shows whether the light is on.
While the light is on, the row also shows the brightness.
A tap on the switch toggles the light without changing the warmth, and closes the menu, because readers often open the menu only for this.
In the library's [Settings tab](screens.md#the-settings-beside-the-library), a tap on the switch toggles the light, but the list stays open.
Only a tap acts on the switch, but every device with a light also has a [button shortcut](panel-and-buttons.md#front-light-shortcuts) that toggles the light.
The shortcut also works while the menu is open.
Turning the light on restores the last level above 0, or 2% of the full current if there is none.
`SyncLight()` notices a shortcut, updates the slider or the top list, and requests a new drawing.
The [settings](settings.md#when-the-viewer-reads-and-saves-them) record whether the light is on, so a light that the reader turned off stays off after a restart.

## The vibration

On a device with a vibration motor, Vibration sets whether the device buzzes when a finger lands on a control.
`DeviceSettings` applies the choice immediately, logs it (`book: vibration chosen: off`), and restores it at startup.
Until the reader chooses, the vibration is on.

The [Metalio E-Ink 4 Plus](metalio4plus.md#the-vibration-motor) and the [Metalio E-Ink 4](metalio4.md#the-vibration-motor) have a motor.
The desktop's simulated E-Ink 4 keeps the choice but does not buzz ([Try the desktop simulator](metalio4.md#try-the-desktop-simulator)).

## Reading statistics

Reading statistics shows the reading time and the number of pages for the session, for the open book, and for all books since [lifetime tracking](reading-stats.md#lifetime-totals) began.
For the book, it also shows the progress and the speed in characters per minute.
**Time left** estimates the time to the end of the chapter and of the book, from the end of the page shown ([Speed and time left](reading-stats.md#speed-and-time-left)).

### Manage statistics

The last item of Reading statistics opens a list of two actions.
The menu asks the reader to confirm each action:

- **This book** resets the book's time, pages, and speed.
  The session, the daily history, and the lifetime totals keep what they have counted.
- **All history** clears the figures of every book, the session, the lifetime totals, the streaks, and the daily history.

The confirmation begins with **Cancel**.
On a touch screen, Cancel is as high as two rows and covers the place where All history was, so another tap in the same place only cancels.

Both actions keep the reading positions, the daily goal, and the clock.
The menu shows "Reset" or "Cleared" after it has saved the change, and "Save failed" if the card did not accept it.
Clearing does not erase the old records from the card ([Resetting statistics](reading-stats.md#resetting-statistics)).

The [Stats tab](screens.md#library-statistics) beside the library also offers All history and the daily goal.

## Daily reading

Daily reading shows how long the reader has read on each of the last seven days, in all books.
It needs a [clock](wall-clock.md) that knows the date, which the X4 lacks.

- **Daily goal** sets a goal of 5 to 60 minutes, or Off, which is the default.
  With a goal, each day has a bar that compares its time with the goal.
  Once the reader has reached the goal, today's row reads "Today (goal met)".
- **Last 30 days** shows the total time, the number of days read, and a row for each day.
- **Last 7 days** shows the same totals for the week.
- **Reading streaks** shows the current and the longest run of days with any reading.
  The current streak lasts through today if the reader read yesterday ([Streaks](reading-stats.md#streaks)).
  The goal does not affect streaks.

## The end of a book

If the reader presses for the next page or the next chapter, and the book has none, the viewer opens one more list (`OpenEnd()`, `reader/src/book_menu_end.cpp`).
[The end of the book](book-viewer.md#the-end-of-the-book) describes when.
No item of the menu opens this list.

Its title is "End of" and the title of the book, on as many lines as it needs.
`BookMenu` shortens a title of more than 160 bytes (`MenuDrawer::kMostLineBytes`).
For a book without a title, the list's title is "End of the book".
The list has two items:

- **Library** opens the library.
- **Back to the last page** returns to the page shown before.
  After a press for the next chapter, it reads **Back to where you were**, because the press can come from any page of the last chapter.

Presses act here as on a page of the book, so that a reader who pressed once too often can turn back as usual:

| Press, tap, or swipe | Effect |
|---|---|
| Up, Left, Back | Returns to the page |
| Down, Right | Moves the mark to the other item. On a device without a row of buttons, does nothing |
| Confirm, or a tap on an item | Chooses the item |
| A tap beside the items, in the left third | Returns to the page |
| A tap beside the items, elsewhere | Does nothing |
| A swipe right from the left edge | Returns to the page |
| A swipe down from the top edge, or a tap on the menu key of a touch device | Opens the top list |

A tap acts when the finger lands, as on a page of the book.

## Presses and touches

`Take()` handles one press that waited for the panel, and returns whether the menu changed or closed.
`Draw()` returns whether it drew another list or page than before, and the viewer then ignores [taps that come too early](screen-input.md#early-presses).
[Actions and menus](menus.md) describes what each button, tap, and swipe does in a list.
On a page of controls, and in a list, a swipe right from the left edge does the same as Back.

A swipe down from the top edge of the book's page opens the menu.
If an earlier press has already opened the menu, `Take()` ignores the swipe, because the reader did not mean to turn a page of a list.

The menu logs each touch on a list, and each swipe on a page of controls, and gives its position in thousandths of the page's width and height: `book: a touch at 10/20 in the menu: back`, `book: a swipe up from 500/600 in the menu: next items`.
`LogShown()` logs each drawing: `book: menu: Menu, 4 items, the mark on 1`, `book: menu: Text: Serif, Medium, Left, margin 8 px, the mark on 2`.

## Adding an item

- **For the book:** add a list to `BookMenu::List` or an item to `BookMenu::TopItem`, with its text and its action.
  The action calls `BookMenu::Owner`.
- **For the device:** add it to `DeviceMenu`, so that the settings beside the library have it too.

If the rows of a new list have a second line, a bar, a heading, or a figure, exclude the list in `MenuSingleLine()`.

## Tests

```
./build/host/tests/reader_tests --gtest_filter='BookMenu*'
```

- `tests/unit/reader/book_menu_test.cpp` tests the menu with simulated hardware and an owner that records each choice.
- `e2e.BookViewer` uses the menu on a simulated X4 and T5.

The book viewer's tests check what each choice changes on a page ([The book viewer](book-viewer.md#tests)).
