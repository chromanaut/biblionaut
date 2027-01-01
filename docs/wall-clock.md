# The clock that keeps the date

Every device except the X4 has a real-time clock: a small chip with its own crystal, which keeps the date and the time of day.
It continues to count while the device is off, for as long as something powers it.
`core::WallClock` (`core/wall_clock.h`) is the interface to this clock.
The application gets the clock through `reader::Services::wallClock`, which is null on a device without one.

The [book viewer](reading-stats.md#daily-reading) uses the date for daily reading goals and history.
Readers check and set the clock in the library's settings ([Setting the clock](#setting-the-clock)).

The clock that times the firmware's work is a different one (`core/clock.h`), which starts from zero at every start.

## Reading the clock

The clock keeps the reader's local time, without a time zone, in a `core::DateTime` (`core/date_time.h`): a date from 2000 to 2099 and a time of day to the second.
The device has no source for the correct time, so someone must set the clock.

`Read()` returns the time, or one of two statuses:

- `kNotSet`: the clock answers, but nobody has set it, or it has lost its power since someone set it.
- `kNoAnswer`: the clock does not answer.

A clock that has lost its power starts again from an arbitrary time.
Most chips have a flag for this, but the flag is not reliable: a T5's clock was almost two years in the past with its flag clear.
So `Read()` also returns `kNotSet` for any time before `Earliest()`.
On a device, `Earliest()` is twelve hours before the commit from which someone built the firmware (`core::EarliestWallTime()`).
Local time is at most twelve hours behind UTC, so a clock that is set correctly never shows an earlier time.
CMake reads the commit's time when it configures the build (`cmake/BnVersion.cmake`).
A build outside a Git checkout uses the start of 2026.

`Set()` rejects a date that does not exist and any time before `Earliest()`, and then leaves the clock unchanged.
After `Set()` sets the clock, it reads the time back, and returns `kNotSet` if the clock did not keep it.

Only one task may use the clock at a time.
Other tasks can use other parts on the same bus, because ESP-IDF's driver acquires the bus for each transfer.

## Setting the clock

**Date and time**, the last row of the [settings beside the library](screens.md#the-settings-beside-the-library), sets the clock to the local time.
The row is absent on an X4, which has no clock.

The list has an item for the year, the month, the day, the hour (0 to 23), and the minute.
Each item opens a list of numbers.
A choice changes only a draft, which Back discards.
If the draft's month is too short for its day, the day becomes the last of the month.
**Set clock** writes the draft to the clock with the seconds at zero, so choose it at the start of a minute.

The last item, **Set clock**, also shows a problem:

| Text | Meaning |
|---|---|
| Not set | The clock has lost its time. The draft starts at the earliest minute that the firmware accepts |
| Time too early | The draft is before that minute. The reader has to change it |
| No answer | The clock did not respond |
| Save failed | The clock responded, but did not keep the time. Try again |

After it sets the clock, the menu returns to the settings, which show "Clock set".
[Daily reading](book-menu.md#daily-reading) uses the new date immediately.

## The clock on each device

| Device | Clock | Driver |
|---|---|---|
| X4 | None | None |
| X3 | A chip at address 0x68, [which behaves like a DS1307](#the-x3s-clock) | `hw/parts/ds1307.h`, `hw/x3/wall_clock.h` |
| PaperS3 | BM8563, with the PCF8563's registers | `hw/parts/pcf8563.h`, `hw/esp32/board_clock.h` |
| All the others | PCF8563 | `hw/parts/pcf8563.h`, `hw/esp32/board_clock.h` |

`hw::BringUpBoard()` starts the clock, and logs the chip's registers and the time in the startup report.
`hw::SystemWallClock()` then returns the clock.

### While the device is off

The clock keeps the time only if it has power while the device is off:

- **The Eegoread A4 and A4 Lite:** the clock keeps its power.
  An A4 Lite's clock continued to count while the device was switched off on its battery.
- **The T5:** LilyGo's schematic gives the clock a small rechargeable cell.
- **The PaperS3:** M5Stack's schematic connects the clock to the battery, so the clock loses the time if the battery becomes empty.
  The firmware [switches the board off](papers3.md#power) when the battery is low, and the clock then uses the remaining charge.
- **The Metalio E-Ink 4 Plus:** the device sleeps in [light sleep](metalio4plus.md#power), in which the board keeps its power.
- **The X3:** the firmware cannot switch the device off, so the clock runs for as long as the battery lasts.

This project has no schematic for the X3, the Eegoreads, or the Metalios.
It has not tested the T5, the PaperS3, or either Metalio while they were switched off.
Use [the clock check](#the-clock-check) to test one.

Every clock drifts.
A T5's gained about 3 seconds in 35 hours, and a Metalio E-Ink 4 Plus's gained about 23 seconds a day, measured over two hours.
The PCF8563 has no register that adjusts its rate, and the firmware does not correct the drift, so the reader must set the clock again from time to time.

### The PCF8563

The chip keeps the time in seven registers, with two decimal digits in each.
The driver reads or writes them in one transfer, during which the chip does not advance the time.
The driver ignores the bits that the datasheet calls unused, because both Metalios' chips return arbitrary values in them.

The flag for a lost time (VL) is the top bit of the seconds register.
The driver clears the flag only when someone sets the clock.

At every start, the driver switches off three functions that the firmware does not use, if they are on:

- the output that repeats the crystal's signal, which about doubles the chip's current;
- the interrupts of the alarm and the timer, because the PaperS3 connects the interrupt line to the part that switches the board on and off;
- the timer.

The driver writes nothing else until someone sets the clock.

### The X3's clock

Several makers' clocks answer at 0x68 and keep the time in the same seven registers.
They differ in how they report a lost time:

- A DS1307 has only a bit that stops the clock.
- An M41T00S and a BQ32002 also have a flag in the top bit of the minutes register.
- A DS3231 has a flag in its status register.

The driver identifies the chip without writing to it.
A read that passes a chip's last register continues from its first, so a read of 32 registers shows how many the chip has.
The registers repeat after 19 on a DS3231 and after 8 on an M41T00S.
They do not repeat on a DS1307, which has 64.
If they repeat after any other number, the chip may keep its time in other registers.
The driver then neither reads a time nor writes, and `hw::SystemWallClock()` returns null.

On the X3 that this project has read, the registers do not repeat, so the driver treats the chip as a DS1307.
Before anyone set that clock, its registers also held a DS1307's power-on values.
Other open firmware for the X3 expects a DS3231, so the driver identifies the chip at every start.

The startup report logs the 32 registers, the chip that the driver identified, and the time.
The driver writes nothing until someone sets the clock.
Setting it also starts a stopped clock, and on a DS3231 clears the flag and switches off the chip's outputs.

The driver uses a bus rate of 100 kHz for this chip, which is the DS1307's limit.
The battery gauge on the same bus uses 400 kHz.

## On the desktop

Every device that the desktop simulates has a clock, except the X4 (`hw/desktop/device_profile.h`, `hw/desktop/sim_wall_clock.h`).
The environment variable `BN_CLOCK` sets its starting time, such as `BN_CLOCK="2026-12-24 13:45:10"`, or `BN_CLOCK=now` for the computer's time.
Without it, the clock is not set.
The simulated clock accepts any time from the start of 2000, so a test that sets a fixed time also passes after later commits.

## The clock check

A firmware built with `-DBN_CLOCK_CHECK=ON` lets a computer read and set the clock over USB, before the application starts (`app/firmware/main/clock_check.h`).
The switch combines with any other, so the firmware can also show books, sleep, and switch off as usual.
The companion script `tools/clock-check.py` needs Python's `pyserial`:

```
tools/idf --device x3 -DBN_CLOCK_CHECK=ON build flash
python tools/clock-check.py COM5 --set
python tools/clock-check.py COM5
```

The script restarts the device, waits for a new second of its clock, and prints the time and its difference from the computer's local time.
With `--set`, it first sets the clock to the computer's time.
It fails if the clock does not count, or if the firmware did not find a clock that it knows.

The result is accurate to a few hundredths of a second, relative to the computer's own clock.
A stopped clock can start up to a second late, so run `--set` a second time to correct it.
The clocks of both Metalios start about a tenth of a second ahead after every set.

To find out whether a clock keeps the time while the device is off:

1. Set the clock, and run the script again without `--set` to check that the restart did not change the time.
2. Unplug the device, and switch it off for some hours.
3. Plug it in, switch it on, and run the script without `--set`.

If the clock kept its power, it differs by only the usual drift.
If the clock lost its power, it is not set.
If the clock stopped but kept its registers, it is behind by the time that the device was off.

## Tests

`core_tests` compares the calendar with the C++ standard library's for every day from 2000 to 2099.
`reader_tests` sets the clock in the library's settings with buttons and by touch, and `e2e.BookViewer` does so on a simulated X3.
`hw_tests` runs both drivers against simulated chips (`tests/support/clock_chip.h`), and `e2e.ClockCheck` runs the script against a simulated device.
