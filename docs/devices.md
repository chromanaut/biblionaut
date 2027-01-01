# Devices

Check the model and panel controller before flashing.
The original X4 and the X3 with a UC8253 controller share a firmware.
The [X4 Classic](#xteink-x4-classic), [X4 Pro](#xteink-x4-pro), and [other similar devices](#similar-devices) need different drivers.

- [Install the reader on an X4 or X3](building.md#install-the-reader-on-an-x4-or-x3)
- [Select another board and enable its panel](building.md#other-boards)
- [Compare hardware support](#what-the-firmware-drives-on-each-device)
- [Simulate an X4, X3, T5, A4, or A4 Lite on the desktop](panel-and-buttons.md#desktop-simulation)

## The devices it runs on

| Device | Chip | Panel | Controls |
|---|---|---|---|
| Xteink X4 | ESP32-C3, no PSRAM | 4.3 in, 800 by 480, with an SSD1677 controller | Seven buttons |
| Xteink X3 | ESP32-C3, no PSRAM | 3.7 in, 792 by 528, with a UC8253 controller | Seven buttons |
| LilyGo T5 S3 Pro Lite | ESP32-S3, 8 MB of PSRAM | 4.7 in, 960 by 540, an ED047TC1 with no controller | Touch, and two buttons |
| M5Stack PaperS3 | ESP32-S3, 8 MB of PSRAM | The T5's | Touch |
| Metalio E-Ink 4 Plus | ESP32-S31, 16 MB of PSRAM | 4.7 in, 1216 by 684, an E0470A14-AF with no controller | Touch and four side keys |
| Eegoread A4 and A4 Lite | ESP32-S3, 8 MB of PSRAM | 3.98 in, 768 by 552, with a UC8279C controller | Touch, and three keys |
| Metalio E-Ink 4 | ESP32-S3, 8 MB of PSRAM | 3.97 in, 800 by 480, with an SSD1677 controller | Touch and four side keys |

One firmware runs on both the X4 and the X3, and at start it detects which of the two it is running on ([Which device](building.md#which-device)).
The T5 has its own firmware, built for its chip (`tools/idf --board t5`, [Other boards](building.md#other-boards)), and so do the PaperS3 (`tools/idf --board papers3`) and the Metalio E-Ink 4 Plus, whose chip is an ESP32-S31 (`tools/idf --board metalio4plus`).
The Eegoread A4 and A4 Lite share one firmware (`tools/idf --board eegoreada4`).
The Metalio E-Ink 4 has its own firmware (`tools/idf --board metalio4`).
The X4 and the X3 have their seven buttons in the same places, except for Up, Down, and Power ([The panel and the buttons](panel-and-buttons.md)).

## What the firmware drives on each device

| | X4 | X3 | T5 | PaperS3 | E-Ink 4 Plus | Eegoread A4 | E-Ink 4 |
|---|---|---|---|---|---|---| --- |
| The panel, in black, white, and two grays | Yes | Yes | Yes, in a firmware built with `-DBN_T5_PANEL=ON` | Yes, in a firmware built with `-DBN_PAPERS3_PANEL=ON` | Yes, in a firmware built with `-DBN_METALIO4PLUS_PANEL=ON` | Yes | Yes |
| Buttons | All seven | All seven | Two, and touch, which turns pages and opens the menu | Touch, as on the T5 | Four side keys and touch | Three keys and touch | Four keys and touch |
| Front light | The device has none | The device has none | Yes, from the menu or by [holding the face button](t5.md#the-light) | The device has none | [Brightness and warmth](metalio4plus.md#the-front-light), if the device has a light | [Brightness and warmth](eegoreada4.md#the-front-light) on the A4, none on the Lite | None that its maker's firmware drives |
| The card | Yes | Yes | Yes | Yes | Yes, in SPI mode on its SDMMC wires | Yes | Yes, in SPI mode on its SDMMC wires |
| The fonts image in flash | Yes | Yes | Yes | Yes | Yes | Yes | Yes |
| The battery | Its voltage | Its voltage and current, from its gauge | Its voltage and current, from its gauge | Its voltage | Its voltage and current, from its gauge | Its voltage, and the charge left in the startup report, from its gauge | Its voltage and current, from its gauge |
| The battery's charge left, in percent ([Power](power.md#how-much-charge-is-left)) | Estimated, from its voltage | Counted, from an estimated model | Counted, from a measured model | Estimated, from its voltage | Counted, from an estimated model | From its gauge | Counted, from an estimated model |
| Whether USB power is present | Yes | Not read | Yes, from its charger | Yes, from a pin's voltage | Yes, from its charger | While it charges, or from a computer | While it charges, or from a computer |
| Switching off | Yes | No | Yes, on its battery | Yes, on its battery | Built, not tried | Yes, on its battery | Built, not tried |
| Switching off by itself when the battery is low | No: needs a measured limit | No | On battery below 3,400 mV | On battery below 3,400 mV: built, not tried | Built, not tried | No: needs a measured limit | No: needs a measured limit |
| Light sleep, or a lowered clock, when idle | Light sleep while the book viewer waits; either in the power check | No | Light sleep, as on the X4: built, not tried | Light sleep, as on the X4 | As on the T5: built, not tried | As on the T5: built, not tried | As on the T5: built, not tried |
| Sleep when Power is held | Yes: it switches off on its battery, and stays awake on USB power | No | No | No | Yes: light sleep on its battery, awake on USB power | Yes: it switches off on its battery, and stays awake on USB power | Built, not tried |
| Sleep after ten minutes without input in the reader | On battery | No | On battery | On battery | On battery | Unless charging or connected to a computer | Not tried |
| The clock that keeps the date | The device has none | Yes, if it is [a chip that the driver knows](wall-clock.md#the-x3s-clock) | Yes | Yes | Yes | Yes | Yes |
| Crash reports | Yes | Yes | Yes | Yes | Not tried | Not tried | Not tried |
| The memory budget for an import | The budget without PSRAM | The budget without PSRAM | The larger budget, with PSRAM | The larger budget, with PSRAM | The larger budget, with PSRAM | The larger budget, with PSRAM | The larger budget, with PSRAM |
| Simulated on the desktop (`BN_DEVICE`) | Yes, and also when `BN_DEVICE` is not set | Yes | Yes: its panel, buttons, touch, and PSRAM, and a light that lights nothing | No | No | Yes, panel, buttons, screen touch, and PSRAM on both | Yes: panel, keys on the case and drawn, touch, and PSRAM |

The [book viewer](book-viewer.md#open-a-book) imports EPUBs on the device as you read.
For batch preparation, use [`bn-bundle` on a computer](book-viewer.md#optional-pre-import) or the [import check on the device](import-check.md).
See [import memory budgets](memory-budgets.md) for the differences between boards with and without PSRAM.
The [display](panel-and-buttons.md), [storage](storage.md), and [power](power.md) guides explain the shared drivers.

### The X4

The X4 sleeps by switching off when Power is held, or ten minutes after the last press in a book, and Power held again starts it ([Power](power.md)): this project has not found which of its parts the firmware must switch off for the chip itself to sleep and draw little current.
The X4 sleeps lightly while the book viewer waits for a press, and in the power check's firmware ([Light sleep while reading](power.md#light-sleep-while-reading)).
Plugging a computer into it while the chip sleeps lightly restarts the chip, and this project has not found the cause.

Reports say that the X4 is no longer sold.
The X4 Classic, sold in its place, is a different device with an ESP32-S3 (below), and this firmware does not run on it.

### The X3

The X3's controller stores no waveforms of its own, so the firmware sends it a waveform before every refresh ([The X3's panel](panel-and-buttons.md#the-x3s-panel)).
A BQ27220 gauge, the same gauge as the T5's, measures the X3's battery.
The gauge is on the I2C wires that the firmware probes to distinguish an X3 from an X4.
The firmware releases the bus after each probe and reopens it only on the X3.
The X3's [clock](wall-clock.md#the-x3s-clock) is on the same wires.
The [startup report and power check](power.md#the-battery-and-switching-off) include the battery's voltage, current, and the gauge's charge estimate.
This project has not found which of the X3's pins signals that USB power is present, how to switch the X3 off, or which of its pins can wake it.
Reports say that later X3s have a different controller, a UC8279D, which the firmware does not drive.

### The T5

The T5's panel has no controller.
The processor generates every frame of a refresh, and drives the panel's high voltages through a dedicated power chip.
For that reason, only a firmware built for the panel drives it, and someone must watch the panel while that firmware is flashed ([The T5](t5.md)).
On its battery, the T5 sleeps lightly while the book viewer waits for a press or a touch ([Light sleep while reading](t5.md#light-sleep-while-reading)).
On battery the T5 switches off after ten minutes without input in the reader or when the reader chooses Sleep in the book menu.
The firmware cannot read the power key, but holding it wakes the board.
LilyGo's own page for the Lite lists the pins of an older board.
The board LilyGo sells is the T5 S3 Pro's board without LoRa and GPS (H752-01), and the firmware uses that board's pins.

### The PaperS3

The PaperS3 is an ESP32-S3 with 16 MB of flash and 8 MB of PSRAM, and it has the T5's panel, with no controller.
The panel has no power chip either: the processor's own pins switch on the panel's logic and start the boost and charge pumps that generate its voltages, and resistors set its common voltage.
The PaperS3 and the T5 share the code that drives the panel, but only a firmware built for the panel drives it, and someone must watch the panel while that firmware is flashed ([The PaperS3](papers3.md)).
Touch (a GT911) is its only control.
A small microcontroller controls its power and reads its only button.
The processor cannot read the button.
On battery, the PaperS3 [switches off](papers3.md#power) after ten minutes without input in a book or the library, or when the reader chooses Sleep in the book menu.
A short press wakes it.
The processor measures the 1,800 mAh battery as a voltage on an analog pin, and the charger has no I2C.
It has a clock, a motion sensor, and a buzzer, and no front light.

### The Metalio E-Ink 4 Plus

The Metalio E-Ink 4 Plus is an ESP32-S31, a chip with two RISC-V cores, with 16 MB of flash and 16 MB of PSRAM in the chip.
Its panel, an E0470A14-AF, is 4.7 in and 1216 by 684 at 297 ppi, with no controller, and a TPS65185 generates its voltages.
It shares the code that drives the panel with the T5 and the PaperS3, but only a firmware built for the panel drives it, and someone must watch the panel while that firmware is flashed ([The Metalio E-Ink 4 Plus](metalio4plus.md)).
This project has found no datasheet for the panel, and its maker calls its own waveforms experimental; the firmware drives it with the steps of the T5's refreshes and with its own frame counts for the grays, measured on the device ([The grays](metalio4plus.md#the-grays)).
It has touch (an FT6336U), with Home, Previous, and Next drawn on the glass below the page, a power key and two volume keys on an expander, and a Menu key on a pin of its own.
Its battery holds 2,000 mAh and has a BQ27220 gauge.
Its card is wired for SDMMC, with four data lines, and the firmware drives it in SPI mode on the same wires.
It has a two-color front light, a camera, a microphone, and a speaker, and one model has 4G.
On its battery, it sleeps lightly while the book viewer waits for a press or a touch ([Light sleep while reading](metalio4plus.md#light-sleep-while-reading)).

### The Eegoread A4 and A4 Lite

The two are one device, the A4 with a front light and the Lite without one: an ESP32-S3 with 16 MB of flash and 8 MB of PSRAM.
One firmware runs on both and drives the panel and [single-finger touch](eegoreada4.md#touch).
The [Light page](book-menu.md#the-light) appears when the light driver answers at startup.
Its panel is 3.98 in and 768 by 552 at 238 ppi, with a UC8279C controller, for which this project has found no datasheet.
The controller stores no waveforms of its own, and the ones known for it come from the maker's firmware.
Biblionaut loads its own program into the GSLX680 touch controller at every start.
On both models, tapping the center of the bottom bezel opens the reader menu.
Only the A4 marks the spot, and holding it for 0.6 s toggles the [front light](eegoreada4.md#the-front-light).
Up, Down, and Power are each on their own pin.
On newer units a CW2015 gauge measures its 2,000 mAh battery, and on older ones the processor measures the battery as a voltage on an analog pin.
Its card is on SPI, on its own bus.
The A4's light is warm and cool, driven by an LM3630A.
On their battery, both sleep lightly while the book viewer waits for a press or a touch ([Light sleep while reading](eegoreada4.md#light-sleep-while-reading)).
Its maker's firmware is derived from CrossPoint, and the device accepts other firmware over USB.

### The Metalio E-Ink 4

The Metalio E-Ink 4 is an ESP32-S3 with 16 MB of flash and 8 MB of PSRAM.
The firmware drives its panel, its card, its touch panel, its keys, and its battery gauge ([The Metalio E-Ink 4](metalio4.md)).
Its panel is 3.97 in and 800 by 480 at 235 ppi, with an SSD1677 controller, the X4's, and one driver drives both.
Its controller stores no waveforms, so the firmware sends it one before every refresh: the maker's for a full refresh, and its own for a fast refresh and for the grays ([The panel](metalio4.md#the-panel)).
Its maker publishes its firmware under the MIT license, and no schematic.
Its maker's pin sheet and its code disagree on two of the panel's lines, and the code's are right.
It has touch (a CST816S), and Home, Previous, and Next are drawn on the glass below the page.
The volume keys are on an I/O expander, which also switches the board's power rails; the power key and BOOT are each on their own pin.
Pulses on one of the expander's lines switch the board off; deep sleep alone switches nothing off.
A BQ27220 gauge, the same gauge as the X3's and the T5's, measures its battery.
Its card is wired for SDMMC, with one data line, and the firmware drives it in SPI mode on the same wires.
It has a clock, a motion sensor, a vibration motor, a Bluetooth audio module, and on some units a 4G modem.
The firmware buzzes the motor at a touch, and switches the rail that the modem, the audio module, and the motor share on only for each buzz.
On its battery, it sleeps lightly while the book viewer waits for a press or a touch ([Light sleep while reading](metalio4.md#light-sleep-while-reading)).

## Similar devices

These are e-ink readers built on the same chips, and the firmware does not run on them.
This section's statements about each device come from its maker's schematics and code or, where there are none, from other open firmware for the device and from reviewers' reports.
This firmware has not been tried on any of them.

| Device | Chip | Panel | What a firmware for it would need |
|---|---|---|---|
| Xteink X4 Classic | ESP32-S3, 8 MB of PSRAM | 4.3 in, 800 by 480; an SSD1677, UC8179, or UC8279, depending on the unit | Its own board: eight buttons, each on its own pin, the card on SDMMC, a CW2017 gauge, and the UC8179 and the UC8279 |
| Xteink X4 Pro | ESP32-S3, 8 MB of PSRAM | The X4's glass; an SSD1677, UC8179, or UC8279, depending on the batch | Everything a firmware for the X4 Classic needs, plus touch (a GT911) and a two-color front light |
| M5Stack PaperMono | ESP32-S3, 8 MB of PSRAM | 3.97 in, 800 by 480, with an SSD1677 controller | The panel's power and reset through an expander, M5Stack's own power microcontroller, and FT6336 touch |
| BOOX Picco | ESP32-S3; whether it has PSRAM is disputed | 3.97 in, 800 by 480, its controller not stated | Its pins and parts, which no published source names |

### Xteink X4 Classic

The X4 Classic, also sold as the X4 V2, is sold in the X4's place, and it is a different device.
It is an ESP32-S3 with 16 MB of flash and 8 MB of PSRAM, on the X4 Pro's board.
Its panel is the X4's size, 4.3 in and 800 by 480.
Each unit has an SSD1677, a UC8179, or a UC8279, and a buyer cannot choose which.
A firmware distinguishes the three by asking the controller to identify itself.
It has eight buttons, each on its own pin: a page button on each side, Power, and four under the panel.
Its card is on SDMMC, with one data line.
Its battery holds 920 mAh (reported).
A CW2017 gauge measures the battery, and the gauge reads nothing until it receives a profile of the battery.
The device also has a clock and a motion sensor on I2C, and no front light.
A firmware for it would need its own board, with drivers for the UC8179 and the UC8279 beside the X4's SSD1677 driver.

### Xteink X4 Pro

The X4 Pro is an ESP32-S3 with 16 MB of flash and 8 MB of PSRAM.
It has the X4's glass, with an SSD1677, a UC8179, or a UC8279, depending on the batch.
Reports say that the X4's waveforms work on a unit with an SSD1677.
It has touch (a GT911), a page button on each side, Power, and a Home key on the touch panel.
Its front light has two colors, warm and cool, and each is dimmed by its own PWM.
Its card is on SDMMC, with one data line.
Its battery holds 1,100 mAh (reported), and has the same gauge as the X4 Classic's.
A firmware for it would need everything the X4 Classic's firmware needs, plus touch and the light; its panel's pins differ from the Classic's.

### M5Stack PaperMono

The PaperMono is an ESP32-S3 with 8 MB of PSRAM.
Its panel is 3.97 in and 800 by 480 at 235 ppi, with an SSD1677 controller on SPI, the same controller as the X4's.
An I/O expander of M5Stack's own design supplies the panel's reset and power.
M5Stack's power microcontroller, the M5PM1, dims its one-color front light.
It has touch (an FT6336) and two buttons, and NFC and LoRa, which a Lite model leaves out.
M5Stack calls the waveforms in its own library unstable, and recommends a full refresh after about ten fast refreshes.
A firmware for it would drive the SSD1677 as the X4's firmware does, through the expander and the power microcontroller.

### BOOX Picco

The Picco is an ESP32-S3, and whether it has PSRAM is disputed.
BOOX's page states 8 MB, and an analysis of its firmware finds none, which would leave it the same memory as the X4 and the X3 to work in.
Its panel is 3.97 in and 800 by 480 at 235 ppi, the same size as the PaperMono's and the Metalio E-Ink 4's.
Its controller and its grays are not stated.
It has page buttons, a power button, a mode switch and touch, a two-color front light, a 920 mAh battery, and a microSD card.
It ships with BOOX's own firmware, derived from CrossPoint.
The sources for this section do not state whether it accepts other firmware, and BOOX states that other firmware voids its warranty.
Nobody has published a pin map or a part list for it.

## A firmware for another device

A new device is a board (`BN_BOARD`), with its own directory under `hw/`, as the T5 is; the X4 and the X3 share one board, `xteink`.
`app/firmware/components/bn_hw` chooses which of the board's files the firmware is built from ([Other boards](building.md#other-boards)).
A board must provide the rest of the firmware with the interfaces of `core` and `hw` ([Architecture](architecture.md)):

- **its panel**: for a panel with a controller, a `PlaneController` (`hw/plane_controller.h`) that sends the controller's commands, under a `PlanePanel`; for a panel without a controller, a `LevelController` (`hw/level_controller.h`) that generates the frames of each refresh, under a `LevelPanel`, as on the T5;
- **its controls**, each mapped to an action ([Actions and menus](menus.md));
- **its card**, on SPI as on every board ([Storage](storage.md));
- **its power**: the battery, USB power, switching off, and the ways of spending idle time, and the board may report that it cannot do any of these ([Power](power.md));
- **detecting itself**: before it drives anything, a firmware checks for something that only its own board has, because on another board the same pins may be connected to anything.

Each board's firmware has its own size limits (`app/firmware/size-limits`), and CI builds it as an entry in the matrix of its firmware job ([Checks](checks.md)).
