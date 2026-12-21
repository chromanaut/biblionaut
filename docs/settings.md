# The reader's settings

`reader/settings_file.h` keeps the reader's settings on the card, so that the [book viewer](book-viewer.md) starts as it was left: in the book it had open, in the same size, typeface and alignment.
A start after the device has slept is a fresh start, so without the settings every wake would return to the library.

## What the settings keep

- **The open book**, as its EPUB's path on the card, such as `/books/Dune.epub`.
- **The size**, as its position in the fonts image's list of sizes, not in pixels.
  An image made for a denser panel can scale the same list of sizes, so the same position is about the same size on the page, and a card moved between two devices keeps it.
  If the image has fewer sizes, the viewer uses the largest available size and keeps the saved position until the reader chooses a size.
- **The typeface**, the serif or the sans.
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

The viewer decides when to read the settings and applies the reading choices.
[Reading progress](reading-progress.md) schedules saves and the viewer can request one immediately.
`SettingsKeeper` (`reader/settings_keeper.h`) restores the light and decides whether a save is safe and whether anything has changed.

At startup the shell passes `SavedBook()` to [the shelf](book-shelf.md), which finds the book where the card holds its EPUB at that path, without listing the folder or reading the settings again.
A retry from the library follows the same steps, even if the previous card's settings were readable.

The settings affect startup in the following ways.

