# The book viewer's menu

`reader::BookMenu` (`reader/book_menu.h`) is the menu of the [book viewer](book-viewer.md): its lists, what choosing an item does, its pages for the text and for the front light, and how they are drawn.
It is a [menu with pages of controls](controls.md#a-menu-with-pages-of-controls) that has the book viewer's lists and pages in it, and it asks the viewer for the current book settings.
The viewer decides when the menu is on the panel, passes it each press that waits for it, and applies each choice.
The device's settings are not the menu's own: it shows them as `DeviceMenu` states them for any screen ([The device's settings in a menu](settings.md#the-devices-settings-in-a-menu)).

## Its lists

- **Footnotes** lists the references on the page in reading order.
  A single reference opens [the footnote](book-viewer.md#read-a-footnote) directly.
  Pages without references omit this item.
  Inside a note, **Confirm** opens the reference list directly when the current page has any references.
  **Back** closes this list and restores the same note page.
- **Contents**, for a book that has a table of contents: its entries ([The contents](#the-contents)).
- **Text**: a page where the reader chooses the typeface, size, alignment, and margins of a book ([The Text page](#the-text-page)).
- **Sleep screen**: the book's cover, a band over the page, or a plain page ([Going to sleep](book-viewer.md#going-to-sleep)).
- **Light**, on a device with a front light that the firmware drives: a page with a slider for its brightness, and one for its warmth where the light has two colors ([The light](#the-light)).
- **Turn light on** or **Turn light off** switches the front light and returns to the book.
  Like Light, this action appears only on devices whose front light the firmware drives.
- **Vibration**, on a device with a vibration motor that the firmware drives: On or Off ([The vibration](#the-vibration)).
- **Reading statistics** shows how long the reader has read and estimates how much time remains ([Reading statistics](#reading-statistics)).
- **Daily reading** shows a week of reading, a 30-day history, and a time goal when the [clock](wall-clock.md) has a date.
- **About**: the version, the commit, the device, and the credits ([About](#about)).
- **Books** closes the menu and asks the screen switcher to show the [library](screens.md#the-library).
  The list names each book as its EPUB is named, without the `.epub` ending.
- **Sleep** appears on the T5 and PaperS3 because the firmware cannot read their power keys.
  Choosing it closes the menu and asks the application to put the device to sleep.
  If the application cannot confirm battery power, it returns to the book.
  The reader can choose Sleep again after unplugging USB.
- **Date and time** sets the [local clock](#date-and-time) on devices that have one.
  It is the last item, because it is rarely used.

The top list shows what is in force at the right of each name: "Serif, medium, left" beside Text, "The book's cover" beside Sleep screen, "55" beside Light, and "On" beside Vibration.
So every row has one line, and all of them are as high as each other.
An item that opens a list or a page has `›` at the right end of its row.
A list of options opens with its mark on the option in force.

## Date and time

Open **Date and time** in a book to check or set the device's [clock](wall-clock.md).
The X4 has no clock and omits this item.
Choose **Year**, **Month**, **Day**, **Hour**, or **Minute** to open a list of numbers.
Tap a number or mark it and press Select.
The hour runs from 00 to 23.
Changing the month or year moves the day to the last day of the new month if necessary.

Check the local date and time beside **Set clock**.
The values stay still while you edit them.
Choose **Set clock** at the start of the minute to set the seconds to zero.
The menu returns to **Date and time** and shows **Clock set**.
[Daily reading](#daily-reading) uses the new date as soon as the clock is set.
Back from the editor discards your changes.

**Not set** means the clock has no reliable time.
The editor starts at the earliest whole minute the firmware accepts.
While **Set clock** shows **Not set**, or why it failed, the rows above it show the time that it would set.
If you choose an earlier time, the last row shows that limit and you must change the date or time before saving.
**No answer** means the clock did not respond.
**Save failed** means the clock responded but did not keep the time.
Check the values and choose **Set clock** again to retry.

## Reading statistics

Open **Reading statistics** in a book to see the reading time and number of pages for this session, the open book, and all books on the card.
**Lifetime** also counts books finished since lifetime tracking began.
The book also has a progress bar and a speed in characters per minute.
**Time left** estimates the time to finish this chapter and the book from the end of the displayed page.
The [reading statistics](reading-stats.md#speed-and-time-left) give more weight to recent forward turns in this book.
Back, Done, or tapping a figure returns to the same item in the top list.

### Manage statistics

At the end of **Reading statistics**, choose **Manage statistics**.
**This book** resets its time, pages, and pace.
The session, daily history, and lifetime figures keep their counts.
**All history** starts a new session and clears the figures for every book on the card, including lifetime totals, streaks, and daily history.
Both choices keep reading positions, the daily goal, and the clock.
The [Stats tab](screens.md#library-statistics) also offers **All history** and **Daily goal** without opening a book.
Choose **Cancel** or Back to leave the figures alone.
To confirm, choose **Reset this book** or **Clear all history**.
The menu shows **Reset** or **Cleared** when the save succeeds.
If the save fails, check the card and try again.
Clearing history hides older records.
Their bytes can remain on the card.

## Daily reading

On a device with a [clock](wall-clock.md) that has been set, choose **Daily reading** in a book.
The list shows today, yesterday, and the five preceding dates, including days with no recorded reading.
The times cover all books on the card.
Choose **Last 30 days** to see total time and days read for today and the preceding 29 dates, followed by each date in order from newest to oldest.
Use the page controls to browse older dates.
Back or selecting a row returns to **Daily reading**.
**Last 7 days** totals the time and days read, including today.
**Reading streaks** shows the current and longest runs of consecutive dates with any credited reading.
The current streak stays active through today if you read yesterday.
Changing the goal leaves streaks intact.
Choose **Daily goal** to set a target of 5, 10, 15, 20, 30, 45, or 60 minutes.
Each bar compares that day's reading with the chosen goal, and **Today (goal met)** appears once the reader reaches it.
Choosing **Off**, the default, hides the bars and keeps the history.
Back or selecting a day returns to the top list.

The X4 has no clock, so it offers the session, book, and lifetime figures under **Reading statistics** alone.
The same applies when a clock has lost its time or does not answer at startup.

## The Text page

Choosing Text opens four [controls](controls.md) with a sample paragraph below them.

| Row | What it chooses |
|---|---|
| Typeface | Named serif families followed by named sans families, with Serif or Sans for an unnamed family |
| Size | A slider over installed sizes by name or the active runtime range in pixels ([Sizes](#sizes)) |
| Alignment | Left, As in the book, or Justified |
| Margins | A slider that sets the same margin on all four sides of a page, in pixels |

Up and Down mark a row, and Right and Left change it.
Drag a slider or tap **−** or **+** to move one size or one pixel at a time.
Tap Typeface or Alignment to advance to its next choice.
If the frame covers letters near the edges, increase Margins until the sample is easy to read.
The sample follows the new reading width while the controls stay in place.
The [reader saves the margin](settings.md) for all books.
On the X4 and the X3, the strip at the page's foot says so: "Done", "Next", "− Less", and "More +".
Back, or a touch on Back in the title bar, returns to the top list.
Where the image has faces of one typeface only, Typeface shows that one with "The only one on this device" under it, and nothing changes it.

The installed faces use the start of Herman Melville's *Moby-Dick*, which is in the public domain.
The device reader uses a shorter paragraph for quick previews across the whole range of sizes.
It is in the typeface, the size, and the alignment chosen, and laid out as a page is, with the same line breaks and hyphens ([The text of a screen](screen-text.md)), so it shows how a page will read.
Where the alignment is the book's own, the sample is aligned left, as a paragraph is whose alignment its book does not state.

- **The page takes each press and each event of a finger as it comes** (`TakeEvent()`), once the panel has shown it, so that presses made while the panel refreshes count.
- **The menu passes the choices to the viewer only while the panel is at rest** (`Apply()`): when it draws the page again, before it acts on a press that waited, as the device goes to sleep, and as the viewer closes the menu because the panel failed.
  The viewer then releases the faces of the previous choice, which the panel may be drawing from until then.
  Several steps made between two drawings are one choice.
- **The viewer lays out the book's pages again only as the menu closes**, whatever was chosen on the page.

## Sizes

When the active family offers a whole-pixel range, the menu shows the size in pixels in the Text row and on its slider.
Each step changes the reading size by one pixel.
The menu converts the slider position to a size within that range and passes the choice to the viewer when the panel is at rest.
The viewer retires the previous glyph list before the source reuses any tables.
The [settings session](settings.md) keeps the chosen size and the density of the panel on which it was chosen.

Families with only installed sizes use the names below.
The names depend on how many sizes the image has:

| Sizes | Names, smallest first |
|---|---|
| 1 | Medium |
| 2 | Small, Large |
| 3 | Small, Medium, Large |
| 4 | Smallest, Small, Large, Largest |
| 5 | Smallest, Small, Medium, Large, Largest |
| 6 | Smallest, Smaller, Small, Large, Larger, Largest |
| 7 | Smallest, Smaller, Small, Medium, Large, Larger, Largest |

The device book viewer offers every body size from 22 through 38 px.
The desktop images that `tools/font/presets/ladder.preset` makes have five sizes.
The menu numbers the sizes of an image with more than seven from 1, and shows the size in force as "3 of 8" on the Text page and "Serif, size 3 of 8, left" in the top list.
It names a size that the image lacks as the nearest size the image has.

## Choosing

The menu gets the current text layout and contents from `BookMenu::Owner`, which the book viewer implements.
It asks the owner to apply text choices and navigate the book.
`DeviceMenu` reaches the clock, sleep screen, light, and vibration through [`DeviceSettings`](settings.md#responsibilities).

| Chosen | The menu then |
|---|---|
| A typeface, size, alignment, or margin | Stays on the Text page, which the screen draws again with its sample in that choice |
| A sleep screen, or On or Off for the vibration | Goes up a list |
| A book | Closes |
| An entry of the contents | Closes, or stays on the list if the entry leads to no page |
| Text, Light | Shows its page in place of the list |
| Turn light on, Turn light off | Switches the light and closes the menu |

The menu reports a choice even when it matches the current value.
Choosing a setting makes it the reader's own, so the viewer keeps it even if it could not read the previous settings ([The reader's settings](settings.md)).
A light toggle alone cannot overwrite settings the device failed to read.

## The contents

Contents lists the entries of the open book's table of contents in the book's order, each indented by how deep it is nested ([Drawing a menu](menus.md#drawing-a-menu)).
The menu draws a label too long for its line cut short with an ellipsis.

- **The mark** starts on the entry that the page shown is in, which is in bold.
  That is the entry that gives the page its title in the line below it ([The title of a page's part](page-chrome.md#the-title-of-a-pages-part)).
  Where the page has no title, as when the viewer shows a note or draws no lines around its pages, it is the entry nearest to the start of the page's chapter ([The index of the contents](contents-index.md)).
- **Choosing an entry** closes the menu and shows the page where the entry begins.
  An entry that points to an id shows the page about that id, and one that points to a whole document shows the document's first page.
  Where the chapter does not have the id, the viewer shows the chapter's first page.
  If the chapter has not been imported yet, the viewer imports it first, as it does for any page.
- **An entry that leads to no document**, such as a heading over a part's chapters, shows the first page of the first entry under it that leads to one.
  Where there is none, or the card fails to read the entry, the menu stays on the list.

[The contents in the book's menu](menu-contents.md) describes how the viewer reads the entries and finds where each one leads, and what it logs.
The menu takes no press until the viewer has read them all once.
The menu requests only the labels of the rows that it draws.
Every entry has one line, so the menu also finds a page of the list without visiting the entries before it (`MenuSingleLine()`).
Whether the top list has Contents is decided when the menu opens, so the top list keeps its items while the menu is open.

Up and Down move the mark one entry for each press, and Right and Left a page of entries, around the list in either direction, so an entry far from the page shown can still take many presses.

## The end of a book

A press for the next page or the next chapter that finds nothing after the page shown opens one more list (`OpenEnd()`, `reader/src/book_menu_end.cpp`).
The book viewer decides when ([The end of the book](book-viewer.md#the-end-of-the-book)); no item of the menu opens it.
Its title is "End of" and the book's title, on as many lines as the title needs ([Drawing a menu](menus.md#drawing-a-menu)).
It has at most the first 160 bytes of the book's title, which is what the viewer keeps in memory for the line above each page, and ends with an ellipsis where the title is longer.
For a book without a title it is "End of the book".

- **Books** opens the library, as in the top list.
- **Back to the last page** returns to the page shown before.
  After a press for the next chapter it reads **Back to where you were**, because the press can come from any page of the last chapter.

The presses that go back in a book return to that page, and the presses that go forward stay:

| Press, tap, or swipe | At the end of a book |
|---|---|
| Up, Left, Back | Returns to the page |
| Down, Right | Moves the mark to the other row |
| Confirm | Chooses the marked row |
| A tap on a row | Chooses the row |
| A tap off the rows, in the left third | Returns to the page |
| A tap off the rows, anywhere else | Does nothing |
| A swipe right from the left edge | Returns to the page |
| A swipe down from the top edge, or a tap on the menu key of a touch device | Opens the top list, which closes to the page |

A tap acts as the finger lands, as on a page of the book, and not as it lifts.
The menu logs a tap here as `book: a touch at 100/700 at the end of the book: back`.

## Presses and touches

`Take()` acts on one press that waited for the menu, and returns whether nothing changed, the menu changed and is to be drawn again, or the menu closed.
It passes the press to its `ControlMenu`, which acts on the list or the page of controls that is open ([A menu with pages of controls](controls.md#a-menu-with-pages-of-controls)).
A button's press acts as its action does in any menu ([Actions and menus](menus.md)).
A tap acts on an item, Back in the title bar, or Previous or Next at the foot of a long list.
On a long list such as Contents, swipe up for Next or down for Previous.
Vertical swipes stop at the first and last pages.
Wherever Back appears, including on Text and Light, swipe right from the left edge to do the same thing as tapping Back.
A choice moves none of the rows of the Text page, so a second quick tap lands on the same row as the first.
A swipe that started on the reading page can only open the menu.
The menu logs the landing coordinates in thousandths of the page width and height and the action, for example `book: a touch at 990/20 in the menu: back` or `book: a swipe up from 500/600 in the menu: next items`.

Once the screen reports that a finger has touched the panel (`NoteTouch()`), the menu is drawn for a touch screen, with Back in the title bar, and with no mark.
A button's press shows the mark again, which is where a tap or the list's option in force left it, and acts as it does on any device; the next touch hides it.
On the X4 and the X3, a strip at the foot of each list says what Back, Confirm, Left, and Right do there (`UseButtonRow()`): Confirm is "Open" on a list whose items open something, "Go" on the contents, and "Choose" on a list of options.

## The light

On a device with a front light, the top list has Light, with the light's position from 0 to 100, and choosing it opens a page of controls in place of the list ([Controls](controls.md)).
The application connects the light (`core/light.h`) to the settings session through the switcher.
The T5, Metalio E-Ink 4 Plus, and Eegoread A4 support the light controls.
The desktop’s simulated T5 keeps the level it is set to.
Choose **Turn light on** or **Turn light off** just below Light to switch the light in one tap.
The [button shortcuts](panel-and-buttons.md#front-light-shortcuts) work with the menu open or closed.
Both methods leave the warmth alone and restore the last nonzero level, including the saved brightness after a start with the light switched off.
With no such level, the first switch on uses 2% of full current.
The [settings](settings.md#when-the-viewer-reads-and-saves-them) keep whether the reader left the light on or off.

The Brightness slider starts at the current light level.
When several positions map to the same level, the slider and the top list show the saved position if it still matches.
For example, positions 1, 2, and 3 all request one thousandth of full current, so the light can look the same at adjacent positions.
When a shortcut changes the light, `SyncLight()` updates the top list or the slider and requests a redraw.
The position maps to the light's current by its square, so position 10 gives 1% of the full current and position 50 gives 25%, and the dim end, where the eye tells more levels apart, takes up more of the slider.

The [E-Ink 4 Plus](metalio4plus.md#the-front-light) and [A4](eegoreada4.md#the-front-light) each mix two colors at a warmth from 0 (coolest) to 100 (warmest).
On such a device, a second slider below Brightness shows the current Warmth.
On the E-Ink 4 Plus, the volume keys move the mark between the two sliders.
Tap **−** or **+** beside either slider to adjust it by one, or tap or drag the track to set a value directly.
The slider follows the finger even if a volume key moves the mark.
The T5's light has one color, and its page has Brightness alone.

`DeviceMenu` calls `PreviewLight()` or `PreviewWarmth()` on each movement, tap of **−** or **+**, and physical adjustment button press.
Physical buttons still adjust the light in steps of five.
The page is due to be drawn again only once no finger holds a slider (`RedrawDue()`), and the viewer then shows it with a fast refresh, so a drag draws one page, when the finger lifts.
The light is what the reader watches while sliding, and a refresh during the drag would leave a trace of the old knob and show the position too late to steer by.
The viewer passes a finger's events on the page to the menu as they come (`TakeEvent()`), as on the Text page, not with the presses that wait for the panel, so the light follows the finger while the panel refreshes; a touch that waited for the panel, from before the page was shown, is a tap.
Back, or a touch on Back in the title bar, returns to the top list.

It logs each button adjustment immediately and each drag when the finger lifts, for example `book: light set to 55 by a button`, `book: light set to 25 by a finger`.
It logs the warmth the same way: `book: warmth set to 30 by a finger`.
It calls `ChooseLight()` or `ChooseWarmth()` to keep the completed adjustment for the next save.

## The vibration

On a device with a vibration motor, the top list has Vibration, which offers On and Off.
The application connects the motor (`core/haptics.h`) to the settings session through the switcher.
The [Metalio E-Ink 4 Plus](metalio4plus.md#the-vibration-motor) and the [Metalio E-Ink 4](metalio4.md#the-vibration-motor) each drive a motor.
The desktop's simulated E-Ink 4 keeps whether the buzz is on and buzzes nothing ([Try the desktop simulator](metalio4.md#try-the-desktop-simulator)).
The device decides when to buzz as a finger lands on a control.
`DeviceSettings` applies the choice immediately, logs it (`book: vibration chosen: off`) and restores it on startup.
Until the reader chooses, the settings keep none, and the motor buzzes as the device starts it, which is on.

## About

About (`settings/about.h`) identifies the build and the device, and credits other projects.
The row of a project whose code or tables ship opens that project's license text ([License texts](#license-texts)).
Every other row ignores select and taps.
The [settings beside the library](screens.md#the-settings-beside-the-library) show the same list and open the same texts.
The first rows identify the build, the device, and its fonts:

- **Version**: the release, such as `0.1.0-dev`.
- **Commit**: the short hash of the commit, such as `5e068ca`.
  The row adds "with changes" if a tracked file had uncommitted changes, and shows "unknown" for a build outside a Git checkout.
- **Device**: the maker and the model that the firmware detected, such as `Xteink X4` (`hw::DeviceName()`).
- **Serial number**: the MAC address that the chip's maker wrote into the chip (`hw::SerialNumber()`), which tells two devices of a model apart.
  The chip reports the same number over USB, so it is the number that [`tools/device-port`](building.md#device-build) finds a device by.
  Only this row shows it: the firmware does not send it in the diagnostic stream, because people share captures.
- **Fonts**: the active reading range, or the sizes in the [raster image](fonts.md) if there is no range, and an ID.
  The ID is the image's layout checksum, so it changes with the characters, their widths, the sizes, and the typefaces' names, but not with the pixels alone.

A row whose value the device does not report is left out: the desktop has no serial number, and a fonts image without a layout checksum has no ID.
`Services` passes the name and the serial number to the book viewer, which adds its fonts image (`AboutDevice`), and the switcher gives the settings' screen the same values.

The other rows credit other projects, under two headings:

- **Included in Biblionaut**: projects whose code or tables ship in a firmware.
  Each row shows the project's name, its purpose, its license, and its copyright holder, and the mark `›` at its right, because it opens the license text.
  While the mark is on such a row, the strip over the buttons says "License" for select.
- **With thanks to**: projects that taught us only a method or a value, such as how to drive a panel.
  Each row shows the project's name, what we learned, and its authors.
  It shows no license, because no code from these projects ships.

The headings are white on black, so that they stand apart from the bold first lines of the rows.
A page that continues one of these groups repeats its heading at the top.

The first line of each row is bold.
The other lines are the same size, because the menu on the X4 already uses the smallest size in the fonts image.
Every board's firmware has the same credits.
The list does not replace the notices that the licenses require: it leaves out the fonts, which the firmware cannot identify, each file's own copyright years, and all of picolibc's terms but the main ones.
Each firmware build writes the full notices in a file beside the firmware ([The notices](building.md#the-notices)).

About comes before Books, so one press of Up from the first row reaches Books on a device with no clock and no Sleep row, such as the X4.
On an X3, which has a clock, the first press reaches Date and time and the second reaches Books.

`cmake/write_version.cmake` reads the commit at every build, not when CMake configures it, so the hash stays correct after a commit, a pull, or an edit.
The script rewrites its header only when the version changes, and only `settings/src/version.cpp` includes that header, so a new commit recompiles one file.
The [diagnostic stream](diagnostics.md), crash reports, and the power check report the version as one string, such as `0.1.0-dev+5e068ca` or `0.1.0-dev+5e068ca.changed` (`settings/version.h`).

## License texts

Select, or a tap, on the row of an included project opens the project's license text, under the project's name.
The text is a list of prose ([Drawing a menu](menus.md#drawing-a-menu)): plain lines that fill the page, with no mark, since nothing in it is chosen.
Right and Left turn its pages, as they do those of any long list, and so do Down and Up, which have no mark to move.
On a touch screen, the foot's Next and Previous and a swipe up or down turn them.
Back returns to About with the mark on the project's row.

A project's row names its texts (`Acknowledgement::texts`), and its page shows them in order with an empty line between two of them (`AboutLicense`).
Most projects have one.
The RISC-V headers and the Xtensa support code each have the terms of two files, and GCC's runtime libraries have the GCC Runtime Library Exception and the terms of the files of libstdc++ that came from Hewlett-Packard and Silicon Graphics.
The page of picolibc shows the terms of picolibc itself and of newlib, which most of its files have, because its own list of its files' terms would fill hundreds of pages.
That page ends by saying that the notices beside the firmware list the terms of every file.

The texts are kept in `third_party/licenses/about`, one file for each, in the form that a device shows: each paragraph on one line, and one empty line between two parts.
`tools/firmware-notices.py --shown` writes them from the license files that the notices are made of, and every firmware build fails while a kept text is not what those files give ([The notices](building.md#the-notices)).
So the desktop application, which has no ESP-IDF, shows the same texts as a device, and a license that changes where it comes from shows as a change to a file here.
The build compiles the texts into the reader (`third_party/licenses/texts.cmake`, `settings/license_texts.h`) with each different paragraph stored once, because several of the texts are the MIT License under different copyright lines.

`LicensePage` (`settings/license_page.h`) holds the texts' lists for a screen that has About in its menu.
The screen gives it a range of list numbers, one for each credit, and forwards the menu's questions about those lists and about About's rows.
`LicensePage` makes the row of an included project an item that opens the project's list, with `›` at its right, and answers each question about that list from the text's lines.
The book's menu gives it the numbers from `BookMenu::kLicenses` on, and the settings beside the library those from `SettingsMenu::kLicenses` on.

A device has room for about half as many characters on a line as a license file has, so `LicensePage` breaks each paragraph into lines for the page that the menu is drawn on (`ui/prose_lines.h`).
It breaks a text when the menu first draws it, and again only if the page, the margin, or the frame changes.
It keeps where each line begins and ends, not the text, and frees the lines when the menu leaves the text.
A text has no lines, and so no pages to turn, until the menu has drawn it.

## Drawing

`Draw()` draws the list that the menu shows, or its page of controls, into the viewer's panel with the viewer's menu drawer ([Drawing a menu](menus.md#drawing-a-menu)), and keeps where it drew each part, which a tap lands on, and how much room the rows have, by which Right and Left turn a long list's pages.
`LogShown()` logs what was drawn: a list's title, how many items it has, and where its mark is (`book: menu: Menu, 4 items, the mark on 1`), what the Text page is set to (`book: menu: Text: Serif, Medium, Left, margin 8 px, the mark on 2`), or the light's position, and its warmth where it has one (`book: menu: Light, at 55, warmth 50`).
For a license text it logs the project, how many lines the text has on this page, and the first line shown (`book: menu: the license of ESP-IDF, 310 lines, from line 21`).

## Its limits

- **The lists are fixed**: the menu has the lists above and no way to add one from outside.
  A new list for books needs an entry in `BookMenu::List`, labels, and a handler for the choice, which goes to `BookMenu::Owner`.
  A new setting of the device goes in `DeviceMenu`, so that every screen has it.
- **Flash**: about 25 KB, as compiled for the device, of which the sample paragraph and the names of the sizes are about 600 bytes.
  The About list adds less than 8 KB, of which about half is text.
  The license texts add about 33 KB, of which the texts and their tables are 27 KB.
  The end of a book adds about 2 KB.
- **Memory**: the menu is part of the viewer's own block, and allocates nothing else except the text of a label while it builds one, and the lines of a license text.
  A line takes 6 bytes of the heap.
  The longest text, the Apache License, has 310 lines on an X4, and its lines take about 2 KB until the menu leaves the text.
  If the heap has no room for a line, the text ends at the line before, and the log says so.
- **A license text is broken whole before its first page is drawn**, because the foot says how many pages it has.
  For the Apache License on an X4, that measures the width of about 27,000 characters in about 700 pieces (counted on the desktop).
  At the 15 microseconds a character that laying out a book's text takes on an X4 ([The chapter pager](chapter-pager.md)), which does more for each character than measure it, that is at most 0.4 seconds (calculated), once for each text opened.
- **The texts are those of the files that a firmware links**, in the license files' own words, in English.
  A project's page shows the terms of the project, not of each of its files: the notices beside a firmware list those ([The notices](building.md#the-notices)).

## Tests

`tests/unit/reader/book_menu_test.cpp` pairs a screen that records layout and navigation requests with `DeviceSettings` and simulated hardware.
The tests check the following behavior.

- The top list reflects the active choices and offers Light, Vibration, and Date and time only when the device supports them.
- Buttons and taps can set the clock, Back discards edits, and a failed write leaves the draft available for another attempt.
- The editor handles leap days, rounds the earliest allowed time up to a whole minute, and prevents an earlier setting.
- Toggling the light closes the menu, records the switch, and restores the exact level without changing warmth.
- The vibration list marks the active choice and applies each selection immediately, including a repeated choice.
- A size that a finger sets reaches the viewer even if a button marks another row during the drag.
- The Text page opens with the current layout and cycles through the available choices.
- The menu reports a choice even if it matches the current value.
- While the panel refreshes, text choices wait for the next draw or the next queued press.
- Select marks the next row on devices with a button row and changes the selected value on other devices.
- Size labels reflect the number of available sizes, with numbers for more than seven and the nearest label for a missing size.
- The Text page draws a sample below the controls, as far in from the side as the margin chosen, and keeps the rows in place at every size.
- A single available typeface leaves no alternative on its row.
- Reading statistics groups the three sets of totals, shows when it is learning the speed, and distinguishes missing progress from the end of the book.
- Choosing Books closes the menu and requests the library.
- The end of a book names the book, or says "the book" where it has no title, and cuts a long title after a whole character.
- At the end of a book, the presses that go back return to the page, the ones that go forward move the mark, and a tap acts on a row or, off the rows, returns to the page from its left third.
- One press of Up from the first row reaches Books on a device without a clock.
- Date and time comes last, after Sleep, and keeps the mark when setting the clock adds Daily reading above it.
- About shows the version, the commit, the device, and both headings, and the rows about the build and the device ignore select and taps.
- Select on the row of an included project opens its license text, which has lines once it is drawn; both pairs of buttons turn its pages, select does nothing in it, and Back returns to the project's row.
- A tap on such a row opens the text, taps on the foot turn its pages, a tap on the text does nothing, and the row of a project under "With thanks to" opens nothing.
- Every included project's row opens a text with a title and lines, and no other row opens one.
- Contents appears first for books with a table of contents and stays in place while the menu is open.
- The contents list marks the current entry without reading a label, shows each entry's depth, and closes only if a selection leads to a page.
- Turning a page of five thousand entries visits only the entries that it shows.
- The menu declares as single-line lists exactly those whose rows have no second line, no bar, no heading, and no figure.
- Back closes the top list and the menu action closes any list.
- The menu ignores and logs swipes that started on the reading page.
- A swipe from the left edge leaves a page of controls, and the menu logs it.
- Taps act on the last drawing and the title bar shows Back only after a touch.
- Touch hides the list or Text mark until the next button press, even if that press changes nothing else.
- A touch that waited behind a press leaves the mark that the press showed.
- Devices with a physical button row show the button labels at the foot of the list.
- The screen draws changes from presses without a separate redraw request from the menu.
- The light page opens at the current brightness, responds to each press, and returns to the list on Back.
- Dragging previews each movement and records the final value and requests a redraw only when the finger lifts.
- A touch that waited for the light page acts as a tap.
- A press steps the light from where a key left it, and a switched light redraws only the top list and the light page.
- A drag whose lift was lost still records its value.
- Two-color lights have a Warmth slider below Brightness and the menu logs both values.
- Touch and buttons change warmth without changing brightness.

`tests/unit/reader/about_test.cpp` compares the credits with `THIRD_PARTY.md`: every licensed project that ships has a row, every row has an entry, and Included lists exactly the projects whose code or tables ship.
It also checks the device's rows with and without each value.
It checks that exactly the included projects name license texts, that the build has each text named, and that a row names each text that the build has, and that a project's page shows its texts in order and its closing note last.
`tests/unit/reader/license_page_test.cpp` checks that `LicensePage` has a list for each credit from its first number, that it changes the rows of the included projects and no others, and that it shows a text from the press that entered its list until the menu shows another.
`tests/unit/reader/license_texts_test.cpp` compares each compiled-in text with its file in `third_party/licenses/about`, paragraph for paragraph, and checks the form of the kept texts and that two texts share the paragraphs they have alike.
`e2e.FirmwareNotices` checks that each row names the texts of its project in the table of `tools/firmware-notices.py` ([The tools](tools.md)).
`tests/unit/reader/app_test.cpp` checks that the application's services reach the list and that the serial number stays out of the stream, and `tests/unit/hw/serial_number_test.cpp` checks the number's form.
`e2e.WriteVersion` runs the version script on a temporary repository after a commit, an edit, a second commit, and an untracked file, and checks that it rewrites the header only when the version changes.

`e2e.BookViewer` changes the month on a simulated X3 and opens the editor again to check that the clock kept the change.
The book viewer's tests show the menu on a panel, and check what each choice changes on the page ([The book viewer](book-viewer.md#tests)).
