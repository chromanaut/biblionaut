# Power

`core::Power` (`core/power.h`) is the interface to the device's battery, which each device's port implements.
The application uses it to read the battery, to detect USB power, to set how the chip spends idle time (a `PowerMode`), and to put the device to sleep or switch it off.

Three terms are easy to confuse:

- **Light sleep** is a way to spend idle time.
  The chip enters and leaves light sleep many times a second, and keeps everything in memory ([Light sleep while reading](#light-sleep-while-reading)).
- **Sleep** begins when the reader holds Power, chooses Sleep in a menu, or [leaves the device idle](#sleep-when-nobody-uses-the-device).
  The device then uses as little power as it can, and the application [starts again](panel-and-buttons.md#sleep) when the reader wakes the device.
- **Switching off** disconnects the battery.
  The application does this when [the battery is low](#switching-off-when-the-battery-is-low), and most devices also sleep this way.

## The battery, and switching off

| Device | Battery readings | Sleep mode | To wake it |
|---|---|---|---|
| X4 | Voltage, on an analog pin | Off | Hold Power |
| X3 | BQ27220 gauge | None: it stays awake | |
| T5 | BQ27220 gauge | Off | Hold Power |
| PaperS3 | Voltage, on an analog pin | Off | Press Power |
| Metalio E-Ink 4 Plus | BQ27220 gauge | [Light sleep, with its board parked](metalio4plus.md#power) | Hold Power |
| Eegoread A4 and A4 Lite | CW2015 gauge, or an analog pin on older units | [Off](eegoreada4.md#power) | Hold Power |
| Metalio E-Ink 4 | BQ27220 gauge | [Off](metalio4.md#power) | Hold Power |

The firmware of the T5 and the PaperS3 cannot read the Power key, so their menus offer [Sleep](settings.md#the-devices-settings-in-a-menu) (`Power::Controls()`).

**The X4** (`hw/x4/power.cpp`) has one pin that shows USB power, and another that keeps the battery connected while the pin is high.
To switch the device off, the port pulls the second pin low, makes the chip hold the pin at that level, and enters deep sleep.
On battery, the chip then has no power until someone presses Power.
If someone plugs in a cable at that moment, the chip keeps its power, and the hold stays on the pin through the next restart.
With the pin still low, the device would lose its power when someone unplugs the cable.
So the firmware releases the hold at every start (`X4ReleaseHoldPin()`, `hw/xteink/power.h`).

**The X3** (`hw/x3/power.cpp`) uses the X4's battery and USB pins for I2C, so the firmware [detects the device](building.md#selecting-a-device) before it selects a power port.
The firmware cannot put an X3 to sleep or switch it off.
This project knows no pin that shows USB power on an X3, so the port reports none.

**The BQ27220** (`hw/parts/bq27220.h`) measures the current and counts the charge that leaves and enters the battery.
It reports very small currents as zero, so use its count over a long run to measure what light sleep uses.

`hw::VoltagePin` (`hw/esp32/analog_pin.h`) measures the voltage of a battery without a gauge.

**The T5** (`hw/t5/power.cpp`) switches off through its charger's ship mode, which disconnects the battery.
USB power keeps the board running in that mode, and the command would only stop the charge.
So the port sends the command only after a fresh reading from the charger confirms battery power.
If `Sleep()` leaves the board with power, the port restarts the firmware so that it responds to input again.
The port does not use deep sleep, because the chip could not detect the Power key from there.

**While USB power is present**, the X4, the Eegoread A4, and the Metalio E-Ink 4 keep the chip awake instead of switching off, so that a computer can still reach it (`hw/esp32/usb_wait.h`).
Holding Power then restarts the chip.
When USB power ends, the port switches the device off.

On the desktop, `hw/desktop/sim_power.h` simulates a battery.
`BN_BATTERY_MV` sets its voltage, `BN_ON_BATTERY` removes the USB power, and `BN_BATTERY_MA` adds a gauge that measures the given current.

## Holding Power to start

On the X4, the Eegoread A4, and the Metalio E-Ink 4, any press of Power connects the battery, even a bump of the key in a bag.
After a start from power-off on battery, the key must therefore stay down until the chip has run for `core::kHoldUs`, 0.6 s.
Otherwise, the firmware switches the device off again (`hw/esp32/start_press.h`).

The firmware prepares the first page during that time.
Only the panel's first refresh waits for the key (`StartPress::Confirm()`), so a bump never changes what the panel shows.
On the A4, the front light can come on before that refresh, if the reader left it on.

The panel's driver calls `Confirm()` in the application's task, so the firmware never cuts the power during a write to the card.

A USB cable can also start a device, with no key down, so the firmware does not switch off if the port finds USB power.
The A4 and the E-Ink 4 detect a computer only once it communicates with the chip, so `Confirm()` checks for USB power after the wait.
Neither can detect a wall charger while the battery is full.
If someone plugs in a charger then, the device may start briefly and switch off again.

After a restart, or a start from deep sleep, the key does not have to stay down.
Nobody has tried a bump on these devices yet.

## Battery level

The application calculates the battery's level in percent (`settings/battery_level.h`).
Each port has a model of its battery (`core::Power::Model()`): the capacity, and the voltage at each tenth of the charge.
Only the T5's model comes from a measurement ([Calibrating the battery gauges](battery-calibration.md)).

The source of the level depends on the device:

| Source | Devices |
|---|---|
| The charge that a gauge counts | T5, X3, Metalio E-Ink 4, and Metalio E-Ink 4 Plus |
| The percentage from a gauge that has a profile of the battery | Eegoread A4 and A4 Lite |
| The voltage | X4, PaperS3, and older Eegoread units without a gauge |

### Counting the charge

The BQ27220's percentage depends on settings that describe the battery.
The T5's gauge has TI's default settings, for a battery of twice the capacity, and read 0% for the last seven hours of a 22-hour discharge.
The charge that the gauge counts from the current does not depend on those settings, so the application uses only that count.

- When the port reports [the end of a charge](#the-end-of-a-charge), the level is 100%.
  The level then follows the charge that the gauge counts out of the battery and back in, as a share of the model's capacity.
- Before the first full charge, the level starts from the battery's voltage, by the model's table, and counts from there.
  While a battery charges, its voltage is higher than the table gives for its charge, so there is no level until the charging ends.
- If the count falls below its value at 100%, the level is 100% again.
  Either the gauge has cleared its count because it considers the battery full, or the level had started too low.
- If the count moves by more than a quarter of the capacity between two readings, a minute apart, the level is also 100%.
  No current moves the count that far, so the gauge has cleared a count that was below zero.

### Following the voltage

If nothing counts the charge, the level is the percentage that the model's table gives for the voltage.
A refresh or a write to the card lowers the voltage for a moment, so the application uses the median of the last `BatteryLevel::kVoltages` readings, one a minute.
The level rises only when the median gives at least `kLeastRise` percent more, so that noise in the readings does not move the level up and down.

There is no level while the battery charges.
The X4 cannot detect the end of a charge, so it shows no level on USB power.

This level is less accurate than a counted level, because the voltage hardly changes in the middle of a discharge, and also depends on the load and the temperature.

### The gauge's percentage

The Eegoread's CW2015 measures no current.
It calculates the percentage from the voltage and from a profile of the battery, which the maker's firmware wrote to the gauge.
The level is that percentage.

Once a gauge has given a level, the level stays the same while the gauge does not answer.

### The end of a charge

The T5's charger reports that the charge is done, and the Metalio E-Ink 4 Plus's port [determines it](metalio4plus.md#power) from its charger's status.
The other ports, except the X4's, infer the end of a charge (`hw/charge_end.h`).
Three conditions must hold for 10 s: USB power runs the device, no charge enters the battery, and the battery's voltage is close to that of a full battery.

| Device | Sign that no charge enters the battery | Least voltage |
|---|---|---|
| X3 | The gauge measures no current | 4,050 mV |
| Metalio E-Ink 4 | The gauge measures no current | 4,300 mV |
| PaperS3 | USB power is present, and the charger's pin shows no charging | 4,050 mV |
| Eegoread A4 | A computer is connected, and the charger's pin shows no charging | 4,050 mV |

The port then reports the charge as done until the battery charges again or USB power ends.
Nobody has watched a charge to its end on any of the devices in the table.

### Limits

- A level from an estimated model can be [tens of percent off](battery-calibration.md#the-accuracy-of-an-estimate).
- The level is only in memory, so a counted level starts from the voltage again after each start and each wake.
- The application does not adjust the capacity as the battery ages.

The application reads the battery once a minute, and logs each change of the level or its source.
The book viewer shows the level [at the top of each page](page-chrome.md).

## Idle time

When the application requests a pause before its next turn (`App::PauseUs()`), the loop waits in `hw::WaitForTurn()` (`hw/esp32/loop.cpp`).
An input event, or the end of a refresh, ends the wait early.

`App::Idle()` tells the hardware layer whether work is in progress.
During work, such as a refresh, the hardware layer keeps the chip awake and at full speed, and waits 10 ms.
Otherwise it waits 30 ms, the shortest wait that always lets the chip enter light sleep.
The chip sleeps only in a mode that allows it, which only the book viewer and the [power checks](#keeping-a-record-of-the-battery) set.

The timer that reads the buttons does not wake a sleeping chip, so while the chip may sleep, the firmware reads the buttons once per wakeup, every 30 ms.
After a reading that shows a change, the chip stays awake until the buttons are up again and nobody touches the glass.
The X4's Power button also wakes the chip itself, as does a finger on the glass of the [Eegoread A4](eegoreada4.md#light-sleep-while-reading).

**Pins in light sleep.**
ESP-IDF switches the chip's pins off during light sleep.
Call `KeepPinThroughSleep()` (`hw/esp32/loop.h`) for every pin on which something outside the chip depends, such as a bus clock or a select line.
Without this call, for example, the X4 would disconnect its battery at its first light sleep.
If only the chip's pull-up or pull-down holds an input, call `KeepPullUpThroughSleep()` or `KeepPullDownThroughSleep()`.
Each board's document lists its pins ([the T5's](t5.md#light-sleep-while-reading), for example).

### Light sleep while reading

The book viewer lets the chip sleep between turns while it waits only for a press or a touch (`BookViewer::Idle()`).
The panel is then at rest with a page, a note, or the menu, the viewer has nothing left to prepare, and it has saved the place and the settings.
The chip may also sleep while the viewer waits to begin [importing ahead](book-viewer.md#importing-ahead).

At its start, the application requests light sleep from the port if the screen supports it.
The X3's port refuses, because it cannot detect USB power, and the next rule depends on that.

**The device stays awake while USB power is present, and for the first minute after each start** (`App::kAwakeAtStartUs`), because a computer cannot reach a sleeping chip over USB.
Any other code that lets the chip sleep must do the same.

A front light stays on during light sleep.
On the T5 and the Metalio E-Ink 4 Plus, the light's PWM then keeps the crystal running, which uses some power (`hw/esp32/light_pwm.h`).

Limits:

- If you plug an X4 into a computer while the chip sleeps, the RTC watchdog resets the chip, without a crash report.
  This project has not found the cause.
- Nobody has tried light sleep while reading on a T5, an Eegoread A4, or either Metalio, or measured what it saves on a PaperS3.

### Sleep when nobody uses the device

In a book or the library, the application puts the device to sleep after ten minutes without a press or a touch (`BookViewer::kSleepAfterUs`).
The device goes to sleep as if the reader had held Power ([Going to sleep](book-viewer.md#going-to-sleep)).
The screen supplies the time (`Screen::SleepAfterUs()`), and the application counts it (`App::SleepIfUnused()`).
The test pattern, the other viewers, a tour, and a firmware with a device check never go to sleep this way.

The application restarts the count while USB power is present, so that a computer can reach the device.
Before the application puts the device to sleep, it makes the port take a fresh reading (`Power::ConfirmOnBattery()`).
If the port finds USB power or gets no reading, the device stays awake, and the count begins again.
The [Eegoread A4](eegoreada4.md#power) and the [Metalio E-Ink 4](metalio4.md#power) detect USB power only while the battery charges or a computer is connected.

Imports ahead do not delay sleep, and the viewer imports the remaining chapters after the device wakes.
A press does not stop the device once the application has begun to put it to sleep.

On the desktop, `BN_BOOK_SLEEP_MS` sets the time in milliseconds for a run with `BN_ON_BATTERY`, and 0 disables it.

### Startup time

A device that sleeps by switching off starts from nothing at each wake, so the reader waits for the whole start.
The firmware's settings omit two checks that ESP-IDF makes before the application's first code runs:

- **The bootloader does not verify the firmware after a power-on** (`CONFIG_BOOTLOADER_SKIP_VALIDATE_ON_POWER_ON` in `app/firmware/sdkconfig.defaults`).
  The check reads the whole firmware from flash: loading and verifying it took about 0.2 s on an X4 and an Eegoread A4.
  If the check failed, the bootloader would have no other application to start.
  It still verifies the firmware after any other reset, such as a crash or a wake of the Metalio E-Ink 4 Plus, which restarts to wake.
- **ESP-IDF does not test the PSRAM** (`CONFIG_SPIRAM_MEMTEST` in the settings of the ESP32-S3 and the ESP32-S31).
  The test took 0.4 s on an Eegoread A4 and 0.3 s on a Metalio E-Ink 4 Plus.
  The startup report of these boards still writes and reads back a quarter of a megabyte (`SayPsram()`, `hw/esp32/bring_up.h`).

## Switching off when the battery is low

If the port returns a voltage limit (`core::Power::SwitchOffUnderMv()`), the application switches the device off when the battery falls below it (`App::SwitchOffIfLow()`).
The T5, the PaperS3, and the Metalio E-Ink 4 Plus have a limit of 3,400 mV.
The X4, the Eegoread A4, and the Metalio E-Ink 4 have none, because nobody has measured the voltage at which their batteries are empty ([The full discharge](battery-calibration.md#3-the-full-discharge)).
These devices run without a warning until the battery fails.
The X3 has none because the firmware cannot switch it off.

The application reads the voltage at its start and then once a minute, and acts after `App::kLowReadings` low readings in a row.
The work of a start can lower the voltage for a moment, so an application that trusted one reading could switch the device off at every start, although the battery is not empty.
USB power, or a reading at or above the limit, restarts the count.

Before it switches the device off, the application confirms through the port that the device runs on its battery.
If the port cannot confirm this, the device stays awake, and the count begins again.
After the port confirms it, the screen saves its state and [tells the reader to charge the device](sleep-drawer.md#the-screens), and the device switches off.
If the device still has power after that, the application puts it to sleep instead.

The application does not read the battery while the device sleeps, or switch off a firmware that has a device check.
The power check has its own rule (below).

## Keeping a record of the battery

The power check (`checks/power_check.h`) records on the card what happens to the battery while the device spends its idle time in one mode.
It writes a line of measurements once a minute ([The record](#the-record)).
Use the check to compare modes, or to [measure a battery](#measuring-a-battery).

Build each mode in its own directory, because a build directory keeps its switches:

```
tools/idf -B "$PWD/build/fw-power-light" -DSDKCONFIG="$PWD/build/fw-power-light/sdkconfig" \
  -DBN_POWER_CHECK=light build flash
```

For another board, put `--board NAME` first, and leave out `SDKCONFIG`.

- `-DBN_POWER_CHECK=awake` keeps the chip awake and at full speed, `light` lets it sleep lightly, and `clock` lowers its clock.
  Only the X4's port accepts `clock`, and the X3's accepts only `awake`.
- `-DBN_POWER_CHECK_STOP_MV=` sets the voltage under which the check switches the device off, 3,400 mV by default.
- `-DBN_POWER_CHECK_TURN_S=10` alternates 15 minutes without page turns and 15 minutes with a page turned every 10 seconds.
  The difference between the currents in the two phases is the cost of the refreshes.
  The T5, the PaperS3, and the Metalio E-Ink 4 Plus also need the switch for the panel, such as `-DBN_T5_PANEL=ON`.
- `-DBN_POWER_CHECK_BUSY=ON` [drains the battery faster](#draining-the-battery-faster).

The check combines with any other device check, but not with the viewers, because it records the test pattern's refreshes.

The check has three safeguards:

- **It keeps the device awake while USB power is present, and for the first minute after each start**, so that a computer can flash other firmware.
- **It sends the end of the previous record on the diagnostic stream at each start**, so you can read how a run ended without removing the card.
- **It switches the device off after three lines in a row with a voltage under the stop voltage**, so that an unattended run does not drain the battery.
  The check first closes the record and, if the panel works, turns the panel black to show that the run has ended.
  If the port reports USB power, the check acts only 200 mV below the stop voltage, in case that report is wrong.
  If the device stays on, the check puts it to sleep if the port allows it (`CanSleepAfterFailedShutdown()`).

**Supervise a run on an X3.**
The firmware cannot switch an X3 off, so at the stop voltage the check only closes the record.

Plugging an X4 into a computer during a `light` check can [restart the chip](#light-sleep-while-reading), which ends the record.

### Draining the battery faster

An awake device uses little power while its processor waits, so a full discharge can take almost two days.
With `-DBN_POWER_CHECK_BUSY=ON`, the check keeps every core busy (`hw::KeepProcessorBusy()`) for 25 of every 30 lines while the device runs on its battery.

The load lowers the battery's voltage.
So each group of 30 lines begins with five lines for which the check leaves the processor idle, and these lines show the voltage of a device in normal use.
The first line under the stop voltage ends the busy phases, and only idle lines count toward switching the device off.

The option needs `awake`, and does not combine with page turns.

### The record

The check writes a new text file at each start, `/biblionaut-power/0001.log` and so on.
A device on USB charges, and its USB port does not work while the chip sleeps, so the diagnostic stream cannot carry the record.
The check syncs the file after every line, so a run that ends without warning loses at most one line.
It writes only in that folder, and deletes nothing.

This is a run on the desktop, with a line every second, a page turned every 500 ms, and a simulated gauge:

```
power check: version 0.1.0-dev+3bb0edd2, build light, started by power on, a line every 1 s, off under 3400 mV
...
t=0 refresh 1 took 190616 us
t=0 press down, received by the loop 7479 us after the reading that first showed it
...
t=1 usb=0 mv=3987 lo=3987 hi=3987 asleep_ms=0 awake_ms=1001 sleeps=0 turns=81 turn_gap_us=20820 reads=0 read_gap_us=0 unsettled=0 events=2 refreshes=2
t=1 gauge ma=-38 lo=-38 hi=-38 readings=1 mah=1000 full_mah=2000 percent=50 counted_mah=0 level=84
...
```

The first line gives the reason for the start, such as a watchdog, and on a device the second line adds [the chip's own reason](diagnostics.md).
Each `t` is in seconds since the start.
The line with `usb=` comes once per interval, a minute on a device:

| Field | Meaning |
|---|---|
| `usb` | 1 while USB power is present, and otherwise 0. Always 0 on the X3 |
| `mv`, `lo`, `hi` | The battery's mean, lowest, and highest voltage in millivolts |
| `asleep_ms`, `awake_ms`, `sleeps` | Time asleep and awake, and the number of light sleeps |
| `turns`, `turn_gap_us` | Turns of the loop, and the longest gap between two |
| `reads`, `read_gap_us` | Readings of the buttons, and the longest gap between two |
| `unsettled` | Changes of a button that the next readings reversed |
| `events`, `refreshes` | Input events, and refreshes |

If a gauge measures the current, a second line follows, from one reading a second:

| Field | Meaning |
|---|---|
| `ma`, `lo`, `hi`, `readings` | The mean, lowest, and highest current in milliamps, negative during a discharge |
| `mah`, `full_mah`, `percent` | The gauge's figures for the charge left, a full battery, and the percentage |
| `counted_mah` | The charge that the gauge has counted out of the battery |
| `level` | The application's [level](#battery-level), or `-` if there is none |

`gauge unread` means that the gauge did not answer.
On other devices, the second line has only the level and any percentage from the gauge: `t=60 battery percent=41 level=41`.

The check also writes a line for each input event, each refresh, each change of USB power, and the end of a charge (`the charger reports the charge done`, on every device).

On the desktop, set `BN_POWER_CHECK=light`, and `BN_STORAGE` to the folder that represents the card.
`BN_POWER_CHECK_LINE_MS` sets the interval between lines, and the desktop application's usage text lists the other variables.

### Measuring a battery

One run of the check from a full battery to the stop voltage gives the model of the battery (`core::BatteryModel`).
[Calibrating the battery gauges](battery-calibration.md) describes the run for each device.
This script reads the record, and prints the model as the port's code needs it:

```
tools/battery-model.py 0001.log
```

It takes the charge from the gauge's count, or assumes that the charge falls evenly with time if you give the battery's capacity with `--capacity`.
It cannot detect page turns, which make the load uneven.

The record must show an uninterrupted run from full to the stop voltage, and with `--capacity`, the device must not have slept.
If the script rejects a record, it prints the reason.

**Before you leave a device to discharge, check that it can switch itself off**, because even a sleeping device uses some power.
Build the check with `-DBN_POWER_CHECK_STOP_MV=5000`, which is above any battery's voltage, and unplug the device within two minutes of its start.
It switches off at the third line, three minutes after the start.

## Tests

`BatteryLevel.*` in `reader_tests` tests the level.
`e2e.PowerCheck` runs the check on the desktop, and `e2e.BatteryModel` runs the script on generated records.