- it lays out text in the kept typeface, or in the other one if the fonts image has no face for the kept one;
- it lays out text at the kept size's position, or at the image's largest size if the image has fewer sizes;
- it aligns text as kept, unless the application chose an alignment (on the desktop, `BN_BOOK_JUSTIFY`), which wins for that run, while the settings keep their own until the reader chooses an alignment in the menu;
- the keeper sets the light to the kept warmth and then to the kept position, on a device with a light, the warmth only where the light has two colors;
- where the reader left the light switched off, the keeper leaves the light off, or turns it off on a device that starts it on, and has the light come on again at the kept position (`core::Light::SetToggleLevel()`);
- it turns the vibration on or off as kept, on a device with a vibration motor;
- and the shell opens the saved book if the card still has it, or the [library](screens.md#the-library) otherwise.

Where the card has no settings, or neither of the file's slots is whole, the shell opens the library.
The viewer defaults to the serif, left alignment and the size nearest 30 pixels.
It logs the settings it read: `book: its settings are read: size 1 of the image's, the sans, justified; asleep, the cover`, followed by `; margin 20 px` when a margin is set, `; the light at 50` where they keep the light, with `, switched off` after it where the reader left the light off, `; the light's warmth at 30` where they keep its warmth, and `; vibration off` or `; vibration on` where they keep the vibration.

Where the viewer cannot read the settings as it starts, because the card is out or fails to read them, it starts in the same way and logs why: `book: the viewer could not read its settings (failed)`.
It waits to save settings until it can read them, the reader chooses a book in the library, or the reader changes a setting in the menu.
Once the reader puts the card back and presses Confirm or taps the retry note, the viewer tries to read the settings again.
The shell then opens the saved book if it finds it, or shows the library.

The menu and the device's key report each successful switch to the keeper.
A hardware fault can leave the light at zero, so the keeper never infers a switch from the level at save time.
When the light comes on, the keeper retains the exact slider position if it gives that level, or takes the nearest position otherwise.
Switching off leaves the position alone.
Once the settings keep a switch, moving the brightness slider to zero sets it to off and moving it above zero sets it to on.

The viewer saves the settings when it saves the open book's place ([Where a book was left](book-viewer.md#where-a-book-was-left)), half a second after a page has been shown, before the panel goes to sleep, and before another book opens.
Switching the light waits for the next save.
Before the library sleeps, the shell calls `SettingsKeeper::SavePending()` to save a switch made there or retry a failed write, including the first save of a book.
The keeper uses the book and text settings it last read or tried to save on this card.
It skips the write if nothing has changed since a successful read or save.
It logs that it saved them and how long saving took, or why it could not, and then tries again at the next save.
With no book chosen, it saves nothing.
On a library retry the viewer discards the old book and cached settings before it reads the card again, preserving any alignment the application supplied for this run.
On a tour the viewer neither reads nor saves the settings, so that every tour is the same.

## The file

The file is `/.biblionaut/settings` (`kSettingsPath`, `reader/card_paths.h`), a slot file ([Storage](storage.md)): two slots of 512 bytes written in turn, so that a power loss while the settings are being saved loses that change and no other.
A slot holds:

| Offset | Bytes | What |
|---|---|---|
| 0 | 4 | `BNST` |
| 4 | 2 | the version of the format, 2 |
| 6 | 2 | zeros |
| 8 | 4 | a sequence number, one more with every save |
| 12 | 1 | the size's position in the fonts image's list of sizes, 0 for the first |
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
| 279 | 229 | zeros |
| 508 | 4 | a CRC-32 of the 508 bytes before it |

Numbers are little-endian.
Version 2 uses reserved bytes for vibration, warmth, margins and the light's switch.
Older firmware ignores unknown fields when reading and writes zeros in their place.
A zero field means no preference, so a saved margin of zero pixels uses the value 1.
The viewer ignores a margin above 16,383 pixels, the maximum for a panel with 16-bit dimensions.
So the bytes need no new version, and no reader loses the settings on their card to them.
`SettingsFile` occupies 1,156 bytes on the device, which hold the slot of the settings it reads or saves and the slot file's own slot and small buffer, and allocates no other memory; its code occupies 1,542 bytes of flash (both measured with the firmware compiler).
Whatever bytes the file holds, reading it ends in a status: `kOk` with the settings, `kNone` when there is no file or neither slot is whole, and `kStoreFailed` with the storage error.
A whole slot that names another typeface reads as the serif, another alignment as left, another sleep screen as the cover, a path longer than 255 bytes as no book, a light's byte above 101 as no light, a vibration's byte above 2 as none kept, a warmth's byte above 101 as no warmth, and a switch's byte above 2 as none kept.

## Tests

Its unit tests (`tests/unit/reader/settings_file_test.cpp`) write and read files on a simulated card and check their bytes one field at a time, with zlib's CRC-32.
They cover each typeface, alignment and sleep screen, a path of the most bytes and none, no light and the light at 0, 1 and 100, no vibration, off and on, no warmth and the warmth at 0, 1 and 100, no switch of the light, off and on, a slot that names an unknown typeface, alignment or sleep screen, too long a path, a light or a warmth past 100 or an unknown vibration or switch, a damaged newer slot, a file that is not the settings, a place file, and a failed read.
The slot file's own tests (`tests/unit/core/slot_file_test.cpp`) and the place file's ([Where a book was left](place-file.md)) cover the two slots: each save, damaged slots, sequence numbers that wrap, and a power loss at every change.

The keeper's tests (`tests/unit/reader/settings_keeper_test.cpp`) cover restoring the light, keeping the position when the light is off, and recording the switches reported by the key and menu.
They cover the sleep screen, warmth, vibration and a temporary alignment override.
They also check that the keeper skips unchanged settings, protects a card it could not read, retries failed writes before the library sleeps and drops pending changes when the card changes.

The viewer's tests (`tests/unit/reader/book_viewer_settings_test.cpp`) cover a start in the kept book, size, typeface and alignment; a save only when the settings change; an alignment that the application chose, which is not saved; a kept book that is gone; the light kept, set as the viewer starts, and kept on a device without one; a light that the reader switched off, in the menu or while the library shows, which stays off at the next start and comes on again at the position kept; the light's warmth and the vibration likewise; a tour; a card with no settings or one that fails to read them; and a start with the card out or one that fails to read them, after which the viewer reads them once the card is back, and saves nothing over them until the reader chooses a book or changes a setting.
`e2e.BookViewer` checks on the desktop that the run after the one that chose another size in the menu starts in that size, where the book was left.

The fuzz target `settings_file` ([Fuzzing](fuzzing.md)) reads arbitrary bytes as the file, saves settings over it and reads them again.
