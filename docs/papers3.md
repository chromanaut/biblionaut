# The PaperS3

M5Stack's PaperS3 is a reader with a 960 by 540 panel, an ESP32-S3R8 (an ESP32-S3 with 8 MB of PSRAM in the chip) with 16 MB of flash, a battery, a card slot, and a touch panel.
The processor generates each frame for the ED047TC1 panel, which has no built-in controller.
Two pins and a boost converter supply the panel's voltages.
The firmware is built for the PaperS3 as a separate board, `tools/idf --board papers3` ([Other boards](building.md#other-boards)), and the PaperS3's code is in `hw/papers3`.

The firmware drives the card, touch, the battery's voltage, whether USB power is present and whether the battery is charging, the diagnostic stream, crash reports, and the fonts partition.
Only a firmware built with `-DBN_PAPERS3_PANEL=ON` drives the panel as the display ([The panel](#the-panel)); in any other build, drawing code finds a panel that fails to start.
The pins and parts in this document are those of M5Stack's schematic for the board (`sch_papers3_V1.0`), except where the board was measured to differ.

## The board's parts

On I2C (GPIO 41 for data, 42 for the clock):

| Address | Part | What the firmware does with it |
|---|---|---|
| 0x51 | BM8563 clock | Detects the board by it. Keeps the date and the time ([The clock](wall-clock.md)) |
| 0x68 | BMI270 motion sensor | Detects the board by its chip ID, 0x24 |
| 0x14 or 0x5D | GT911 touch controller | Reads it every 5 ms for touch ([Touch](#touch)), and every 30 ms while the chip [sleeps between turns](#light-sleep-while-reading) |

The card is on its own SPI bus: MOSI on GPIO 38, the clock on 39, MISO on 40, and chip select on 47, at 20 MHz (`hw/papers3/card_bus.cpp`).

A Padauk PMS150G microcontroller owns the board's power and its one button, which the processor cannot read.
It switches the board on when the button is pressed, and the board stays on while the PMS150G keeps it on, whether USB power is present or not.
M5Stack's factory firmware switches the board off when it has been idle for a while.

## Detecting the board and holding the panel's power off

Before the firmware drives anything, it checks that it is running in a PaperS3 (`kPaperS3Board.Found()`, `hw/papers3/board.h`).
It looks twice, 2 ms apart, for the clock and the motion sensor on GPIO 41 and 42: the clock's seconds must be a valid BCD number, and the motion sensor's chip ID must be 0x24.
After a look that fails, it frees the bus and [looks again](building.md#other-boards), up to three times.
On another board those pins may be connected to anything (on a T5, its panel's STH and LE), and the firmware does nothing else with them.

When it finds a PaperS3, the firmware makes GPIO45 and GPIO46 outputs and holds them low, as the board's pull-downs already hold them.
GPIO45 powers the panel's logic, and GPIO46 switches on the voltages that drive its pixels ([The panel](#the-panel)), so the panel stays without power.

## Touch

The touch panel reports where a finger lands, and the screen decides what a touch there does (`hw/papers3/input.cpp`, and `hw/parts/gt911.h` for the controller).
When a finger lands, the input queues a touch event with the place on the page, in thousandths of the way across and down (`core::InputEventKind::kTouch`).
As the finger slides, it queues move events, and when the finger lifts, a lift event, as the T5's input does ([The buttons and touch](t5.md#the-buttons-and-touch)).
A finger counts as lifted 30 ms after a report shows no finger on the panel, or when no report has come for 100 ms (`hw/touch_contact.h`).
The input ignores the glass until the first page is shown ([Touches as the device starts](panel-and-buttons.md#touches-as-the-device-starts)).
If the touch controller does not answer as the input starts, the timer that reads it looks for it up to ten times a second until it does (`hw/look_again.h`).
Tap the left third to go back a page and anywhere else, including the middle, to go forward.
Swipe down from the top edge to open the [book menu](book-viewer.md), tap the item you want or Back, and drag [sliders](controls.md) to change their values.
The [test pattern](panel-and-buttons.md) and the [drawings](drawing-viewer.md) use the same swipe for their own actions.

The PaperS3 is read in portrait, with the USB socket on the bottom edge.
The touch panel reports in that orientation, x across the page up to 540 and y down it up to 960, so the firmware neither swaps nor flips its axes.
On a PaperS3, touches near the four corners read (60, 37) at the top left, (519, 56) at the top right, (478, 884) at the bottom right, and (53, 890) at the bottom left.

## Power

The board has no battery gauge: the power port reads the battery's voltage, and reports no current (`hw/papers3/power.cpp`).
So the battery's level comes from its voltage alone, by an [estimated table](battery-calibration.md) ([How much charge is left](power.md#how-much-charge-is-left)).
If the converter or either channel fails to start, the port retries once.
A later start can try again, keeping the converter if only a channel failed.
The startup report takes the USB voltage and the presence of USB power from the same samples.
If all samples of either voltage fail, the report marks that reading as unavailable.

- The battery's voltage reaches GPIO3 halved by two resistors of 22 kΩ, and the port averages 64 readings of the converter, calibrated by the chip's own curve fitting.
- USB power reaches GPIO5 (USB_DET) through a divider, and the port counts it as present above 100 mV on the pin.
  The schematic's divider would put 2.5 V on the pin, but a PaperS3 measured about 290 mV with USB power present and 0 mV without, and M5Stack's pin map counts USB as present above 200 mV.
  A digital read of the pin always returns low, so the port measures its voltage with the converter.
  The loop asks for USB power at every turn, and the port measures at most four times a second and keeps the last answer in between (`hw::SupplyPoll`, `hw/usb_supply.h`).
  If the converter fails, that answer stays, so a failure does not let the chip sleep while a computer is connected.
- The charger, an LGS4056H, pulls GPIO4 low while it charges.
  The port takes the charge to be done once USB power is present, the charger has not charged for 10 s, and the battery reads at least 4,050 mV.
  The charger begins again when the battery has fallen to 4.0 V (its datasheet).

On battery, choose [Sleep](book-menu.md#its-lists) in the book menu or leave the book or library idle for ten minutes.
The reader checks for USB power before saving the page and putting the panel to sleep.
On USB power the device stays awake.
Press the power button once to wake the device.
The [schematic](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/517/sch_papers3_V1.0.pdf) connects the button to the PMS150G.
The ESP32 starts after the PMS150G switches on the supply and cannot measure how long the reader held the button.
[M5Stack](https://docs.m5stack.com/en/core/PaperS3) assigns a single click to power on or reset, a double click to power off, and a hold with a computer connected over USB to download mode.

The reader also switches the device off by itself once the battery has read under 3,400 mV three times, a minute apart, without USB power ([Switching off when the battery is low](power.md#switching-off-when-the-battery-is-low)).
The [battery's estimated table](battery-calibration.md) puts its 0% at that voltage.
No PaperS3 has yet run its battery down to it.

Both the reader and the [power check](power.md#keeping-a-record-of-the-battery) ask the PMS150G to switch the PaperS3 off on battery.
The port gives the card 200 ms to finish writing.
It drives GPIO44 low for 50 ms and high for 50 ms up to five times, following M5Stack's signal timing (`THIRD_PARTY.md`).
Before enabling the pin and before each pulse, the port checks that the charger is idle and all eight fresh USB_DET readings are at most 100 mV.
A failed sample stops the sequence.
If the board stays on, the port releases the pin and logs the failure.
If USB power returns during the last refresh or the board fails to switch off, the firmware restarts the reader.

The following build tests shutdown after three minutes without powering the panel.

```
tools/idf --board papers3 -B "$PWD/build/fw-papers3-shutdown" -DBN_PAPERS3_PANEL=OFF \
  -DBN_POWER_CHECK=awake -DBN_POWER_CHECK_STOP_MV=5000 build
```

Use a card and unplug USB within two minutes of startup.
The test requests shutdown after three minutes.
The e-ink image stays unchanged throughout the test.
After another ten seconds, click the power button once, wait ten seconds, and reconnect USB.
Read the buffered trace with `bn-trace --no-reset` to check the previous log's shutdown request and the new run's USB connection time.
Connecting USB before pressing the button would make it hard to tell what started the board.

### Light sleep while reading

On its battery, the chip sleeps lightly between turns of the loop while the book viewer waits for a touch ([Light sleep while reading](power.md#light-sleep-while-reading)).
Its clock stays at 240 MHz while it is awake, and the port refuses a lowered clock, which nobody has tried on this board.
A PaperS3 has slept this way on its battery with a book open, for about five minutes: it woke for touches, turned pages, stayed on, and did not restart when USB power came back.
How much of that time it slept, and what the sleep saves, has not been measured.

The chip wakes every 30 ms, and the input then reads the touch panel once.
So a tap can wait up to 30 ms longer than on a device that is awake.
The touch controller keeps its report until the firmware has read it, and a finger on the glass keeps the chip awake until it has lifted, so the readings of a swipe or a drag come every 5 ms as before.

While the chip sleeps, ESP-IDF switches its pins off, apart from those that the firmware keeps as they are:

- GPIO45 and GPIO46, which keep the panel's logic and its high voltages off, as the board's own pull-downs do too.
  The panel's driver keeps the chip awake from before it powers the panel until the voltages are down (`hw/s3panel/panel_controller.h`).
- GPIO44, on which the PMS150G takes pulses as a request to switch the board off.
  The chip's own pull-up holds the line high, and would otherwise go off and on again at every turn.
- GPIO41 and GPIO42, the I2C bus.
- GPIO38, GPIO39, and GPIO47, the card's data-out, clock, and select lines.

The port measures USB_DET at most four times a second ([Power](#power)).
So the device notices a cable within about a quarter of a second, and then stays awake for as long as USB power is present.
Before the port switches the board off, it measures again.

Power management adds a few steps to each interrupt, also to the one that ends each row of a refresh.
A PaperS3 on USB power ran the same page turns with and without it ([Measuring reader responsiveness](x4-responsiveness.md)): `burst`, `follow`, `paced`, and `advance`, three times each, in two builds.
These are the medians:

| Refresh | Without: time | With: time | Without: late rows | With: late rows |
| --- | ---: | ---: | ---: | ---: |
| Fast | 278.0 ms | 280.8 ms | 40 | 48 |
| Half | 532.2 ms | 538.4 ms | 25 | 41 |
| Full | 919.3 ms | 927.8 ms | 33 | 41 |

The latest row finished 35 us past its time without power management and 31 us with it.
[Row timing and bus failures](panel-and-buttons.md#row-timing-and-bus-failures) explains how the controller counts late rows.

On USB power the chip never sleeps.
On battery, three fast refreshes of other pages, turned by touch, took 281 to 291 ms and had 61, 185, and 436 late rows; nobody has compared the same pages on battery and on USB power yet.

## The panel

A firmware built with `-DBN_PAPERS3_PANEL=ON` drives the panel as the display (`hw/papers3/panel.h`).
It switches on the panel's high voltages at every refresh.
Flash it only while the PaperS3's owner is watching:

```
tools/idf --board papers3 -DBN_PAPERS3_PANEL=ON build
```

The PaperS3 uses the [shared panel driver](panel-and-buttons.md#panels-driven-by-the-processor) and the same ED047TC1 settings as the T5 (`kEd047tc1`).
The [refresh task](architecture.md#sharing-work-between-tasks) drives the frames on core 1.

The PaperS3's pins are those of M5Stack's schematic and of M5GFX for the board: the data on GPIO 6, 14, 7, 12, 9, 11, 8, and 10, the source driver's clock on 16 and its start line on 13, the latch on 15, and the gate driver's clock on 18 and its start on 17.
The LCD unit's bus needs a data-or-command line, which the panel lacks; the firmware puts it on GPIO43, UART0's transmit line, which on this board reaches only a test point.

GPIO45 powers the panel's logic and also drives its output enable and MODE1, so the panel's drivers are enabled whenever its logic is powered.
GPIO46 switches on a boost converter and charge pumps, which make the panel's high voltages; VCOM comes from the negative one through a divider, so the firmware cannot set it.
The board reports nothing about these voltages.
A refresh therefore:

1. raises GPIO45 and waits 100 us;
2. drives the panel's lines;
3. raises GPIO46 and waits 10 ms by the microsecond clock, ten times as long as M5GFX waits on this board, because nothing reports when the voltages have arrived;
4. sends the refresh's frames;
5. lowers GPIO46, waits 10 us, and lowers GPIO45, while the lines are still driven, as M5GFX does on this board;
6. lets the lines go.

While GPIO46 is low, the lines that float for a moment before step 2 cannot move a pixel.
If the [bus stalls](panel-and-buttons.md#row-timing-and-bus-failures) during step 4, the controller starts step 5 within 9.5 ms.

A crash restarts only the processor, and its pins keep their levels meanwhile.
So a crash in the middle of a refresh would leave the voltages up and the panel's drivers on until the firmware has started again and found the board.
The crash handler therefore first lowers GPIO46, waits 10 us, and lowers GPIO45, before it saves the report ([Crash reports](diagnostics.md#crash-reports)).
No PaperS3 has yet crashed in the middle of a refresh to try it.
A reset of the whole chip releases both pins, and the board's pull-downs then take the voltages and the logic down together: the board's button, a computer that resets the chip over USB, a supply that falls too low, and the hardware's own watchdogs.
As the firmware finds the board, it lowers both pins in the same order.

On a PaperS3, a fast refresh of the test pattern took 274 to 280 ms and a full refresh 909 ms, where the T5 takes about 495 ms and 1,130 ms until its voltages are down.
Most of the difference comes from the [T5's power chip](t5.md#the-panel), which takes about 33 ms to raise the voltages and 180 ms to lower them.
Only the first interval delays the page being shown.
Between 2 and 7 of a fast refresh's 4,320 rows [stayed driven past their deadline](panel-and-buttons.md#row-timing-and-bus-failures).
These figures come from a firmware without power management.

The panel is wider than it is tall, and the PaperS3 is read in portrait.
The panel lies in the PaperS3 as in the T5, turned a quarter clockwise (`PanelTurn::kClockwise`): held to read, with the USB socket at the bottom, the panel's first row is the right edge and its first column the top.
The test pattern shows it: its letter F, which marks the panel's first pixel, appears at the top right, turned a quarter clockwise.
The bezel shows the whole of the panel, with a margin of unused glass around the pattern's frame, where the T5's bezel hides up to 15 pixels.

## What the firmware does not drive

- The panel, in a firmware built without `-DBN_PAPERS3_PANEL=ON`.
  In the panel's place, such a firmware has a stand-in controller whose `Start()` fails, so the application runs as it does on a device whose panel did not start (`hw/s3panel/absent_panel.h`).
- A lowered clock when idle ([Light sleep while reading](#light-sleep-while-reading)).
- The motion sensor, beyond detecting the board.
- The buzzer on GPIO21.

## The startup report

After the line that names the firmware, the PaperS3's firmware prints on the console what it found on the board (`SayPaperS3Board()`, `hw/papers3/board.h`).
The lines that every board's report has (the addresses that answer, the clock, and the PSRAM) come from `hw/esp32/bring_up.h` and `hw/esp32/board_clock.h`.
It changes no setting on the board's chips, except that it switches off [the clock's unused output, alarm, and timer](wall-clock.md#the-pcf8563) if they are on.
It prints:

- which addresses answer on I2C;
- the clock's first sixteen registers as the firmware found them, and the time it keeps, or `not set`;
- the motion sensor's chip ID;
- the touch controller's product;
- the battery's voltage, whether USB power is present with the voltage on USB_DET, and whether the battery is charging;
- the levels of the panel's two power pins;
- and the PSRAM, of which it writes and reads back a quarter of a megabyte.

For example:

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

In this report the clock is not set: the top bit of its seconds register (0xB3) reports that its voltage dropped, and its date is all zeros.

`bn-trace` shows the report among the console lines.
