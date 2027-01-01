# The Metalio E-Ink 4

Metalio's E-Ink 4 is a reader with a 3.97 in panel of 800 by 480, an ESP32-S3 with 16 MB of flash and 8 MB of PSRAM, a battery, a card slot, a touch panel, and four side keys: BOOT, two volume keys, and a power key.
It is not the [E-Ink 4 Plus](metalio4plus.md), which has another chip and a panel of another kind.
The firmware is built for it as a separate board, `tools/idf --board metalio4` ([Other boards](building.md#other-boards)), and its code is in `hw/metalio4`.

The firmware drives the panel, the card, the touch panel with the three keys drawn below the page, the volume keys, the power key and BOOT, the vibration motor, the battery as its gauge measures it, the diagnostic stream, crash reports, and the fonts partition.
[What the firmware does not drive](#what-the-firmware-does-not-drive) lists the rest.

The maker publishes no schematic.
The pins and parts in this document are those of the maker's own firmware for the board and of FreeInk's notes on it (`THIRD_PARTY.md`), checked against what the firmware's [startup report](#the-startup-report) reads on a device.

## Try the desktop simulator

After [building the window](panel-and-buttons.md#a-window-on-the-desktop), run the E-Ink 4 with the following command.

```
BN_DEVICE=metalio4 ./build/window/app/desktop/biblionaut-desktop --window
```

The desktop simulates the panel with the times measured on a device, the 8 MB of PSRAM, and a vibration motor that keeps whether its buzz is on and buzzes nothing, so the book menu has its Vibration item ([The panel and the buttons](panel-and-buttons.md#desktop-simulation)).
Click or drag on the page to simulate a finger.
Below the page, the window has the three drawn keys as the buttons they are: Back for Home, Up for Previous, and Down for Next.
On the right edge it has the volume keys, as Up and Down, and Power below them; their places along the edge are approximate.
The window has no key for BOOT: swipe down from the top of the page to open the menu.

## The board's parts

On I2C (GPIO 41 for data, 42 for the clock):

| Address | Part | What the firmware does with it |
|---|---|---|
| 0x20 | TCA9555 expander | Detects the board by it, switches the rails, and reads the volume keys through it |
| 0x51 | PCF8563 clock | Detects the board by it. Keeps the date and the time ([The clock](wall-clock.md)) |
| 0x55 | BQ27220 battery gauge | Reads the battery through it ([Power](#power)) |
| 0x6B | CX25601N charger | Reads three of its registers once, for the startup report |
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

The expander keeps its registers while the processor restarts, so the firmware finds its lines as the firmware that ran before left them.
Its driver is the one that the E-Ink 4 Plus uses (`hw/parts/tca9555.h`).
The firmware never changes P00: with that line low, no computer can reach the chip to flash it.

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

Before the firmware drives anything, it checks that it is running in an E-Ink 4 (`kMetalio4Board.Found()`, `hw/metalio4/board.h`).
It looks twice, 2 ms apart, for the expander and the clock on GPIO 41 and 42: the expander's configuration must be readable, and the clock's seconds must be a valid BCD number.
After a look that fails, it frees the bus and [looks again](building.md#other-boards), up to three times.
A PaperS3 has its I2C bus on the same two pins and a clock at the same address, but no expander, and there GPIO46 switches on the panel's high voltages.

When it finds the board, the firmware:

- stops the vibration motor, which a restart in the middle of a buzz would leave running;
- switches the amplifier off (P04);
- switches the power of the panel and the card on (P05);
- and switches the main rail off (P06), which it then switches on only for a buzz ([The vibration motor](#the-vibration-motor)).

It changes no other line of the expander.
It sets the three lines with one change, which it tries up to three times, a millisecond apart.
If the expander accepts none, the firmware logs it: the panel and the card may then have no power.
The maker's firmware switches the main rail off while the board stands by.
This firmware uses none of the three parts on that rail.
With the rail off, every part on the I2C bus still answers, and the card still reads.
How much less the board draws from its battery with the rail off has not been measured.

## The panel

The panel is 800 by 480 at 235 pixels to the inch, on an SSD1677 controller.
The SSD1677 drives the refresh and [signals completion on BUSY](architecture.md#panel-interrupts-and-other-shared-state).
The [optional job worker](architecture.md#the-job-executor) can use core 1 independently of the panel.
The X4's panel has the same controller, and one driver drives both (`hw/parts/ssd1677.h`, [The panel's two planes](panel-and-buttons.md#the-panels-two-planes)).
`hw/metalio4/display.cpp` states what the driver needs to know about this panel, and sets up the SPI bus that the panel has to itself.
The bus runs at 20 MHz, the fastest that the controller's datasheet allows for writing and twice the rate of the maker's firmware.
The maker's list of pins gives data-or-command and reset the other way round from its code.
The firmware uses the code's, GPIO13 and GPIO18, and with them the controller takes what the driver writes and returns it when read.
The panel's rows run across the device, turned a quarter-turn counterclockwise from the way a book is read on it, as the X4's do.

The panel's maker stored no waveforms in the controller.
Measured on a device, a refresh that loads the controller's own waveform ends in 84 ms and drives nothing, and the options that the controller reads from its own storage are all zero.
So the driver sends the waveform of every refresh, with the voltages to run it at, as the maker's firmware does:

- A full refresh uses the maker's table for a full update.
  It drives every pixel to the opposite of its new value and then to its new value, for 20 frames each at 50 frames a second.
- A half refresh is the same refresh: the maker's firmware has no shorter one that flashes.
- A fast refresh uses a table of the port's own.
  It drives a pixel that changes for 13 frames, as the maker's table for a partial update does, and does not drive a pixel that stays white.
  It drives a pixel that stays black toward black for the last 4 of those frames, at the full voltage.
  The planes hold a gray pixel as black, so a pixel that the gray pass of the page before moved toward white counts as one that stays black, and those 4 frames drive it back.
  The maker's table drives a pixel that stays black for 4 frames after the others, at a lower voltage.
  Seen on a device, letters had light spots with the maker's table and none with this one.
- The gray pass uses a table of the port's own, at the voltages that the maker's firmware and the X4's use ([The grays](#the-grays)).

As it sets the panel up, the driver also sends the display options that the maker's firmware sends.
They make the controller swap the roles of its two planes after every fast refresh, which the X4's controller does by itself.
With them, the [plane check](panel-and-buttons.md#the-panels-two-planes) on a device found both planes as `hw::PlanePanel` expects after every full, half, and fast refresh and after every switch-off, also with the bus at 20 MHz.
Without them, a fast refresh left the old-image plane with the picture before the one shown.

Measured on a device, each starting with the drive voltages off:

| What | Time |
|---|---|
| Starting the panel | 71 ms |
| Writing one plane of a page, as 30 writes of 20 rows each | 26 ms |
| A full or half refresh | 871 ms, or 1,018 ms with the switch-off after it |
| A fast refresh | 338 ms |
| The gray pass, with the switch-off after it | 208 ms with the voltages already on; 288 ms with them off, by calculation |
| Switching the voltages off | 138 ms |

These are the controller's own times, from the trace.
Seen by eye on a device, pages of text that follow one another by fast refreshes have even letters and a black that is dark enough.
Nobody has yet judged whether the full refresh leaves ghosting.
The controller's deep sleep has not been tried.

### The grays

The gray pass drives a black pixel toward white for 8 frames of 5 ms (dark gray) or 14 (light gray).
The maker's table, which is also the X4's, drives them for 6 and 9 frames with pauses between.
On this panel, that table made both grays so dark that a book's cover lost most of its detail.

The frame counts come from a photograph of patches that a trial firmware drove for different numbers of frames without a pause, next to an E-Ink 4 Plus that showed a cover.
The table gives each patch's brightness as a share of the brightness of the white beside it.
The figures are rough, because they come from a phone's photograph.

| Frames toward white | Brightness |
|---|---|
| 0 (black) | 7% |
| The maker's dark gray | 16% |
| The maker's light gray | 26% |
| 9 | 34% |
| 12 | 53 to 63% |
| 15 to 26 | 84 to 97% |
| 31 or more | 94% or more |

In the same photograph, the E-Ink 4 Plus's dark gray was at about 25% and its light gray at about 80%.
The counts were chosen between the measured ones to come close to those.
A few frames make a large difference between 9 and 15, and patches in that range look slightly grainy.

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

The keys on the case are on its right side, as the [E-Ink 4 Plus](metalio4plus.md#the-keys-and-the-touch-panel)'s are: BOOT uppermost, the volume keys below it, and the power key below them.
The timer reads the volume keys from the expander.
The firmware turns on the chip's pull-ups for the power key and BOOT.
The input timer waits for two matching readings of BOOT and ignores a press held through startup (`hw/debounced_menu_key.h`).
The board has no light for a hold of BOOT to toggle, so a release after any length of press opens the menu.

The touch controller reports one finger, in the page's reading orientation: x runs across the page to 480 and y down it to 800, with the keys drawn on the glass below the page (`hw/metalio4/touch.h`).
The E-Ink 4 reports a finger's position, moves, and lift on the page just as the T5 and PaperS3 do (`hw::TouchTrail`).
Tap the left third for the previous page and anywhere else, including the middle, for the next page.
Swipe down from the top edge to open the [book menu](book-viewer.md), then tap an item or Back, or drag a slider.

The controller reports a finger on a drawn key as that key's own point, below the page at y 900.
The keys are in the E-Ink 4 Plus's order: Home, Previous, Next.
Home reports x 80, Previous x 400, and Next x 240: the middle key reports the point furthest across.
A finger that lands within 30 of a key's point holds that key until it lifts (`hw/drawn_key_touch.h`, which the E-Ink 4 Plus uses too).
Sliding between the page and the keys cannot start another action.

The controller's report has the layout of the E-Ink 4 Plus's FT6336U, and one reader reads both (`hw/parts/point_touch.h`).
On a device the controller answers every reading, with or without a finger on the panel.
A finger counts as lifted once the readings have shown none for 30 ms, or once the controller has not answered for 100 ms (`hw/touch_contact.h`).
The input ignores the glass until the first page is shown ([Touches as the device starts](panel-and-buttons.md#touches-as-the-device-starts)).
The input resets the controller as it starts, by holding the expander's P11 low for 10 ms: the maker's firmware puts the controller to sleep in a way that only a reset ends.
The firmware does not use the controller's interrupt line (GPIO1).

## The vibration motor

A finger landing anywhere on the page or on a key drawn below it buzzes the vibration motor once, as on the [E-Ink 4 Plus](metalio4plus.md#the-vibration-motor).
Moving or lifting the finger and pressing a case key do not buzz it.

The main rail powers the motor, and the same rail powers the modem and the Bluetooth audio module, which the firmware does not use.
So the firmware switches the rail on only for the buzz (`SetMetalio4Motor()`, `hw/metalio4/board.h`): it raises P06 and then GPIO44, and at the end of the buzz lowers GPIO44 and then P06.
On a device the motor runs at once: a buzz with no wait after the rail feels the same as one that waits a tenth of a second.
The other parts on the rail get power for the length of each buzz.

The buzz lasts at least 28 ms, as on the E-Ink 4 Plus (`kTouchBuzzUs`, `hw/metalio4/input.cpp`).
The timer checks the touch panel every 5 ms and starts the motor when it first detects a finger.
It stops the motor at the first check at or after 28 ms, so the buzz normally lasts 28 to 33 ms (`hw::MotorPulse`, `hw/motor_pulse.h`).
If a write to the expander fails, the timer lowers GPIO44 and tries to switch the rail off at each reading until it succeeds, even with vibration turned off.
Once the firmware begins switching the board off, which needs the rail on, the motor stays off and the rail stays as the switch-off sets it.

The book viewer's menu has Vibration, which turns the buzz on or off ([The vibration](book-menu.md#the-vibration)); it is on until the reader turns it off.

## The card

The card is wired for the S3's SDMMC host, with one data line.
The firmware drives it in SPI mode on the same wires, as it drives every board's card ([Storage](storage.md)): CLK is the clock, CMD carries data to the card, D0 carries data from it, and DAT3 selects it (`hw/metalio4/card_bus.cpp`).
The maker's firmware takes GPIO46, the pin of DAT3, for one that can only be an input, as it is on the ESP32-S2.
On the S3 it is an output too.
The firmware turns on the chip's pull-up for D0.

On a device, the firmware started a 32 GB card at 20 MHz and read its FAT32 file system.
The [storage check](storage.md#the-storage-check), which writes to the card, has not run on it.

## Power

A BQ27220 gauge measures the battery: its voltage, the current through it, and the charge it counts as left (`hw/metalio4/power.cpp`, `hw/parts/bq27220.h`).
The gauge on the device counts a full battery as 3,000 mAh, which is the default of TI's settings for it, so the charge and the percentage that it reports may not be the battery's.
The application counts the charge itself from what the gauge measures, by an [estimated model](battery-calibration.md) of the battery ([How much charge is left](power.md#how-much-charge-is-left)).

The port reads no pin or register that shows whether USB power is present.
It counts USB power as present while the gauge measures a current into the battery, or while a computer is at the other end of the cable, which the chip's own USB unit can tell.
So with a full battery on a wall charger, it reports none.
The loop asks at every turn, and the port asks the gauge at most four times a second and keeps the last answer in between (`hw::SupplyPoll`, `hw/usb_supply.h`).
Before the device goes to sleep because [nobody uses it](power.md#sleep-when-nobody-uses-the-device) or because the reader chose Sleep, the port asks the gauge again.
If the gauge does not answer, the device stays awake, because it may be on a charger; holding Power still puts it to sleep.

The port takes the charge to be done once the gauge has measured no current for 10 s and the battery reads at least 4,300 mV.
The firmware leaves the charger's settings as the maker's firmware made them, which charge the battery to 4.4 V: an E-Ink 4 has read 4,383 mV while it charged.

The board's own switch keeps its power on.
The port switches the device off as the maker's firmware does: it switches both rails on and sends pulses on the expander's P13, high for 100 ms and low for 100 ms, until the switch cuts the power.
The power key then starts the board again.
If the board is still on after 5 s, as it is while USB power keeps it on, the port puts the chip into deep sleep, which the power key ends.
The device also sleeps by switching off, as the X4 does ([Power](power.md#the-battery-and-switching-off)).
On USB power, the port instead keeps the chip awake, so that a computer can still reach it, and looks at the power key every 20 ms; the key held for 0.6 s restarts the chip (`hw/esp32/usb_wait.h`).
If USB power goes meanwhile, the port switches the device off.
After a start from power-off on the battery, the power key must [stay down for 0.6 s](power.md#holding-power-to-start), or the firmware switches the device off again.

Switching off and sleep have not been tried on a device.

## Light sleep while reading

On its battery, the chip sleeps lightly between turns of the loop while the book viewer waits for a press or a touch ([Light sleep while reading](power.md#light-sleep-while-reading)).
Its clock stays at 240 MHz while it is awake, and the port refuses a lowered clock, which nobody has tried on this board.
This has been built, and its power port tested on the desktop; no E-Ink 4 has slept this way yet, and nobody has measured what it saves.

The chip wakes every 30 ms, and the input then reads the volume keys, the power key, BOOT, and the touch panel once.
So a tap or a press can wait up to 30 ms longer than on a device that is awake.
The touch controller reports only the fingers on the glass at that moment, so a touch shorter than 30 ms can go unseen.
A finger on the glass, a key that is down or changing, and a buzz keep the chip awake, so the readings after them come every 5 ms, and a buzz ends on time.

While the chip sleeps, ESP-IDF switches its pins off, apart from those that the firmware keeps as they are:

- GPIO41 and GPIO42, the I2C bus.
- GPIO44, the vibration motor, which stays low.
- The card's select, clock, and command lines.
- The panel's select, data-out, clock, data-or-command, and reset lines.

An input left on can restart the chip as it wakes, so the firmware switches BOOT, the power key, and the card's D0 (GPIO39) off like the other pins, but keeps their pull-ups on.

None of the processor's pins keeps the board's power on: the expander switches the rails and keeps its outputs while the processor sleeps, and only pulses on its P13 switch the board off ([Power](#power)).
The panel's controller makes the panel's voltages, and the application does not count as idle while the panel is busy, so the chip never sleeps during a refresh.

The loop asks at every turn whether USB power is present, and the port asks the gauge at most four times a second and the chip's USB unit each time.
The device then stays awake for as long as either shows USB power.
The USB unit has no clock while the chip sleeps, so a computer that is connected to a device with a full battery may go unnoticed; this has not been tried.
Switch the device off and on in that case: it stays awake for the first minute after each start, and for as long as it finds the computer.

## What the firmware does not drive

- The charger, which keeps the settings it has.
- The modem, the Bluetooth audio module, the amplifier, the microphone, the camera, and the motion sensor.
- A lowered clock when idle ([Light sleep while reading](#light-sleep-while-reading)).

## The startup report

After the line that names the firmware, it prints on the console what it found on the board (`SayMetalio4Board()`, `hw/metalio4/board.h`).
The lines that every board's report has (the addresses that answer, the clock, and the PSRAM) come from `hw/esp32/bring_up.h` and `hw/esp32/board_clock.h`.
It prints:

- which addresses answer on I2C;
- the expander's registers as the firmware found them and as it left them, and what that means for the two rails, the amplifier, and the USB socket's switch;
- the clock's first sixteen registers as the firmware found them, and the time it keeps, or `not set`;
- the motion sensor's WHO_AM_I register;
- the touch controller's chip ID and firmware version, if it answers;
- the battery's voltage, current, and charge;
- the charger's part register and two status registers;
- which keys are down;
- the level of the card's DAT3 before the firmware pulled it up, with the chip's pulls off;
- and the PSRAM, of which it writes and reads back a quarter of a megabyte.

For example, on an E-Ink 4:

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

In this report the clock has never been set: the top bit of its seconds register (0x92) reports that its voltage dropped.
The touch controller answered, with zeros where a CST816S has its chip ID (0xB4).
DAT3 read high without the chip's pull-up, so the card or the board pulls it up.

`bn-trace` shows the report among the console lines.
