# The PaperS3

M5Stack's PaperS3 is a reader with a 960 by 540 panel, a touch panel, a battery, and a card slot.
Its ESP32-S3R8 is an ESP32-S3 with 8 MB of PSRAM in the chip, and the board has 16 MB of flash.
Like the [T5](t5.md), it has an ED047TC1 panel without a built-in controller, so the processor sends every frame of a refresh.

The PaperS3 has a separate firmware, which `tools/idf --board papers3` builds ([Other boards](building.md#other-boards)).
The PaperS3's code is in `hw/papers3`.
The firmware drives the panel only in a build with `-DBN_PAPERS3_PANEL=ON` ([The panel](#the-panel)).
[Devices](devices.md) compares the PaperS3 with the other devices.
The desktop does not simulate the PaperS3.

This document follows M5Stack's schematic (`sch_papers3_V1.0`) for the board's pins and parts, except where measurements on a PaperS3 differ from the schematic.

## The board's parts

On I2C (GPIO 41 for data, 42 for the clock):

| Address | Part | Used for |
|---|---|---|
| 0x51 | BM8563 clock | Detecting the board, and keeping the date and the time ([The clock](wall-clock.md)) |
| 0x68 | BMI270 motion sensor | Detecting the board by the chip's ID, 0x24 |
| 0x14 or 0x5D | GT911 touch controller | Reading touch ([Touch](#touch)) |

A PMS150G microcontroller controls the board's power and reads its one button ([Power](#power)).
The processor cannot read the button.

## Detecting the board

Before the firmware drives any other pin, it uses the I2C pins to check that it is running in a PaperS3 (`kPaperS3Board.Found()`, `hw/papers3/board.h`).
On another board, those pins may be connected to anything: on a T5, they are two lines of its panel.
The firmware probes twice, 2 ms apart.
In each probe, the clock's seconds must be a valid BCD number, and the motion sensor must return its chip ID.
After a failed check, the firmware frees the bus and [tries again](building.md#other-boards), up to three times.

When the firmware finds a PaperS3, it holds GPIO45 and GPIO46 low, which keeps the panel's power off.
Until then, the board's pull-downs hold both pins low.

## The panel

A firmware built with `-DBN_PAPERS3_PANEL=ON` drives the panel as the display (`hw/papers3/panel.h`).
It switches on the panel's high voltages at every refresh.
**Flash it only while the PaperS3's owner is watching:**

```
tools/idf --board papers3 -DBN_PAPERS3_PANEL=ON build
```

Without the option, the display's `Start()` fails, and the rest of the firmware runs as on a device whose panel is broken (`hw/s3panel/absent_panel.h`).

The [shared panel driver](panel-and-buttons.md#panels-driven-by-the-processor) sends the frames, on these pins.
The gate driver selects the row to drive, and the source driver drives the pixels of that row.

| Line | GPIO |
|---|---|
| Data, D0 to D7 | 6, 14, 7, 12, 9, 11, 8, 10 |
| The source driver's clock (CKH) and start (STH) | 16, 13 |
| The latch (LE) | 15 |
| The gate driver's clock (CKV) and start (STV) | 18, 17 |
| The bus's data-or-command line | 43 |

The panel has no data-or-command line, but the LCD unit's bus needs one.
GPIO43 is UART0's transmit line, which reaches only a test point on this board.
M5GFX, M5Stack's graphics library, uses GPIO46 for this line.
**Do not use GPIO46 for it, because GPIO46 switches on the panel's high voltages.**

As the reader holds the PaperS3, with the USB socket at the bottom, the panel is a quarter turn clockwise (`PanelTurn::kClockwise`).
The panel's first row is the right edge of the page, and its first column is the top.
The bezel hides none of the panel.

### The panel's voltages

Two pins control the panel's power:

- GPIO45 (EPD_PWR) powers the panel's logic, and also drives its output enable (XOE) and MODE1.
  The panel's drivers are therefore on whenever its logic has power.
- GPIO46 (BST_EN) switches on the boost converter and the charge pumps that make the panel's high voltages.

Resistors divide the negative voltage to make VCOM, so the firmware cannot set it.
The board does not report whether any of these voltages is up.
For each refresh, the firmware:

1. raises GPIO45 and waits 100 us;
2. drives the panel's lines;
3. raises GPIO46 and waits 10 ms;
4. sends the frames;
5. lowers GPIO46, waits 10 us, and lowers GPIO45, while it still drives the lines;
6. releases the lines.

The waits in steps 1 and 5, and the order of step 5, come from M5GFX's code for this board (`THIRD_PARTY.md`).
M5GFX waits only about 1 ms in step 3.
This firmware waits longer, because a frame that it sent while the voltages were still rising would drive its pixels too weakly.
The lines float for a moment before step 2, but cannot move a pixel while GPIO46 is low.

A PaperS3 finishes a refresh sooner than a T5, whose [power chip](t5.md#the-panels-voltages) needs longer to raise and to lower the voltages.

### The grays

The PaperS3 uses the T5's numbers of frames for black, white, and the grays (`kEd047tc1`).
Nobody has measured the grays on a PaperS3.

### Crashes during a refresh

A crash restarts only the processor, whose pins keep their levels.
The crash handler therefore lowers GPIO46, waits 10 us, and lowers GPIO45 before it saves the [crash report](diagnostics.md#crash-reports).
Nobody has tested this by crashing a PaperS3 during a refresh.

A reset of the whole chip releases both pins, and the board's pull-downs then switch the voltages and the logic off together.
Such resets come from the board's button, a computer over USB, a supply voltage that is too low, and the hardware watchdogs.
Reset or flash the device only while its firmware is idle ([When to reset or flash](building.md#when-to-reset-or-flash)).

## Touch

The touch panel is the only input that the firmware reads (`hw/papers3/input.cpp`).
It is a GT911, as on the T5, and the input converts its reports to the same events ([The buttons and touch](t5.md#the-buttons-and-touch)).
The controller's axes match the page as the reader holds the PaperS3: x runs across the page from 0 to 540, and y down the page from 0 to 960.
[Controls](book-viewer.md#controls) lists what a tap and a swipe do in a book.

## The card

The card has its own SPI bus: MOSI on GPIO 38, the clock on 39, MISO on 40, and select on 47 (`hw/papers3/card_bus.cpp`).
The bus runs at 20 MHz.
The card's DAT1 and DAT2 are not connected, so the firmware cannot use four-line SDMMC.

## Power

The power port (`hw/papers3/power.cpp`) measures two voltages with the chip's analog-to-digital converter, and reads the level of one pin:

| GPIO | Signal |
|---|---|
| 3 | The battery's voltage, halved by two resistors of 22 kΩ |
| 5 | USB_DET, the USB voltage through a divider |
| 4 | The state of the charger, an LGS4056H, which pulls the pin low while it charges |

The board has no battery gauge, so the firmware estimates the battery's level from its voltage alone, with a table that is [itself an estimate](battery-calibration.md).

USB power counts as present above `kPaperS3UsbPresentMv` on USB_DET.
A PaperS3 measured about 290 mV there with USB power, and 0 mV without.
The schematic's divider would give 2.5 V, and M5Stack's pin map puts the threshold at 200 mV.
A digital read of the pin always returns low.
The port measures the pin at most four times a second.
If the converter fails, the port keeps its last result, so that the chip does not sleep while a computer is connected.

The charge counts as done once the charger has been idle on USB power for `ChargeEnd::kRestUs`, with the battery's voltage at `kFullMv` or more.
The charger starts again when the battery's voltage has fallen to 4.0 V.

### Switching off

The PaperS3 sleeps by switching off ([The battery, and switching off](power.md#the-battery-and-switching-off)).
Choose [Sleep](settings.md#the-devices-settings-in-a-menu) in the book menu or in Settings, or leave the PaperS3 idle for ten minutes.
Press the power button once to wake the PaperS3.
With USB power present, the PaperS3 stays on.

The PMS150G switches the board on and off.
[M5Stack](https://docs.m5stack.com/en/core/PaperS3) gives the button three functions:

- A single click switches the board on, or resets it.
- A double click switches the board off.
- A hold while a computer is connected over USB starts download mode.

The processor starts only after the PMS150G has switched on the supply, so it cannot measure how long someone held the button.

To switch the board off, the port:

1. gives the card 200 ms to finish its last write;
2. checks that the charger is idle, and that each of eight new readings of USB_DET is at most `kPaperS3UsbPresentMv`;
3. drives GPIO44 low for 50 ms and high for 50 ms, up to five times, with the same check before each pulse.

The count and the timing of the pulses come from M5Stack's M5Unified library (`THIRD_PARTY.md`).
If the check fails or the board stays on, the port stops and releases the pin.
If the application was going to sleep, the firmware then restarts, because the application has already stopped.

The firmware also switches the PaperS3 off when its battery is low, under 3,400 mV ([Switching off when the battery is low](power.md#switching-off-when-the-battery-is-low)).
No PaperS3 has run its battery down that far.

### Testing the switch-off

This build signals the PMS150G to switch the board off after three minutes, and never powers the panel:

```
tools/idf --board papers3 -B "$PWD/build/fw-papers3-shutdown" -DBN_PAPERS3_PANEL=OFF \
  -DBN_POWER_CHECK=awake -DBN_POWER_CHECK_STOP_MV=5000 build
```

1. Insert a card, start the firmware, and disconnect USB within two minutes.
2. Wait until three minutes and ten seconds after the start.
   The picture on the panel does not change.
3. Click the power button once.
   Do this before you connect USB.
   Otherwise, you cannot tell whether the button or USB power started the board.
4. Wait ten seconds, and connect USB again.
5. Read the trace with `bn-trace --no-reset`.
   It shows the switch-off request in the last run's log, and the time at which the new run found USB power.

## Light sleep while reading

On battery, the chip sleeps lightly between turns of the loop while the book viewer waits for a touch ([Light sleep while reading](power.md#light-sleep-while-reading)).
A PaperS3 has slept this way for about five minutes with a book open.
It woke for touches, turned pages, and did not restart when USB power came back.
Nobody has measured how much power this saves.
While the chip is awake, its clock stays at 240 MHz, and the port refuses a lower clock, which nobody has tried on this board.

The chip wakes every 30 ms, and the input then reads the touch panel once.
A tap can therefore wait up to 30 ms longer than on a device that is awake.
The touch controller keeps its report until the firmware has read it, and a finger on the glass keeps the chip awake.

ESP-IDF switches the chip's pins off during light sleep, except the pins that the firmware keeps on:

- GPIO45 and GPIO46, which keep the panel's power off;
- GPIO44, where pulses make the PMS150G switch the board off;
- GPIO41 and GPIO42, the I2C bus;
- GPIO38, GPIO39, and GPIO47, the card's data-out, clock, and select lines.

The panel's driver keeps the chip awake during a refresh, until the voltages are down.

The firmware detects USB power within about a quarter of a second, and then keeps the chip awake while USB power is present.

Power management adds a few steps to each interrupt, which made refreshes about 1% longer on a PaperS3.

## Unused hardware

- The panel, in a build without `-DBN_PAPERS3_PANEL=ON` ([The panel](#the-panel)).
- A lower processor clock while idle ([Light sleep while reading](#light-sleep-while-reading)).
- The motion sensor, except to detect the board.
- The buzzer on GPIO21.

## The startup report

After the line that names the firmware, the PaperS3 prints on the console what it found on the board (`SayPaperS3Board()`, `hw/papers3/board.h`).
`bn-trace` shows the report among the console lines.
The report changes no setting on the board's chips, except that it switches off [the clock's unused output, alarm, and timer](wall-clock.md#the-pcf8563) if they are on.

```
Biblionaut 0.1.0-dev+6e023951 (papers3)
PaperS3: devices answer on I2C at 0x51 0x5D 0x68
PaperS3: clock: registers 00 to 0F: 08 00 B3 00 00 00 00 00 00 80 80 80 80 00 03 00
PaperS3: clock: not set
PaperS3: motion sensor: chip ID 24, a BMI270
PaperS3: touch: at 0x5D, product 39 31 31 00
PaperS3: battery: 3427 mV (3424 to 3436); USB power present (293 mV on USB_DET); charging
PaperS3: panel's power pins: logic (GPIO45) low, off, high voltages (GPIO46) low, off
PaperS3: PSRAM: 8192 KB, 8189 KB free; 256 KB written and read back correctly
```

In this report, the clock is not set: its date is all zeros.
The top bit of its seconds register (`B3`) shows that its supply voltage dropped.
