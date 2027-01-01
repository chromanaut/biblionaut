# The reader's settings

The firmware saves the open book and the reader's choices on the card, in `/.biblionaut/settings`.
The device restarts when it wakes, so the [book viewer](book-viewer.md) needs these settings to continue the same book with the same choices.

## Responsibilities

| Part | Work |
|---|---|
| `ReaderSettings` in `settings/reader_settings.h` | one complete record, which also has settings for hardware that this device does not have |
| `SettingsFile` in `settings/settings_file.h` | reads and writes the file |
| `SettingsKeeper` in `settings/settings_keeper.h` | keeps the last record, skips a write if nothing changed, and protects settings that it could not read |
| `SettingsSession` in `settings/settings_session.h` | combines the book, the text choices, and the device's settings into a record |
| `DeviceSettings` in `settings/device_settings.h` | controls the light and the vibration motor, and keeps the choices for them and for the sleep screen |
| `DeviceMenu` in `settings/device_menu.h` | shows the device's settings in the menu of any screen |
| [Book menu](book-menu.md) | shows the choices for the text |

The [screen switcher](screens.md#the-screen-switcher) has one `SettingsSession` for the book viewer and the library.
A menu changes a setting through `DeviceSettings` or the viewer, and never accesses the card itself.

## The device's settings in a menu

`reader::DeviceMenu` provides the rows and the lists for the sleep screen, the front light, the vibration, Sleep, and the clock, and applies the reader's choices.
The [book menu](book-menu.md#its-lists) and the [settings beside the library](screens.md#the-settings-beside-the-library) both use it, so they name and change these settings in the same way.
Only the settings beside the library have the clock.

A screen has a [menu with pages of controls](controls.md#a-menu-with-pages-of-controls), and connects it to `DeviceMenu`:

- **Lists.**
  The screen forwards each `ui::MenuSource` call about a list to `DeviceMenu` if `DeviceMenu::Has()` is true for that list.
  The list `kSettings` has a row for each setting that the device has.
  The screen can show `kSettings` as a list, or add its rows to another list.
  Sleep and then Date and time are the last rows, so that a screen can put them elsewhere or leave them out (`DeviceMenu::EndRows()`).
- **[Date and time](wall-clock.md#setting-the-clock).**
  The screen calls `Open()` when it opens the menu, and `Entered()` when the reader enters a list.
  `ClockMenu` then copies the clock's time, and the reader changes the copy.
  Only **Set clock** writes the time to the clock chip.
  `DeviceSettings` passes the new time to the book viewer, which uses it for [daily reading](reading-stats.md#daily-reading).
- **Sleep.**
  Only the T5 and the PaperS3 have this row, because their firmware cannot read the power key (`DeviceSettings::OfferSleep()`).
  The screen switcher passes the reader's request to the application (`TakeSleepRequest()`).
  The application puts the device to sleep only if it can confirm that there is no USB power, so the row shows "On battery only".
- **The light's page.**
  The Light row opens a [page of controls](controls.md#a-page-of-controls-on-a-screen), and its switch calls `Toggle()`.
  The screen receives each change there in `ControlMenuSource::PageDid()`, and passes it to `SetLight()`.
  The light follows the reader's finger, but `DeviceSettings` keeps the new position only when the finger lifts.
- **The key for the light.**
  A key can switch the light while the menu is open.
  The screen calls `SyncLight()` while it shows the rows or the light's page, and draws the menu again if the function returns true.

`DeviceMenu` creates the text of each row when the drawer requests it, so a long list, such as the years, needs no memory.

## The contents of the settings

- **The open book**, as the path of its EPUB on the card, such as `/books/Dune.epub`.
- **A flag for sleep in the library**, or in Settings or Stats beside it.
  If it is set, the next start shows the library ([Waking in the library](screens.md#waking-in-the-library)).
- **The library's page** before that sleep, and the row of the mark ([Returning to a page](screens.md#returning-to-a-page)).
- **The title of the part of the book**, such as a chapter, that the reader was in when the device went to sleep in the library.
  The library shows it in the book's row.
  `SetPart()` cuts a title that is longer than `kMostPartBytes`.
- **The size**, in pixels per em, and the density of the panel on which the reader chose it.
  Together they give the physical size of an em.
  On another device, the session converts it to that panel's density (`hw/devices.h`), so the text has about the same physical size.
  For example, 30 px at the X4's 217 ppi becomes 41 px at the 297 ppi of the Metalio E-Ink 4 Plus.
  The viewer uses the nearest size that it can show ([Face setting](face-setting.md)), but the setting changes only when the reader chooses another size.
- **The typeface**: serif or sans, and the name of the family.
- **The margin**, in pixels.
  On a smaller panel, the viewer limits the margin, but does not change the setting.
- **The alignment**: left, as in the book, or justified.
- **The sleep screen**: the book's cover, a band over the page, or a plain page ([Going to sleep](book-viewer.md#going-to-sleep)).
- **The light**: its position, whether it is on, and its warmth ([The light](book-menu.md#the-light)).
- **The vibration**, on or off ([The vibration](book-menu.md#the-vibration)).

The size, the family name, the margin, the light, and the vibration have no value until the reader chooses one.
Until then, the device uses its own default.
A device without the hardware for a setting keeps the saved value, so the reader can move a card between devices without losing it.

## When the viewer reads and saves them

### At startup

The viewer makes the session read the card at startup, and again when the reader retries the card.
The switcher then looks for `SavedBook()` on the card.
It opens that book, or shows it first in the library if `SleptInLibrary()` is true.
If the card has no settings, or the book is gone, the switcher opens the library.

If the device's fonts have no family with the saved name, the viewer uses the first family of the saved role, or else the first of the other role.
It saves a family name only after the reader has chosen a typeface.
The settings therefore keep the name of a family that is missing from this device's fonts, and never record a default as a choice.

`DeviceSettings` sets the warmth before the brightness, so that the light does not come on in the wrong color.
If the reader left the light off, `DeviceSettings` keeps it off, and sets the level for the next switch with `core::Light::SetToggleLevel()`.

A line in the log lists the reader's choices, except the name of the family, and omits those that have no value:

```
book: its settings are read: 22 px at 217 ppi, the sans, justified; asleep, the cover
```

### If the card fails

If the viewer cannot read the settings, it starts with the defaults, and logs the reason, such as `book: the viewer could not read its settings (failed)`.
It saves nothing until it has read them, or until the reader changes a setting or chooses a book in the library.
So a failed read cannot replace the reader's settings with defaults.
When the reader inserts the card and retries, the session discards the settings that it read before, and reads the card again.

If a write fails, the keeper tries again at the next save.

### Saves

The viewer saves the settings with the [reading position](reading-progress.md).
The keeper compares the record with the last one, and writes only if it differs.

The menus and the light's key report each switch of the light to `DeviceSettings`.
The light changes immediately, but the card receives the new state only with the next save.
The session never reads the light's level to find out whether the reader switched it off, because a hardware fault can also set the level to zero.
If the viewer could not read the settings, switching the light does not allow a save to replace them.

While the library is open, no save of a reading position is due, so other calls save the settings:

- The settings beside the library call `SavePending()` after a choice there.
- Before the device sleeps in the library, Settings, or Stats, the switcher calls `SaveAsleepInLibrary()`.
  If the settings name a book, this also saves the flag for sleep in the library, the library's page, and the part of the book.
  The next save from the book viewer clears all three.
  If the settings name no book, the next start shows the library's first page.

If the card has no settings yet, these functions save nothing until the reader makes a choice.
The record then names no book, so the next start opens the library.

The application can set an alignment or a margin for a test, such as the alignment with `BN_BOOK_JUSTIFY` on the desktop.
Such a value applies until the reader chooses another, and the session does not save it.
On a [tour](book-tour.md), the viewer neither reads nor saves the settings.

## The file

The file is a [slot file](storage.md): two slots of 512 bytes, which the firmware writes alternately, so that a power failure during a save loses only that change.
Numbers are little-endian.

| Offset | Bytes | Field |
|---|---|---|
| 0 | 4 | `BNST` |
| 4 | 2 | Format version, 2 |
| 6 | 2 | Zeros |
| 8 | 4 | Sequence number, one more with every save |
| 12 | 1 | Reserved. Older firmware wrote the size's position in a list here. |
| 13 | 1 | Typeface: 0 serif, 1 sans |
| 14 | 1 | Alignment: 0 left, 1 as in the book, 2 justified |
| 15 | 1 | Sleep screen: 0 the book's cover, 1 a band over the page, 2 a plain page |
| 16 | 2 | Length of the open book's path, or 0 for no book |
| 18 | 255 | The path, without a terminator, then zeros |
| 273 | 1 | Light's position plus one, 1 to 101, or 0 for none |
| 274 | 1 | Vibration: 0 none, 1 off, 2 on |
| 275 | 1 | Light's warmth plus one, 1 to 101, or 0 for none |
| 276 | 2 | Margin in pixels plus one, or 0 for none |
| 278 | 1 | Light's switch: 0 none, 1 off, 2 on |
| 279 | 1 | Length of the family name, or 0 for none |
| 280 | 46 | The family name in UTF-8, then zeros |
| 326 | 2 | Size in pixels per em, or 0 for none |
| 328 | 2 | Pixels per inch of the panel on which the reader chose the size, or 0 for none |
| 330 | 1 | 1 if the device went to sleep in the library, otherwise 0 |
| 331 | 1 | Length of the title at 332, or 0 for none |
| 332 | 120 | Title of the part of the book, in UTF-8, then zeros |
| 452 | 4 | Number, in the [library's order](library-index.md#the-order-of-the-books), of the first book of the library's page |
| 456 | 4 | CRC-32 of that book's name |
| 460 | 1 | Row of the mark on that page, from 0 |
| 461 | 1 | Length of the name at 462, or 0 for the library's first page |
| 462 | 40 | First bytes of that book's name, then zeros |
| 502 | 6 | Zeros |
| 508 | 4 | CRC-32 of the preceding 508 bytes |

Older firmware with the same version does not know the fields after offset 273.
It ignores them when it reads the file, and writes zeros in their place.
For this reason, zero means "none" in each of these fields, and a new field needs no new version.
A new version would lose the settings on every card.

`SettingsFile` accepts any bytes.
It returns `kNone` if there is no file or no whole slot, and `kStoreFailed` if the card failed.
In a whole slot, each field with an invalid value reads as its default, and the other fields still apply.
A family name also needs a valid typeface at offset 13.

## Tests

- `tests/unit/reader/settings_file_test.cpp` checks each field of the file, invalid values, and damaged slots.
  The fuzz target `settings_file` ([Fuzzing](fuzzing.md)) reads arbitrary bytes, and saves settings over them.
- `tests/unit/reader/settings_session_test.cpp` checks what the session saves and when.
- `tests/unit/reader/device_menu_test.cpp` tests `DeviceMenu` in a screen that shows only the device's settings.
- `tests/unit/reader/book_viewer_settings_test.cpp` checks the viewer at startup, after each choice, and with a card that fails.
- `e2e.BookViewer` checks on the desktop that a second run begins with the size that the first run chose.
