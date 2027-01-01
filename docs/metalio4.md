# The Metalio E-Ink 4

Metalio's E-Ink 4 is a reader with a 3.97 in panel of 800 by 480, a touch panel, and four side keys: BOOT, two volume keys, and a power key.
Its board has an ESP32-S3, 16 MB of flash, 8 MB of PSRAM, a battery, and a card slot.
It is not the [E-Ink 4 Plus](metalio4plus.md), which has another chip and a panel of another kind.
`tools/idf --board metalio4` builds its firmware ([Other boards](building.md#other-boards)), and its code is in `hw/metalio4`.

The firmware drives the panel, the card, the keys, the touch panel, the vibration motor, the diagnostic stream, crash reports, and the fonts partition.
It reads the battery gauge, and it can switch the device off.
[What the firmware does not drive](#what-the-firmware-does-not-drive) lists the other parts.

The maker publishes no schematic.
The pins and parts in this document come from the maker's firmware for the board and from FreeInk's notes on it (`THIRD_PARTY.md`).
They were checked against the [startup report](#the-startup-report) of this project's firmware on a device.

## Try the desktop simulator

After [building the window](panel-and-buttons.md#a-window-on-the-desktop), run the E-Ink 4:

```
BN_DEVICE=metalio4 ./build/window/app/desktop/biblionaut-desktop --window
```

Click or drag on the page to simulate a finger.
On the device, three keys are drawn on the glass below the page.
The window shows them there as the buttons that they represent: Back for Home, Up for Previous, and Down for Next.
On the right edge, at approximate places, the window has the volume keys as Up and Down, and Power below them.
The window has no key for BOOT, so swipe down from the top of the page to open the menu.

The simulated panel uses the times measured on a device ([Desktop simulation](panel-and-buttons.md#desktop-simulation)).
The simulated motor only stores whether its buzz is on, so that the book menu has its Vibration item.

## The board's parts

On I2C (GPIO 41 for data, 42 for the clock):

| Address | Part | What the firmware does with it |
|---|---|---|
| 0x20 | TCA9555 expander | Uses it to detect the board, to switch the rails, and to read the volume keys |
| 0x51 | PCF8563 clock | Uses it to detect the board, and to keep the date and the time ([The clock](wall-clock.md)) |
| 0x55 | BQ27220 battery gauge | Uses it to read the battery ([Power](#power)) |
| 0x6B | CX25601N charger, on newer boards | Reads three of its registers once, for the startup report |
| 0x15 | CST816S touch controller | Reads it every 5 ms for touch ([The keys and the touch panel](#the-keys-and-the-touch-panel)) |
| 0x19 | SC7A20H motion sensor | Reads its WHO_AM_I register once, for the startup report |

The expander's lines, as the maker's firmware names them:

| Line | What it is |
|---|---|
| P00 | Selects what the USB socket reaches: the chip while it is high, a camera while it is low |
| P01, P04 | The amplifier's route, and its power |
| P05 | The power of the panel and the card |
| P06 | The main rail: the modem, the Bluetooth audio module, and the vibration motor |
| P07, P10 | Volume down and volume up, low while a key is down |
| P11 | The touch controller's reset, low to reset |
| P13 | The pulses that switch the board off |
| P14 | The motion sensor's interrupt |

**Never drive P00 low**: no computer can then reach the chip to flash it.
The firmware never changes this line.

The expander keeps its registers while the processor restarts, so its lines start as the previous firmware left them.

On other pins:

| GPIO | What it is |
|---|---|
| 0 | BOOT, low while the key is down |
| 1 | The touch controller's interrupt |
| 3 | The power key, low while it is down |
| 44 | The vibration motor, which runs while the pin is high and the main rail is on |
| 38, 40, 39, 46 | The card: CLK, CMD, D0, and DAT3 ([The card](#the-card)) |
| 14, 8, 45, 13, 18, 9 | The panel's SPI bus: the clock, data, select, data or command, reset, and BUSY ([The panel](#the-panel)) |

## Detecting the board

The firmware checks that it is running in an E-Ink 4 before it drives anything (`kMetalio4Board.Found()`, `hw/metalio4/board.h`).
This matters on a PaperS3, which has its I2C bus on the same two pins and a clock at the same address.
A PaperS3 uses GPIO46, a card pin of the E-Ink 4, to switch on its panel's high voltages.

The firmware looks twice, 2 ms apart, for the expander and the clock: the expander's configuration must be readable, and the clock's seconds must be a valid BCD number.
If a look fails, it frees the bus and [looks again](building.md#other-boards), up to three more times.

When the firmware finds the board, it makes these changes, and changes no other line of the expander:

- It stops the vibration motor, which would otherwise keep running after a restart in the middle of a buzz.
- It switches the amplifier off (P04).
- It switches the power of the panel and the card on (P05).
- It switches the main rail off (P06), because it uses only the motor on that rail.
  With the rail off, every part on the I2C bus still answers, and the card still reads.

It sets the three lines of the expander in one write, and tries up to three times.
If every write fails, it logs the failure, and the panel and the card may have no power.

## The panel

The panel is 800 by 480 at 235 pixels to the inch, on an SSD1677 controller.
The X4's panel has the same controller, and one driver drives both (`hw/parts/ssd1677.h`, [The panel's two planes](panel-and-buttons.md#the-panels-two-planes)).
`hw/metalio4/display.cpp` supplies this panel's values and waveforms, and sets up the panel's own SPI bus.
The controller drives a refresh by itself and [signals the end on BUSY](architecture.md#panel-interrupts-and-other-shared-state).

The bus runs at 20 MHz, the fastest rate for writing in the controller's datasheet, and twice the rate of the maker's firmware.
The maker's list of pins swaps data-or-command and reset compared with its code.
The firmware uses the code's pins, GPIO13 and GPIO18, with which the controller accepts writes and returns them when read.

The panel's maker stored no waveforms in the controller.
On a device, a refresh with the controller's own waveform ends after 84 ms and drives nothing.
So the driver sends a waveform and its voltages before every refresh, as the maker's firmware does:

- **A full refresh** uses the maker's table for a full update.
  It drives every pixel to the opposite of its new color and then to its new color, for 20 frames each at 50 frames a second.
- **A half refresh** is the same refresh, because the maker's firmware has no shorter refresh that flashes.
- **A fast refresh** uses this project's own table.
  It drives a pixel that changes for 13 frames, as the maker's table for a partial update does, and does not drive a pixel that stays white.
  It drives a pixel that stays black toward black for the last 4 of those frames (`kFastBlackFrames`), at the full voltage.
  The planes hold a gray pixel as black, so these frames also drive the grays of the previous page back to black.
  The maker's table drives such a pixel at a lower voltage, and letters then had light spots on a device.
- **The gray pass** uses this project's own table, at the voltages of the maker's firmware ([The grays](#the-grays)).

The driver also sends the maker's display options when it sets up the panel.
They make the controller swap the roles of its two planes after every fast refresh, which the X4's controller does by itself.
With them, the [plane check](panel-and-buttons.md#the-panels-two-planes) on a device found both planes as `hw::PlanePanel` expects.
Without them, the old-image plane still held the previous image after a fast refresh, instead of the image shown.

These times were measured on a device, from the trace, starting with the drive voltages off unless the table says otherwise:

| What | Time |
|---|---|
| Starting the panel | 71 ms |
| Writing one plane of a page, as 30 writes of 20 rows each | 26 ms |
| A full or half refresh | 871 ms, or 1,018 ms with the switch-off after it |
| A fast refresh | 338 ms |
| The gray pass, with the switch-off after it | 208 ms with the voltages already on; 288 ms with them off, by calculation |
| Switching the voltages off | 138 ms |

On a device, a series of text pages drawn with fast refreshes has even letters and a dark enough black.
Two things are untested: whether a full refresh leaves traces of the previous page, and the controller's deep sleep.

### The grays

The gray pass drives a black pixel toward white for 8 frames for dark gray (`kDarkGrayFrames`), and for 14 frames for light gray (`kLightGrayFrames`).
A frame lasts 5 ms.
The maker's table, which is also the X4's, uses 6 and 9 frames with pauses between them.
On this panel, it made both grays so dark that a book's cover lost most of its detail.

The frame counts come from a phone's photograph of patches, next to an E-Ink 4 Plus that showed a cover.
A trial firmware drove each patch for a different number of frames, without a pause.
Each brightness is a rough share of the white beside the patch:

| Frames toward white | Brightness |
|---|---|
| 0 (black) | 7% |
| The maker's dark gray | 16% |
| The maker's light gray | 26% |
| 9 | 34% |
| 12 | 53 to 63% |
| 15 to 26 | 84 to 97% |
| 31 or more | 94% or more |

The counts are between the measured ones, to match the grays of the E-Ink 4 Plus, at about 25% and 80% in the same photograph.
Between 9 and 15 frames, a few frames make a large difference, and patches look slightly grainy.

## The keys and the touch panel

A timer reads the keys and the touch panel every 5 ms (`hw/metalio4/input.cpp`).

| Input | Button | On a page of a book |
|---|---|---|
| BOOT (GPIO0) | Menu | Click to open the menu |
| Volume up | Up | The previous page |
| Volume down | Down | The next page |
| The power key | Power | Hold to sleep |
| Home, drawn below the page on the left | Back | Back |
| Previous, drawn below the page in the middle | Up | The previous page |
| Next, drawn below the page on the right | Down | The next page |

The keys on the case are on its right side: BOOT at the top, then the volume keys, and then the power key.
The timer reads the volume keys from the expander, and the chip's pull-ups hold the power key and BOOT high.

BOOT opens the menu on release after a press of any length, because the board has no light for a long press to toggle.
The timer waits for two matching readings of BOOT, and ignores a press held through startup (`hw/debounced_menu_key.h`).

On the page, touch works as on the T5 and the PaperS3 (`hw::TouchTrail`).
Tap the left third for the previous page, and anywhere else for the next page.
Swipe down from the top edge to open the [book menu](book-viewer.md), and then tap an item or Back, or drag a slider.

The CST816S reports one finger in the page's reading orientation: x runs across the page to 480, and y down it to 800 (`hw/metalio4/touch.h`).
Its report has the layout of the E-Ink 4 Plus's FT6336U, and `hw/parts/point_touch.h` reads both.

The controller reports a finger on a drawn key as a fixed point below the page, at y 900: Home at x 80, Previous at x 400, and Next at x 240.
The order of the points differs from the order of the keys: Previous, the middle key, has the largest x.
A finger that lands within 30 of a key's point holds that key until it lifts (`hw/drawn_key_touch.h`).
Sliding between the page and the keys starts no other action.

On a device, the controller answers every reading, whether or not a finger is on the panel.
A finger has lifted once the readings have shown none for 30 ms, or the controller has not answered for 100 ms (`hw/touch_contact.h`).
The timer ignores the glass until the panel shows the first page ([Touches as the device starts](panel-and-buttons.md#touches-as-the-device-starts)).

When the input starts, it resets the controller by holding the expander's P11 low for 10 ms.
The maker's firmware puts the controller into a sleep that only a reset ends.
The firmware does not use the controller's interrupt (GPIO1).

## The vibration motor

When a finger lands on the page or on a drawn key, the motor buzzes once, as on the [E-Ink 4 Plus](metalio4plus.md#the-vibration-motor).
The keys on the case do not buzz it.
Vibration in the book viewer's menu turns the buzz off and on ([The vibration](book-menu.md#the-vibration)).

The motor is on the main rail, which also powers the modem and the Bluetooth audio module.
The firmware does not use these two, so it switches the rail on only for the buzz (`SetMetalio4Motor()`, `hw/metalio4/board.h`).
It raises P06 and then GPIO44, and at the end of the buzz it lowers GPIO44 and then P06.
On a device, the motor starts immediately, although the firmware does not wait after it switches the rail on.

The timer starts the motor at the reading that first finds the finger, and stops it at the first reading after `kTouchBuzzUs` (28 ms) (`hw/motor_pulse.h`).
If a write to the expander fails, the timer lowers GPIO44.
It then tries to switch the rail off at each reading until it succeeds, even if the reader turned the buzz off.

The pulses that [switch the board off](#power) need the rail on.
So once the firmware begins to switch the board off, the motor stays off and the rail stays on.

## The card

The card is wired for the S3's SDMMC host, with one data line.
The firmware drives it in SPI mode on the same wires, as on every board ([Storage](storage.md)).
CLK is the clock, CMD carries data to the card, D0 carries data from it, and DAT3 selects it (`hw/metalio4/card_bus.cpp`).
The chip's pull-up holds D0 high.
The maker's firmware treats GPIO46 (DAT3) as a pin that can only be an input, as on the ESP32-S2, but on the S3 it can also be an output.

On a device, the firmware started a 32 GB card at 20 MHz and read its FAT32 file system.
The [storage check](storage.md#the-storage-check), which writes to the card, has not run on this board.

## Power

`hw/metalio4/power.cpp` is the board's power port ([Power](power.md)).

**The battery.**
A BQ27220 gauge measures the voltage, the current, and the charge (`hw/parts/bq27220.h`).
The gauge counts a full battery as 3,000 mAh, TI's default, so its charge and its percentage may be wrong for this battery.
The application therefore counts the charge itself from the gauge's measurements, with an [estimated model](battery-calibration.md) of the battery ([How much charge is left](power.md#how-much-charge-is-left)).

**USB power.**
The port reads nothing that shows USB power directly.
It reports USB power while the gauge measures a current into the battery, or while the chip's USB unit finds a computer.
So it does not report a wall charger once the battery is full.

The application's loop checks for USB power in every turn.
The port reads the gauge at most four times a second, and returns the last result in between (`hw::SupplyPoll`, `hw/usb_supply.h`).
Before the device goes to sleep because [nobody uses it](power.md#sleep-when-nobody-uses-the-device), or because the reader chose Sleep, the port reads the gauge again.
If the gauge does not answer, the device stays awake, because it may be on a charger.
Holding Power still puts it to sleep.

**The charge.**
The port reports that the charge is done once the gauge has measured no current for 10 s and the battery reads at least 4,300 mV.
The firmware does not change the charger's settings, which come from the maker's firmware and charge the battery to 4.4 V.

**Switching off and sleep.**
The board's own switch keeps its power on.
To switch the device off, the port does what the maker's firmware does.
It switches both rails on, and sends pulses on the expander's P13, high for 100 ms and low for 100 ms, until the switch cuts the power.
The power key then starts the board again.
If the board is still on after 5 s, as it is while USB power keeps it on, the port puts the chip into deep sleep, which the power key ends.
The device also sleeps by switching off, as the X4 does ([The battery, and switching off](power.md#the-battery-and-switching-off)).

On USB power, the port instead keeps the chip awake, so that a computer can reach it (`hw/esp32/usb_wait.h`).
Holding the power key for 0.6 s then restarts the chip.
When USB power ends, the port switches the device off.

After a start from power-off on the battery, the power key must [stay down for 0.6 s](power.md#holding-power-to-start), or the firmware switches the device off again.

Switching off and sleep have not been tried on a device.

## Light sleep while reading

On its battery, the chip sleeps lightly while the book viewer waits for a press or a touch ([Light sleep while reading](power.md#light-sleep-while-reading)).
While the chip is awake, its clock stays at 240 MHz.
Light sleep works in the desktop's tests, but no E-Ink 4 has slept this way yet.

The chip wakes every 30 ms, and the timer then reads the keys and the touch panel once.
A tap or a press can therefore wait up to 30 ms longer than on a device that is awake.
The touch controller reports only the fingers on the glass at that moment, so the firmware can miss a touch shorter than 30 ms.
A finger on the glass, a key that is down or changing, and a buzz keep the chip awake, so a buzz ends on time.

While the chip sleeps, ESP-IDF switches its pins off, except those that the firmware keeps as they are:

- GPIO41 and GPIO42, the I2C bus.
- GPIO44, the vibration motor, which stays low.
- The card's select, clock, and command lines.
- The panel's select, data-out, clock, data-or-command, and reset lines.

The firmware lets ESP-IDF switch off BOOT, the power key, and the card's D0 (GPIO39) too, because an input that is on can restart the chip as it wakes.
It keeps their pull-ups on.

None of the processor's pins keeps the board's power on.
The expander keeps its outputs while the processor sleeps, and only pulses on its P13 switch the board off.
The panel's controller generates the panel's voltages.
The application is not idle while the panel is busy, so the chip never sleeps during a refresh.

The device stays awake while the port reports USB power.
The chip's USB unit has no clock while the chip sleeps, so the port may not notice a computer if the battery is full.
In that case, switch the device off and on: it stays awake for the first minute after each start, and then for as long as it finds the computer.

## What the firmware does not drive

- The charger, which keeps its settings.
- The modem, the Bluetooth audio module, the amplifier, the microphone, the camera, and the motion sensor.

The power port also refuses to lower the chip's clock while the application is idle, because a lowered clock has not been tried on this board.

## The startup report

After the line that names the firmware, the firmware logs to the console what it found on the board (`SayMetalio4Board()`, `hw/metalio4/board.h`).
`bn-trace` shows these lines too.
For example:

```
Biblionaut 0.1.0-dev+6e023951 (metalio4)
Metalio 4: devices answer on I2C at 0x15 0x19 0x20 0x51 0x55 0x6B
Metalio 4: expander at 0x20, as found: inputs AD F3, outputs AF FF, polarity 00 00, configuration 8F FD
Metalio 4: expander at 0x20, now: inputs AD F3, outputs AF FF, polarity 00 00, configuration 8F FD
Metalio 4: rails: the panel's and the card's power (P05) high, the main rail (P06) low, the amplifier (P04) low
Metalio 4: the USB socket's switch (P00) is an input that reads high
Metalio 4: clock: registers 00 to 0F: 00 80 92 96 96 A7 94 02 00 F7 FF FF FF 10 13 FF
Metalio 4: clock: not set
Metalio 4: motion sensor: at 0x19, WHO_AM_I 11
Metalio 4: touch: chip ID 00, firmware 00
Metalio 4: battery: 4377 mV, 234 mA, 2982 of 3000 mAh (100 percent)
Metalio 4: charger: part 02, registers 1E and 1F: 10 00
Metalio 4: keys: volume up (P10) up, volume down (P07) up, power (GPIO3) up, BOOT (GPIO0) up
Metalio 4: card: DAT3 (GPIO46) read high before the firmware pulled it up
Metalio 4: PSRAM: 8192 KB, 8189 KB free; 256 KB written and read back correctly
```

- The clock's registers are as the firmware found them.
  Here the clock has never been set: the top bit of its seconds register (0x92) reports that its voltage dropped.
- The touch controller answered, with zeros where a CST816S has its chip ID (0xB4).
- DAT3 read high without the chip's pull-up, so the card or the board pulls it up.

## Tests

```
./build/host/tests/panel_tests --gtest_filter='Metalio4*'
./build/host/tests/port_tests --gtest_filter='Metalio4*'
```

These tests run the power port and the detection of the board on the desktop, against models of the board's parts.
