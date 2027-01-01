# Devices

Biblionaut runs on the devices in the first table below.
**Check your device's model before you flash it.**
Biblionaut runs on the original X4, but not on the [X4 Classic](#xteink-x4-classic) or the [X4 Pro](#xteink-x4-pro).
It runs on an X3 only if the panel has a UC8253 controller.

- [Install the reader on an X4 or X3](building.md#install-the-reader-on-an-x4-or-x3)
- [Select another board and enable its panel](building.md#other-boards)
- [Compare hardware support](#what-the-firmware-drives-on-each-device)
- [Simulate a device on the desktop](panel-and-buttons.md#desktop-simulation)
- [Add a board](#a-firmware-for-another-device)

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

The X4 and the X3 share one firmware, which detects at startup which of the two it is running on ([Which device](building.md#which-device)).
The A4 and the A4 Lite share another.
Each of the other devices has its own firmware, and the `--board` option of `tools/idf` chooses which one to build ([Other boards](building.md#other-boards)).

## What the firmware drives on each device

Every firmware reads the card, the battery, and the fonts image in flash.
The table compares the rest.
"Not tried" means that the code exists, but nobody has tried it on that device.

| | X4 | X3 | T5 | PaperS3 | E-Ink 4 Plus | Eegoread A4 | E-Ink 4 |
|---|---|---|---|---|---|---|---|
| Panel, in black, white, and two grays | Yes | Yes | With `-DBN_T5_PANEL=ON` | With `-DBN_PAPERS3_PANEL=ON` | With `-DBN_METALIO4PLUS_PANEL=ON` | Yes | Yes |
| Controls | Seven buttons | Seven buttons | Two buttons and touch | Touch | Four side keys and touch | Three keys and touch | Four side keys and touch |
| Front light | None | None | [Yes](t5.md#the-light) | None | [Brightness and warmth](metalio4plus.md#the-front-light), if the device has a light | [Brightness and warmth](eegoreada4.md#the-front-light) on the A4, none on the Lite | None that the maker's firmware drives |
| Battery readings | Voltage | Voltage and current | Voltage and current | Voltage | Voltage and current | Voltage and percentage | Voltage and current |
| [Battery level](power.md#how-much-charge-is-left) | From the voltage | Counted, from an estimated model | Counted, from a measured model | From the voltage | Counted, from an estimated model | From the gauge | Counted, from an estimated model |
| USB power | Yes | Not detected | Yes | Yes | Yes | While it charges, or from a computer | While it charges, or from a computer |
| Switching off | Yes | No | On its battery | On its battery | Not tried | On its battery | Not tried |
| [Switching off when the battery is low](power.md#switching-off-when-the-battery-is-low) | No: needs a measured limit | No | Yes | Not tried | Not tried | No: needs a measured limit | No: needs a measured limit |
| [Light sleep while reading](power.md#light-sleep-while-reading) | Yes | No | Not tried | Yes | Not tried | Not tried | Not tried |
| [Sleep](panel-and-buttons.md#sleep) when Power is held | Yes | No | No | No | Yes | Yes | Not tried |
| [Sleep when nobody uses the device](power.md#sleep-when-nobody-uses-the-device) | Yes | No | Yes | Yes | Yes | Yes | Not tried |
| [Clock](wall-clock.md) | None | Yes, if the driver knows [its chip](wall-clock.md#the-x3s-clock) | Yes | Yes | Yes | Yes | Yes |
| [Crash reports](diagnostics.md#crash-reports) | Yes | Yes | Yes | Yes | Not tried | Not tried | Not tried |
| [Desktop simulation](panel-and-buttons.md#desktop-simulation) | Yes, the default | Yes | Yes | No | No | Yes | Yes |

An import has more memory on a device with PSRAM than on the X4 and the X3 ([Import memory budgets](memory-budgets.md)).

### The X4

The X4 sleeps by switching itself off, and starts again when someone holds Power ([Power](power.md)).
The chip could sleep instead, but this project has not found which parts of the board the firmware must switch off for that to save power.

If you plug the X4 into a computer while the chip sleeps lightly, the chip restarts.
This project has not found the cause.

Reports say that Xteink no longer sells the X4.
It sells the [X4 Classic](#xteink-x4-classic) in its place, which has an ESP32-S3 and cannot run this firmware.

### The X3

The X3's controller stores no waveforms, so the firmware sends one before every refresh ([The X3's panel](panel-and-buttons.md#the-x3s-panel)).
Reports say that later X3s have another controller, a UC8279D, which the firmware does not drive.

A BQ27220 gauge measures the battery.
It is on the same I2C bus as the [clock](wall-clock.md#the-x3s-clock), on the pins that the firmware [probes](building.md#which-device) to distinguish an X3 from an X4.

The firmware cannot switch the X3 off or put it to sleep, and cannot detect USB power.
This project has not found the pins for these functions.

### The T5, the PaperS3, and the Metalio E-Ink 4 Plus

The panels of these three boards have no controller.
The processor generates every frame of a refresh, and switches the panel's high voltages on and off.
**Flash a firmware that drives one of these panels only while the device's owner watches the panel.**
A build drives the panel as its display only with the switch in the table above.

- **[The T5](t5.md)** is LilyGo's board H752-01, the T5 S3 Pro's without LoRa and GPS.
  LilyGo's page for the Lite lists the pins of an older board.
  The firmware cannot read the power key, which wakes the board when someone holds it.
- **[The PaperS3](papers3.md)** has the T5's panel, but no power chip for it: the processor's own pins switch the voltages.
  A microcontroller controls the board's power and reads its only button, so the firmware cannot read the button either.
- **[The Metalio E-Ink 4 Plus](metalio4plus.md)** has an ESP32-S31, a chip with two RISC-V cores.
  This project has no datasheet for its panel, so the firmware uses the steps of the T5's refreshes.
  Measurements on the device gave the frame counts for [the grays](metalio4plus.md#the-grays).
  The device also has a camera, a microphone, and a speaker, and one model has 4G.
  The firmware uses none of these.

On the T5 and the PaperS3, the book menu has Sleep, because holding Power cannot put the device to sleep.

### The Eegoread A4 and A4 Lite

The [A4 and the A4 Lite](eegoreada4.md) are one board, and the A4 also has a front light.
One firmware runs on both, and shows the [Light page](book-menu.md#the-light) if the light's driver answers at startup.
Older units have no battery gauge, so there the firmware measures the battery's voltage on an analog pin.
Nobody has run the firmware on an older unit.

This project has no datasheet for the panel's controller.
The controller stores no waveforms, and this project knows only those of the maker's firmware.

### The Metalio E-Ink 4

The [Metalio E-Ink 4](metalio4.md) has the X4's panel controller, and one driver drives both.
Its controller stores no waveforms, so the firmware sends one before every refresh ([The panel](metalio4.md#the-panel)).
The device also has a motion sensor, a Bluetooth audio module, and, on some units, a 4G modem.
The firmware uses none of these ([What the firmware does not drive](metalio4.md#what-the-firmware-does-not-drive)).

## Similar devices

These e-ink readers use the same chips, but Biblionaut does not support them, and nobody has tried it on one.
The statements below come from each maker's schematics and code or, if there are none, from other open firmware for the device and from reviewers' reports.

| Device | Chip | Panel |
|---|---|---|
| Xteink X4 Classic | ESP32-S3, 8 MB of PSRAM | 4.3 in, 800 by 480; an SSD1677, a UC8179, or a UC8279, depending on the unit |
| Xteink X4 Pro | ESP32-S3, 8 MB of PSRAM | The X4's glass; an SSD1677, a UC8179, or a UC8279, depending on the batch |
| M5Stack PaperMono | ESP32-S3, 8 MB of PSRAM | 3.97 in, 800 by 480; an SSD1677 |
| BOOX Picco | ESP32-S3; sources disagree on PSRAM | 3.97 in, 800 by 480; controller not stated |

### Xteink X4 Classic

Xteink sells the X4 Classic, also called the X4 V2, in the X4's place.
It is a different device, with the X4 Pro's board and 16 MB of flash.
Units have different panel controllers, so a firmware must detect which controller a unit has.

- **Controls**: eight buttons, each on its own pin: a page button on each side, Power, and four under the panel.
- **Card**: on SDMMC, with one data line.
- **Battery**: 920 mAh (reported), with a CW2017 gauge, which gives no readings until a firmware sends it a profile of the battery.
- **Other parts**: a clock and a motion sensor on I2C, and no front light.

A firmware for it needs its own board, with drivers for the gauge, the UC8179, and the UC8279.

### Xteink X4 Pro

The X4 Pro has 16 MB of flash.
Reports say that the X4's waveforms work on a unit with an SSD1677.

- **Controls**: touch (a GT911), a page button on each side, Power, and a Home key on the touch panel.
- **Front light**: warm and cool, each dimmed by its own PWM.
- **Card**: on SDMMC, with one data line.
- **Battery**: 1,100 mAh (reported), with the X4 Classic's gauge.

A firmware for the X4 Pro needs the same drivers as a firmware for the X4 Classic, and also drivers for touch and the light.
The two devices connect the panel to different pins.

### M5Stack PaperMono

The PaperMono's SSD1677 is the X4's controller, on SPI.
An I/O expander of M5Stack's own design controls the panel's reset and power.
M5Stack's power microcontroller, the M5PM1, dims the front light, which has one color.
The device has touch (an FT6336) and two buttons.
It also has NFC and LoRa, except in a Lite model.
M5Stack calls the waveforms in its own library unstable, and recommends a full refresh after about ten fast ones.

A firmware for it could use the X4's panel driver, and needs drivers for the expander and the power microcontroller.

### BOOX Picco

BOOX's page states 8 MB of PSRAM, but an analysis of the Picco's firmware finds none.
Without PSRAM, a firmware would have as little memory as on the X4 and the X3.
The sources do not state the panel's controller or its grays, and nobody has published the pins or a list of parts.

The device has page buttons, a power button, a mode switch, touch, a front light of two colors, a 920 mAh battery, and a microSD card.
Its own firmware is derived from CrossPoint.
The sources do not state whether it accepts other firmware, and BOOX states that other firmware voids the warranty.

## A firmware for another device

A new device is a board (`BN_BOARD`) with its own directory under `hw/`.
`app/firmware/components/bn_hw` chooses the files of each board ([The hardware layer](architecture.md#the-hardware-layer)).
A board implements the interfaces of `core` and `hw`:

- **Its panel.**
  For a panel with a controller, write a `PlaneController` (`hw/plane_controller.h`), which sends the controller's commands, and use it with `PlanePanel`.
  For a panel without one, write a `LevelController` (`hw/level_controller.h`), which generates the frames of each refresh, and use it with `LevelPanel`.
- **Its controls.**
  Map each control to an action ([Actions and menus](menus.md)).
- **Its card**, on SPI as on every board ([Storage](storage.md)).
- **Its power**: the battery, USB power, sleep, and switching off.
  The port may report that it cannot do one of these ([Power](power.md)).
- **Its detection.**
  Another board can have any part on the same pins.
  So a firmware must find parts that only its own board has before it drives any other pin ([Other boards](building.md#other-boards)).

Give each of the board's firmwares its size limits in `app/firmware/size-limits`, and an entry in the matrix of its job in CI ([Checks](checks.md)).
