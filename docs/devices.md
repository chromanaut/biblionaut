# Devices

Biblionaut runs on small e-ink readers built on Espressif's ESP32 chips, and on a desktop that stands in for them.
This page lists the devices it runs on and how much of each it drives, and others of the same kind that it does not run on yet, with what stands in the way of each.
How a device is driven is in the documents for each part of it: [The panel and the buttons](panel-and-buttons.md), [Storage](storage.md), [Power](power.md) and [The T5](t5.md).

## The devices it runs on

| Device | Chip | Panel | Controls |
|---|---|---|---|
| Xteink X4 | ESP32-C3, no PSRAM | 4.3 in, 800 by 480, with an SSD1677 controller | Seven buttons |
| Xteink X3 | ESP32-C3, no PSRAM | 3.7 in, 792 by 528, with a UC8253 controller | Seven buttons |
| LilyGo T5 S3 Pro Lite | ESP32-S3, 8 MB of PSRAM | 4.7 in, 960 by 540, an ED047TC1 with no controller | Touch, and two buttons |

One firmware runs on the X4 and the X3, and finds at start which of the two it is in ([Which device](building.md#which-device)).
The T5 has a firmware of its own, built for its chip (`tools/idf --board t5`, [Other boards](building.md#other-boards)).
The X4 and the X3 have their seven buttons in the same places but for Up, Down and Power ([The panel and the buttons](panel-and-buttons.md)).

## What is driven on each

| | X4 | X3 | T5 |
|---|---|---|---|
| The panel, in black, white and two grays | Yes | Yes | Yes, in a firmware built with `-DBN_T5_PANEL=ON` |
| Buttons | All seven | All seven | Two, and touch, which turns pages and opens the menu |
| Front light | The device has none | The device has none | Yes, set by a finger slid along the top of the page |
| The card | Yes | Yes | Yes |
| The fonts image in flash | Yes | Yes | Yes |
| The battery | Its voltage | Not read | Its voltage and current, from its gauge |
| Whether USB power is there | Yes | Not read | Yes, from its charger |
| Switching off, which only the power check asks for yet | Yes | No | Yes, on its battery |
| Light sleep, or a lowered clock, when idle | Only in the power check's firmware | No | No |
| Sleep at a press of Power | No | No | No |
| Crash reports | Yes | Yes | Yes |
| What an import is given | The budget without PSRAM | The budget without PSRAM | The larger budget, with PSRAM |
| Simulated on the desktop (`BN_DEVICE`) | Yes, and without `BN_DEVICE` | Yes | Yes: its panel, buttons, touch and PSRAM, but not its light |

On every device the books are imported on the desktop, with `bn-bundle`; only the import check imports a book on a device ([Importing books on a device](import-check.md)).
The budgets are in [What a device gives an import](memory-budgets.md).

### The X4

It does not sleep at a press of Power: which of its pins can wake it, and what of it has to be switched off for it to draw little, have not been found out.
Light sleep works in the power check's firmware alone, where USB power plugged in while the chip sleeps restarts it, for a reason not yet known ([Power](power.md)).

The X4 is reported to be sold no longer, and the X4 Classic sold in its place is a different device, with an ESP32-S3 (below), which this firmware does not run on.

### The X3

The X3's controller keeps no waveforms of its own, so the firmware sends it one before every refresh ([The X3's panel](panel-and-buttons.md#the-x3s-panel)).
Its battery is measured by a BQ27220 gauge, the T5's, on the I2C wires the firmware looks on to tell it from an X4; the firmware lets that bus go once it has looked, so the battery is not read yet.
Which of its pins says USB power is there, how it is switched off, and which of its pins can wake it, have not been found.
X3s made later are reported to have another controller, a UC8279D, which the firmware does not drive.

### The T5

The T5's panel has no controller: the processor makes every frame of a refresh and drives the panel's high voltages through a power chip of its own, which is why the panel is driven only by a firmware built for it, and that is flashed with someone watching the panel ([The T5](t5.md)).
Its idle time is spent awake and at full speed, and it is not put to sleep: its power key is not the firmware's to read.
LilyGo's own page for the Lite gives the pins of an older board; the board it sells is the T5 S3 Pro's without LoRa and GPS (H752-01), whose pins are the ones used here.

## Others of the same kind

These are e-ink readers built on the same chips, which the firmware does not run on.
What is said of each is what its maker's schematics and code say, or where there are none, what other open firmware for it and reviewers report; none has been tried with this firmware.

| Device | Chip | Panel | What a firmware for it would need |
|---|---|---|---|
| Xteink X4 Classic | ESP32-S3, 8 MB of PSRAM | 4.3 in, 800 by 480; an SSD1677, UC8179 or UC8279, by unit | A board of its own: eight buttons each on a pin, the card on SDMMC, a CW2017 gauge, and the UC8179 and the UC8279 |
| Xteink X4 Pro | ESP32-S3, 8 MB of PSRAM | The X4's glass; an SSD1677, UC8179 or UC8279, by batch | The X4 Classic's, and touch (a GT911) and a front light of two colors |
| M5Stack PaperS3 | ESP32-S3, 8 MB of PSRAM | 4.7 in, 960 by 540, an ED047TC1 with no controller | The panel's voltages from the processor's own pins, and touch alone: its one button belongs to a microcontroller that owns power |
| M5Stack PaperMono | ESP32-S3, 8 MB of PSRAM | 3.97 in, 800 by 480, with an SSD1677 controller | The panel's power and reset through an expander, a power microcontroller of M5Stack's own, and FT6336 touch |
| Metalio E-Ink 4 | ESP32-S3, 8 MB of PSRAM | 3.97 in, 800 by 480, with an SSD1677 controller | CST816S touch, an expander that holds the power rails on, and the card on SDMMC |
| Metalio E-Ink 4 Plus | ESP32-S31 | 4.7 in, 1216 by 684, an E0470A14-AF with no controller | A chip the firmware is not built for yet, and a panel with no datasheet found and no settled waveforms |
| Eegoread A4 and A4 Lite | ESP32-S3, 8 MB of PSRAM | 3.98 in, 768 by 552, with a UC8279C controller | A controller with no datasheet found, whose waveforms come from the stock firmware, and GSLX680 touch, which is sent a firmware of its own at every start |
| BOOX Picco | ESP32-S3; whether it has PSRAM is disputed | 3.97 in, 800 by 480, its controller not stated | Its pins and parts, which nothing published names |

### Xteink X4 Classic

The X4 Classic, also sold as the X4 V2, is sold in the X4's place, and is a different device: an ESP32-S3 with 16 MB of flash and 8 MB of PSRAM, on the X4 Pro's board.
Its panel is the X4's size, 4.3 in and 800 by 480, with an SSD1677, a UC8179 or a UC8279 by unit, which a buyer cannot choose; the three are told apart by asking the controller what it is.
It has eight buttons, each on a pin of its own: a page button on each side, Power, and four under the panel.
Its card is on SDMMC, with one data line.
Its battery, of 920 mAh (reported), is measured by a CW2017 gauge, which reads nothing until it is sent a profile of the battery; it has a clock and a motion sensor on I2C as well, and no front light.
A firmware for it would be a board of its own, with drivers for the UC8179 and the UC8279 beside the X4's for the SSD1677.

### Xteink X4 Pro

The X4 Pro is an ESP32-S3 with 16 MB of flash and 8 MB of PSRAM, with the X4's glass and, by batch, an SSD1677, a UC8179 or a UC8279; on one with an SSD1677 the X4's waveforms are reported to work.
It has touch (a GT911), a page button on each side, Power, and a Home key on the touch panel.
Its front light is of two colors, warm and cool, each dimmed by a PWM of its own.
Its card is on SDMMC, with one data line, and its battery, of 1,100 mAh (reported), has the X4 Classic's gauge.
A firmware for it would need what the X4 Classic's does, with touch and the light; its panel's pins are not the Classic's.

### M5Stack PaperS3

The PaperS3 is an ESP32-S3 with 16 MB of flash and 8 MB of PSRAM, with the T5's panel: an ED047TC1, 4.7 in and 960 by 540, with no controller.
The panel has no power chip: the processor's own pins switch on its logic and start the boost and charge pumps that make its voltages, its common voltage is set by resistors, and nothing measures its temperature.
It is worked by touch (a GT911) alone: its one button belongs to a small microcontroller that owns its power, which the processor cannot read and tells to switch it off.
Its battery, of 1,800 mAh, is measured as a voltage on an analogue pin, and its charger has no I2C.
Its card is on SPI, on a bus of its own; it has a clock, a motion sensor and a buzzer, and no front light.
A firmware for it would drive the panel frame by frame as the T5's does, but each one's pins are the other's panel or card lines, so it would be a board of its own.

### M5Stack PaperMono

The PaperMono is an ESP32-S3 with 8 MB of PSRAM, with a 3.97 in panel of 800 by 480 at 235 ppi and an SSD1677 controller, the X4's, on SPI.
The panel's reset and supply come from an I/O expander of M5Stack's own, and its front light, of one color, is dimmed by M5Stack's power microcontroller, the M5PM1.
It has touch (an FT6336) and two buttons, and NFC and LoRa, which a Lite model leaves out.
M5Stack calls the waveforms of its own library unstable, and asks for a full refresh after about ten fast ones.
A firmware for it would drive the SSD1677 as the X4's is driven, through the expander and the power microcontroller.

### Metalio E-Ink 4

The Metalio E-Ink 4 is an ESP32-S3 with 16 MB of flash and 8 MB of PSRAM, with a 3.97 in panel of 800 by 480 and an SSD1677 controller; its maker's firmware is published under the MIT licence.
It has touch (a CST816S), with Home, Previous and Next drawn on the glass and read by where they are touched, and BOOT, a power key, and two volume keys, which are on an I/O expander.
The expander also holds the board's power rails on, and the board is switched off by pulsing one of its lines: deep sleep alone switches nothing off.
Its battery is measured by a BQ27220 gauge, the X3's and the T5's, and its card is on SDMMC, with one data line; it has a clock, an accelerometer, and in some a 4G modem that is always on.
Its maker's pin sheet and its code disagree on two of the panel's lines.

### Metalio E-Ink 4 Plus

The Metalio E-Ink 4 Plus is an ESP32-S31, a chip with two RISC-V cores that the firmware is not built for, with 16 MB of flash and PSRAM.
Its panel, an E0470A14-AF, is 4.7 in and 1216 by 684 at 297 ppi, with no controller, driven frame by frame as the T5's is, with a TPS65185 for its voltages; no datasheet for the panel was found, and its maker calls its own waveforms experimental.
It has touch (an FT6336U), with the E-Ink 4's keys drawn on the glass, power and two volume keys on an expander, and a front light of two colors.
Its battery, of 2,000 mAh, has a BQ27220 gauge, and its card is on SDMMC with four data lines; it has a camera, a microphone and a speaker, and 4G in one model.

### Eegoread A4 and A4 Lite

The two are one device, the A4 with a front light and the Lite without: an ESP32-S3 with 16 MB of flash and 8 MB of PSRAM.
Its panel is 3.98 in and 768 by 552 at 238 ppi, with a UC8279C controller, for which no datasheet was found; its waveforms are taken from the stock firmware, and its memory is written from the bottom up.
It has touch (a GSLX680), which is sent a firmware of its own at every start and reads a Home key, and Up, Down and Power on pins of their own.
Its battery, of 2,000 mAh, is measured by a CW2015 gauge on some units and as a voltage on others; its card is on SPI, on a bus of its own; and the A4's light is warm and cool, from an LM3630A.
It is reported to ship with a firmware made from CrossPoint, and to take another.

### BOOX Picco

The Picco is an ESP32-S3, and whether it has PSRAM is disputed: BOOX's page says 8 MB, and an analysis of its firmware says none, which would leave it the X4's and the X3's memory to work in.
Its panel is 3.97 in and 800 by 480 at 235 ppi, the size of the PaperMono's and the Metalio E-Ink 4's; its controller and its grays are not stated.
It has page buttons, power, a mode switch and touch, a front light of two colors, a 920 mAh battery and a microSD card.
It ships with BOOX's own firmware, made from CrossPoint; whether it takes another is not known, and BOOX says another voids its warranty.
No pin map or part list for it has been published.

## A firmware for another device

A device is a board (`BN_BOARD`), with its own directory under `hw/` and the files of it that its firmware is built from, chosen in `app/firmware/components/bn_hw` ([Other boards](building.md#other-boards)).
What it has to give the rest of the firmware is the interfaces of `core` and `hw` ([Architecture](architecture.md)):

- **its panel**, as a `PlaneController` (`hw/plane_controller.h`): a controller's commands, or for a panel without one, the frames of each refresh, as the T5's are;
- **its controls**, each given to an action ([Actions and menus](menus.md));
- **its card**, on SPI as on these three ([Storage](storage.md));
- **its power**: the battery, USB power, switching off, and the ways of spending idle time, any of which it may say it cannot do ([Power](power.md));
- **finding itself**: a firmware looks for what only its own board has before it drives anything, since on another board the same pins may be anything.

Its firmware's size gets limits of its own (`app/firmware/size-limits`), and CI builds it as an entry in the matrix of its firmware job ([Checks](checks.md)).
