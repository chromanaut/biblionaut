# The Eegoread A4 and A4 Lite

Eegoread's A4 and A4 Lite are readers with a 768 by 552 panel, an ESP32-S3 with 16 MB of flash and 8 MB of PSRAM, a battery, a card slot, a touch panel and three keys.
The two are one board: the A4 has a front light, and the Lite has none.
One firmware, built as a separate board, runs on both: `tools/idf --board eegoreada4` ([Other boards](building.md#other-boards)).
Its code is in `hw/eegoreada4`.

The firmware drives the card, the three keys, the battery as its gauge measures it, switching off, the diagnostic stream, crash reports and the fonts partition.
It does not drive the panel, the touch panel or the light yet: drawing code finds a panel that fails to start ([What the firmware does not drive](#what-the-firmware-does-not-drive)).

The maker publishes no schematic.
The pins and parts in this document are those of FreeInk's notes on the A4, checked against what the maker's own firmware (V1.1.7) logs as it starts on an A4 and on an A4 Lite (`THIRD_PARTY.md`).

## The board's parts

On I2C (GPIO 2 for data, 1 for the clock):

| Address | Part | What the firmware does with it |
|---|---|---|
| 0x51 | PCF8563 clock | Detects the board by it, and reads it once, for the startup report |
| 0x62 | CW2015 battery gauge | Detects the board by it, and reads the battery through it ([Power](#power)) |
| 0x40 | GSLX680 touch controller | Detects the board by it where the gauge does not answer |
| 0x36 | LM3630A, which drives the A4's front light | Looks for it once, for the startup report |

On other pins:

| GPIO | What it is |
|---|---|
| 4 | High keeps the board's power on ([Power](#power)) |
| 5, 7 | Up and Down, low while the key is down |
| 8 | Power, high while the key is down |
| 6 | The card's power, on while low; on an older unit, the battery's divider ([Two kinds of unit](#two-kinds-of-unit)) |
| 38, 39, 40, 47 | The card's SPI bus: MOSI, the clock, MISO and select |
| 11 | High while the battery charges |
| 12 | High enables the light's driver |
| 3, 9 | The touch controller's reset and its interrupt |
| 42, 45, 21, 14, 13, 41 | The panel's SPI bus: the clock, data, select, data or command, reset and BUSY |

## Two kinds of unit

Newer units have the battery gauge, and on them GPIO6 switches the card's power: the card has power while the pin is low.
Older units have no gauge.
On them GPIO6 must be high for the battery's voltage to reach an analog pin (GPIO10), and the card has power whatever the pin's level.

The firmware uses both probes of the gauge from [board detection](#detecting-the-board) to set GPIO6.
If the gauge answers either time, the firmware drives GPIO6 low.
It drives GPIO6 high only if both probes get a negative acknowledgement.
If a bus error leaves the result uncertain, GPIO6 stays low to power a newer unit's card.
On an older unit that leaves the unused battery divider off.
The firmware does not read an older unit's battery, and no older unit has run it.

## Detecting the board

Before the firmware drives anything, it checks that it is running in an A4 or an A4 Lite (`IsEegoreadA4()`, `hw/eegoreada4/board.h`).
It looks twice, 2 ms apart, on GPIO 1 and 2 for the clock, whose seconds must be a valid BCD number, and for the gauge or the touch controller.
Either of the two will do, because an older unit has no gauge, and the touch controller may not answer while the maker's firmware holds it in reset, as it does while the device sleeps.

When it finds the board, the firmware drives GPIO4 high, which keeps the board's power on, and GPIO6 to the level its kind of unit needs.
It then releases any hold on the two pins.
The maker's firmware holds pins as it sleeps, and a hold outlasts a restart of the processor.
The firmware leaves the panel's pins alone.

## The keys

A timer reads the three keys every 5 ms (`hw/eegoreada4/input.cpp`): Up shows the previous page and Down the next, and Power held puts the device to sleep.
The firmware turns on the chip's pull-ups for Up and Down, and its pull-down for Power, whose pin the board drives high while the key is down.

## Power

The power port reads the battery's voltage from the CW2015 (`hw/eegoreada4/power.cpp`, `hw/eegoreada4/cw2015.h`).
Unless both probes found the gauge absent, the port tries to start it and retries once if that fails.
A later call to `Start()` can try again after a failure.
The gauge also works out how much of the battery's charge is left, from the voltage and a profile of the battery that the maker's firmware gave it; the startup report shows the percentage.
It measures no current, so the port reports none.

No pin is known that shows whether USB power is present.
The port counts USB power as present while the battery charges (GPIO11), or while a computer is at the other end of the cable, which the chip's own USB unit can tell.
So with a full battery on a wall charger, it reports none.

GPIO4 keeps the board's power on while it is high.
The port switches the device off by pulling the pin low, as the maker's firmware does when the battery is empty, and the Power key then starts it again.
The device also sleeps that way, as the X4 does ([Power](power.md#the-battery-and-switching-off)).
On USB power, the port instead keeps the chip awake, so that a computer can still reach it, and looks at the Power key every 20 ms; the key held for 0.6 s restarts the chip.
If USB power goes meanwhile, the port switches the device off.

On an A4 Lite, Power held on the battery switched the device off, and Power held again started it.
It kept running when its cable was pulled out, and a computer found it again once the cable was back in.

## What the firmware does not drive

- The panel, a UC8279C controller with two images in its memory and no waveforms of its own.
  In its place the firmware has a stand-in whose `Start()` fails, so the application runs as it does on a device whose panel did not start (`hw/s3panel/absent_panel.h`).
- The touch panel, and the Home key on it.
  The GSLX680 reports nothing until a firmware of its own has been sent to it, at every start.
- The A4's front light.
- The battery of an older unit ([Two kinds of unit](#two-kinds-of-unit)).
- The ways of using idle time: the processor stays awake and at full speed.
- The clock, beyond the startup report.

## The startup report

After the line that names the firmware, it prints on the console what it found on the board (`SayEegoreadA4Board()`, `hw/eegoreada4/board.h`).
The lines that every board's report has (the addresses that answer, the clock and the PSRAM) come from `hw/esp32/bring_up.h`.
It prints:

- which addresses answer on I2C;
- the clock's first sixteen registers;
- the battery's voltage and charge, the gauge's version, and whether the battery is charging;
- whether the light's driver answers, for which the firmware raises the driver's enable pin for a moment; the light stays off;
- which keys are down;
- the levels of the two power pins;
- and the PSRAM, of which it writes and reads back a quarter of a megabyte.

The report distinguishes an older unit from a gauge that answered but failed to start, and says when a bus error left the gauge's presence uncertain.
If a read fails, the report marks just that reading as unavailable.
A charge of 0 percent is a reading.

For example, on an A4 Lite:

```
Biblionaut 0.1.0-dev+e370cc60 (eegoreada4)
Eegoread A4: devices answer on I2C at 0x40 0x51 0x62
Eegoread A4: clock: registers 00 to 0F: 08 00 84 42 09 10 03 00 00 80 80 80 80 80 03 00
Eegoread A4: battery: 4189 mV, 100 percent, by a CW2015 (version 73); charging
Eegoread A4: front light: no LM3630A answers at 0x36
Eegoread A4: keys: Up (GPIO5) up, Down (GPIO7) up, Power (GPIO8) up
Eegoread A4: power pins: the board's (GPIO4) high, held on; GPIO6 low, the card's power on
Eegoread A4: PSRAM: 8192 KB, 8189 KB free; 256 KB written and read back correctly
```

In this report the clock has never been set: the top bit of its seconds register (0x84) reports that its voltage dropped, and its month is 0.

`bn-trace` shows the report among the console lines.
