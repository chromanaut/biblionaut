# The reader's settings

Biblionaut saves the open book and the reader's choices on the card.
Waking the device starts a new run, so these settings let the [book viewer](book-viewer.md) resume the same book with the same choices.

## Responsibilities

| Component | Responsibility |
|---|---|
| `ReaderSettings` in `settings/reader_settings.h` | Describes one complete record, including settings for hardware this device may lack. |
| `SettingsFile` and `SettingsKeeper` | The file encodes and validates card slots. The keeper protects unreadable settings, skips unchanged writes, and retains the latest record for retries. |
| [Book menu](book-menu.md) | Presents the choices for a book's text. |
| `DeviceMenu` in `settings/device_menu.h` | Presents the device's choices in any screen's menu, and decides when to preview or finish a change ([below](#the-devices-settings-in-a-menu)). |
| `SettingsSession` in `settings/settings_session.h` | Combines the current book and layout with the reader's choices. Preserves saved values when the application overrides them or a device limits them. |
| `DeviceSettings` in `settings/device_settings.h` | Provides access to the clock, drives the light and vibration motor, remembers completed adjustments, and supplies the sleep screen. |
| [Book viewer](book-viewer.md) | Selects fonts, lays out pages, and draws the chosen sleep screen. |

The [screen switcher](screens.md#the-screen-switcher) owns one session across books and the library.
The menu needs no access to the card to change a device setting.
Only the session combines those choices with a book path and text settings for a save.

## The device's settings in a menu

`reader::DeviceMenu` says what the rows, the lists, and the page of the device's settings hold, and how to change the sleep screen, front light, vibration, and local clock.
Every screen that offers these settings through it names them alike and sets them in the same way.
The book viewer's menu shows them among its own rows ([The book viewer's menu](book-menu.md#its-lists)), and the [settings beside the library](screens.md#the-settings-beside-the-library) show them with About.
Both put Date and time last, after About.

A screen uses it with a [menu with pages of controls](controls.md#a-menu-with-pages-of-controls) of its own:

- **Lists.**
  `kSettings` has a row for each setting that the device has.
  Sleep screen, Vibration, and Date and time open lists.
  The screen passes on each question that its menu asks about one of these lists (`DeviceMenu::Has()`), whose numbers are larger than those of the screen's own, including what the hint over select says (`Verb()`).
  It can show `kSettings` as a list, or put its rows among others.
- **[Date and time](book-menu.md#date-and-time).**
  The screen calls `DeviceMenu::Open()` when the menu opens and `Entered()` on entering a list.
  Entering `ClockMenu::kSetup` reads the clock into a draft.
  Choosing a number changes only that draft.
  Setting the clock writes directly to the chip and leaves the card settings alone.
  On success, `DeviceSettings` passes the saved time to the book viewer from either menu so [daily reading](reading-stats.md) uses it immediately.
- **The light's page.**
  Choosing Light opens it in the screen's [page of controls](controls.md#a-page-of-controls-on-a-screen).
  The screen passes `SetLight()` what each press or event did there (`ControlMenuSource::PageDid()`).
- **A key that switches the light.**
  `SyncLight()` reads the light's level again, moves the slider, and returns whether what the panel shows is out of date.
  The screen calls it while the rows or the page are shown.

On the X3 and X4, `DeviceMenu` takes 36 bytes of memory, including 18 bytes for `ClockMenu`.
The firmware compiler puts about 4 KB of code and constants in `device_menu.cpp` and about 5 KB in `clock_menu.cpp` before linking.
The menu generates each row as the drawer requests it, so even the list of years uses only the space for the current row.

## What the settings keep

- **The open book**, as its EPUB's path on the card, such as `/books/Dune.epub`.
- **Whether the device went to sleep in the library**, or in Settings or Stats beside it, and not in that book.
  The next start then shows the library ([Waking in the library](screens.md#waking-in-the-library)).
- **The title of the part of the book** that the reader was in then, such as a chapter, for the book's row in the library.
  A title longer than 120 bytes is cut at a character, as the row cuts it.
- **The size** in pixels per em and the density of the panel on which the reader chose it.
  Their ratio gives the preferred physical size of an em in inches.
  The session multiplies that ratio by the current panel density and rounds once to the nearest pixel, rounding halves up.
  The viewer can limit that size or use a nearby installed face without changing the preference.
  Only a new size choice replaces it.
- **The typeface**, the serif or sans role and an optional family name.
- **The margin** in pixels on all four sides of a book page, once the reader changes [Text → Margins](book-menu.md#the-text-page).
  When a card moves to a smaller screen, the viewer limits the margin to a quarter of the shorter side and keeps the saved value until the reader adjusts it.
- **The alignment**: left, as in the book, or justified ([The book viewer](book-viewer.md#the-menu)).
- **The sleep screen**: the book's cover, a band over the page, or a plain page ([The book viewer](book-viewer.md#going-to-sleep)).
- **The light**, as its position from 0 to 100, once the reader has set the brightness or switched the light on ([The light](book-menu.md#the-light)).
  Until then the settings keep no light, and the light starts as the device starts it, which on the T5 is the level the firmware was built with.
  A device without a light keeps the position that the settings hold, so a card moved between two devices keeps it.
- **The light's switch**, on or off, once the reader has switched the light with the menu's Turn light off or Turn light on, or with the device's key ([The light](book-menu.md#the-light)).
  Switched off, the light keeps its position, and the next start leaves it off.
  Until the reader switches the light, the settings keep no switch, and the light starts at the position kept.
- **The light's warmth**, from 0 (all cool) to 100 (all warm), once the reader has set it on a device whose light has two colors ([The light](book-menu.md#the-light)).
  Until then the settings keep no warmth, and the light starts at the warmth the device gives it, which on the Metalio E-Ink 4 Plus is half.
  A device without such a light keeps the warmth that the settings hold.
- **The vibration**, on or off, once the reader has chosen ([The vibration](book-menu.md#the-vibration)).
  Until then the settings keep none, and the motor buzzes as the device starts it, which is on; a device without a motor keeps the choice.

## When the viewer reads and saves them

The viewer asks the session to read the card at startup and again on a retry.
[Reading progress](reading-progress.md) schedules saves and the viewer can request one immediately.

At startup the switcher passes `SavedBook()` to [the shelf](book-shelf.md), which finds the book where the card holds its EPUB at that path, without listing the folder or reading the settings again.
It opens that book, or shows it first in the library where `SleptInLibrary()` says that the device went to sleep there.
A retry from the library follows the same steps, even if the previous card's settings were readable.

The viewer looks up the saved family by its exact name within its role.
If the family is absent, it tries the first family of that role, then the first of the other role.
Saving a book or changing another setting on that device preserves the missing preference until the reader chooses another typeface.
The viewer saves a family name only once the reader has chosen a typeface.
Until then, as with an older card without a name, the viewer uses the first family of the saved role in whatever fonts image the device has.
The [face setting](face-setting.md) chooses the nearest available size for installed fonts.
The runtime trial can instead use a whole-pixel range for the body while keeping the installed faces for fallback.
The platform supplies the nominal pixels per inch for each [panel](devices.md#the-devices-it-runs-on) in `hw/devices.h`.
For example, a 30 px em at 217 ppi on an X4 asks for 41 px at 297 ppi on a Metalio E-Ink 4 Plus.
An alignment supplied by the application (`BN_BOOK_JUSTIFY` on the desktop) takes precedence for this run until the reader chooses an alignment.

`DeviceSettings` restores warmth first on a light with two colors.
It then restores brightness, unless the reader left the light switched off.
In that case it turns off a light that started on and sets the level for the next switch on with `core::Light::SetToggleLevel()`.
It restores the vibration setting on devices with a motor.

Where the card has no settings, or neither of the file's slots is whole, the switcher opens the library.
The viewer defaults to the serif, left alignment, and the size nearest 30 pixels.
It logs the settings it read: `book: its settings are read: 22 px at 217 ppi, the sans, justified; asleep, the cover`, followed by `; margin 20 px` when a margin is set, `; the light at 50` where they keep the light, with `, switched off` after it where the reader left the light off, `; the light's warmth at 30` where they keep its warmth, and `; vibration off` or `; vibration on` where they keep the vibration.

Where the viewer cannot read the settings as it starts, because the card is out or fails to read them, it starts in the same way and logs why: `book: the viewer could not read its settings (failed)`.
It waits to save settings until it can read them, the reader chooses a book in the library, or the reader changes a setting in the menu.
Once the reader puts the card back and presses Confirm or taps the retry note, the viewer tries to read the settings again.
The switcher then opens the saved book if it finds it, or shows the library.

The menu and the device's key report each successful switch to `DeviceSettings`.
A hardware fault can leave the light at zero, so the session never infers a switch from the level at save time.
When the light comes on, `DeviceSettings` retains the exact slider position if it gives that level, or takes the nearest position otherwise.
Switching off leaves the position alone.
Once the settings keep a switch, moving the brightness slider to zero sets it to off and moving it above zero sets it to on.

The viewer saves the settings when it saves the open book's place ([Where a book was left](book-viewer.md#where-a-book-was-left)), half a second after a page has been shown, before the panel goes to sleep, and before another book opens.
Switching the light takes effect immediately and schedules no extra save.
The [settings beside the library](screens.md#the-settings-beside-the-library) call `SettingsSession::SavePending()` while the panel shows a choice made there.
Before the library or those settings sleep, the switcher calls `SaveAsleepInLibrary()`.
It saves a switch made there or retries a failed write, including the first save of a book, and records that the device sleeps in the library, and in which part of the book the reader is, if the settings name a book.
The next save of a book clears both, so a sleep in the library costs one write then and one after the next book opens, and a second sleep there without a book in between costs none.
The session uses the book and text settings the keeper last read or tried to save on this card.
On a card without settings it saves nothing until the reader makes a choice.
It then saves a record that names no book and has the text settings that a start without a record has, so the next start opens the library with that choice in force.
The keeper skips the write if nothing has changed since a successful read or save.
It logs the time a successful save took or the reason a write failed.
After a failure it retries at the next save.
Until the session reads a record, gets a book to save, or has a choice of the reader's, it leaves the card alone.
On a library retry the viewer discards the old book and cached settings before it reads the card again, preserving any alignment and margin the application supplied for this run.
On a tour the viewer neither reads nor saves the settings, so that every tour is the same.

## The file

The file is `/.biblionaut/settings` (`kSettingsPath`, `books/card_paths.h`), a slot file ([Storage](storage.md)): two slots of 512 bytes written in turn, so that a power loss while the settings are being saved loses that change and no other.
A slot holds:

| Offset | Bytes | What |
|---|---|---|
| 0 | 4 | `BNST` |
| 4 | 2 | the version of the format, 2 |
| 6 | 2 | zeros |
| 8 | 4 | a sequence number, one more with every save |
| 12 | 1 | reserved |
| 13 | 1 | the typeface: 0 the serif, 1 the sans |
| 14 | 1 | the alignment: 0 left, 1 as in the book, 2 justified |
| 15 | 1 | the sleep screen: 0 the book's cover, 1 a band over the page, 2 a plain page |
| 16 | 2 | how many bytes the open book's path has, 0 for none |
| 18 | 255 | the open book's path, without a terminator, then zeros |
| 273 | 1 | the light's position plus one, 1 to 101; 0 for none kept |
| 274 | 1 | the vibration: 1 off, 2 on; 0 for none kept |
| 275 | 1 | the light's warmth plus one, 1 to 101; 0 for none kept |
| 276 | 2 | the page margin in pixels plus one, or 0 for the application default |
| 278 | 1 | the light's switch: 1 off, 2 on; 0 for none kept |
| 279 | 1 | length of the family name in bytes, zero for no name |
| 280 | 46 | UTF-8 family name padded with zeros |
| 326 | 2 | chosen pixels per em |
| 328 | 2 | pixels per inch of the panel at the time of the choice |
| 330 | 1 | 1 if the device went to sleep in the library, 0 if not |
| 331 | 1 | how many bytes the title at 332 has, 0 for none |
| 332 | 120 | the title of the part of the open book that the reader was in then, in UTF-8, then zeros |
| 452 | 56 | zeros |
| 508 | 4 | a CRC-32 of the 508 bytes before it |

Numbers are little-endian.
If either size field is zero, the viewer uses the default size and the log omits the size.
The reader ignores the old font list index at byte 12.
On the first run with an older card, choose the size again if necessary.
The other settings and book path still apply.
Version 2 uses reserved bytes for vibration, warmth, margins, the light's switch, the sleep in the library, and the title of the part.
Older firmware ignores unknown fields when reading and writes zeros in their place.
A zero field means no preference, so a saved margin of zero pixels uses the value 1.
The viewer ignores a margin above 16,383 pixels, the maximum for a panel with 16-bit dimensions.
So the bytes need no new version, and no reader loses the settings on their card to them.
`SettingsFile` occupies 1,156 bytes on the device, which hold the slot of the settings it reads or saves and the slot file's own slot and small buffer, and allocates no other memory; its code occupies 1,180 bytes of flash (both measured with the firmware compiler).
Whatever bytes the file holds, reading it ends in a status: `kOk` with the settings, `kNone` when there is no file or neither slot is whole, and `kStoreFailed` with the storage error.
The reader ignores the family name if the role is unknown or the name is invalid or too long.
Older readers ignore the new fields and clear them when saving.
A whole slot that names another typeface reads as the serif, another alignment as left, another sleep screen as the cover, a path longer than 255 bytes as no book, a light's byte above 101 as no light, a vibration's byte above 2 as none kept, a warmth's byte above 101 as no warmth, a switch's byte above 2 as none kept, a library's byte above 1 as no sleep there, and a title longer than 120 bytes as no title.

## Tests

Its unit tests (`tests/unit/reader/settings_file_test.cpp`) write and read files on a simulated card and check their bytes one field at a time, with zlib's CRC-32.
They cover each typeface, alignment, and sleep screen, a path of the most bytes and none, no light and the light at 0, 1, and 100, no vibration, off, and on, no warmth and the warmth at 0, 1, and 100, no switch of the light, off, and on, a sleep in the library and none, a title of the part of the most bytes, a longer one, and none, a slot that names an unknown typeface, alignment, or sleep screen, too long a path, a light or a warmth past 100 or an unknown vibration, switch, or byte for the library, too long a title, a damaged newer slot, a file that is not the settings, a place file, and a failed read.
The slot file's own tests (`tests/unit/core/slot_file_test.cpp`) and the place file's ([Where a book was left](place-file.md)) cover the two slots: each save, damaged slots, sequence numbers that wrap, and a power loss at every change.

The session tests (`tests/unit/reader/settings_session_test.cpp`) cover restoring the light, keeping the position when the light is off, and recording the switches reported by the key and menu.
They cover the sleep screen, warmth, vibration, limited font sizes, and temporary alignment and margin overrides across cards.
They check that a sleep in the library is saved once, and only where the settings name a book, that the title of the part goes with it, and that the next save of a book clears both.
They also check that the keeper skips unchanged settings, protects a card it could not read, retries failed writes before the library sleeps, and drops pending changes when the card changes.

The tests of the device's settings in a menu (`tests/unit/reader/device_menu_test.cpp`) use a screen that is not the book viewer, with a list of these settings alone.
They check the rows for each device, that each choice takes effect and opens its list on the choice in force, that the light's page shows an adjustment at once and keeps it only once the reader has left it, and that a key that switches the light moves the rows and the slider.

The viewer's tests (`tests/unit/reader/book_viewer_settings_test.cpp`) cover a start in the kept book, size, typeface, and alignment; a save only when the settings change; an alignment that the application chose, which is not saved; a kept book that is gone; the light kept, set as the viewer starts, and kept on a device without one; a light that the reader switched off, in the menu or while the library shows, which stays off at the next start and comes on again at the position kept; the light's warmth and the vibration likewise; a tour; a card with no settings or one that fails to read them; and a start with the card out or one that fails to read them, after which the viewer reads them once the card is back, and saves nothing over them until the reader chooses a book or changes a setting.
`e2e.BookViewer` checks on the desktop that the run after the one that chose another size in the menu starts in that size, where the book was left.

The fuzz target `settings_file` ([Fuzzing](fuzzing.md)) reads arbitrary bytes as the file, saves settings over it, and reads them again.
