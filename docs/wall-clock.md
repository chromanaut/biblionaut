# The clock that keeps the date

Every device but the X4 has a real-time clock: a small chip with a crystal of its own, which keeps the date and the time of day and goes on counting while the device is off, for as long as something powers it.
`core::WallClock` (`core/wall_clock.h`) is the interface through which the rest of the firmware reads and sets it.
The application receives it in its services (`reader::Services::wallClock`), as a null pointer on a device without one.
The [book viewer](reading-stats.md#daily-reading) uses the local date for daily reading goals and history.
Open [Date and time](book-menu.md#date-and-time) in library settings or the book menu to read and set the clock.
The editor reads it once on entry and only writes it when the reader chooses **Set clock**.
Drawing the menu and turning pages need no clock transfers.
The time lives on the device and stays separate from the settings saved on the card.

It is not the clock that times the firmware's work (`core/clock.h`), which starts from zero at every start.

## What a clock reports

The clock keeps the reader's local time, with no time zone, in a `core::DateTime` (`core/date_time.h`): a date from 2000 to 2099 and a time of day to the second.
Nothing on the device knows the right time, so someone must set the clock.

`Read()` returns the time, or one of two statuses:

- `kNotSet`: the clock answers, but its time means nothing, because nobody has set it or it has lost its power since;
- `kNoAnswer`: the clock does not answer.

A clock that has lost its power starts again from some meaningless time and counts on from there.
Its chip has a flag for that, but the flag is not enough: a T5's clock has read almost two years in the past with its flag clear.
So the firmware also counts as not set any time before `Earliest()`, which is twelve hours before the commit that the firmware was built from (`core::EarliestWallTime()`).
Local time is never more than twelve hours behind UTC, so a clock that is right never reads earlier than that.
CMake reads the commit's time when it configures the build (`cmake/BnVersion.cmake`).
A build made outside a Git checkout uses the start of 2026.

`Set()` rejects a date that is not in the calendar and any time before `Earliest()`, and leaves the clock as it was.
It reads the clock back after setting it, and returns `kNotSet` if the clock did not keep the time.

One task uses the clock at a time.
Other parts can share its bus, because ESP-IDF's driver acquires the bus for each transfer.

## The clock on each device

| Device | Clock | Driver |
|---|---|---|
| X4 | None | None |
| X3 | One at 0x68, like a DS1307 on the X3 that this project has read | `hw/parts/ds1307.h`, `hw/x3/wall_clock.h` |
| T5 | PCF8563 | `hw/parts/pcf8563.h`, `hw/esp32/board_clock.h` |
| PaperS3 | BM8563, with the PCF8563's registers | The T5's |
| Metalio E-Ink 4 Plus | PCF8563 | The T5's |
| Eegoread A4 and A4 Lite | PCF8563 | The T5's |
| Metalio E-Ink 4 | PCF8563 | The T5's |

`hw::BringUpBoard()` starts the clock and logs what it found in the board's startup report: the chip's registers as the firmware found them, and then the time, or `not set` or `no answer`.
`hw::SystemWallClock()` returns the clock from then on.

### While the device is off

What powers the clock while the device is off decides whether it keeps the time:

- **The Eegoread A4 and A4 Lite.**
  The clock keeps its power: an A4 Lite's went on counting when the device was switched off on its battery.
- **The T5.**
  LilyGo's schematic gives the clock a small rechargeable cell of its own.
- **The PaperS3.**
  M5Stack's schematic connects the clock to the battery, so it loses the time if the battery runs flat.
  The reader [switches this board off](papers3.md#power) when its battery is low, and the clock then runs on the charge that is left.
- **The Metalio E-Ink 4 Plus.**
  Sleep is [light sleep](metalio4plus.md#power), in which the board keeps its power, and the clock with it.
- **The X3.**
  The firmware cannot switch it off, so the clock runs for as long as the battery lasts.

This project has no schematic for the X3, the Eegoreads, or the Metalio boards.
It has not measured the T5, the PaperS3, or either Metalio while they were switched off; [the clock check](#the-clock-check) finds out.

A clock drifts, as its crystal's rate differs a little from its nominal one: a T5's gained about 3 seconds in 35 hours.
A Metalio E-Ink 4 Plus's gains far more, about 23 seconds a day (measured over two hours on one device).
The PCF8563 has no register that adjusts its rate, and the firmware does not correct the drift.
Nothing corrects that but setting the clock again.

### The PCF8563

The chip keeps the time in seven registers, two decimal digits in each.
The driver reads them and the chip's control register in one transfer, during which the chip holds the time still, and writes them in one transfer too.
A time read or written in parts could change between them.
The driver ignores the bits that the datasheet calls unused: on both Metalio boards they read as anything.

The flag for a lost time (VL) is above the seconds, and only setting the clock clears it.

At every start the driver switches off three things that the firmware does not use, where it finds them on:

- the output that repeats the crystal, with which the chip draws about twice as much (at 3 V, typically 550 nA with it and 250 nA without);
- the alarm's interrupt and the timer's, whose line on the PaperS3 reaches the part that switches the board on and off;
- the timer.

It changes nothing else until someone sets the clock.

### The X3's clock

Several makers' clocks answer at 0x68 with the time in the same seven registers, from register 0x00.
They differ in how they report a lost time: a DS1307 has only a bit that stops it, an M41T00S and a BQ32002 also have a flag above the minutes, and a DS3231 has its flag in a status register.

The driver tells them apart without writing to them.
A read that goes past a chip's last register continues from its first, so reading 32 registers in one transfer shows how many the chip has: they start again after 19 on a DS3231 and after 8 on an M41T00S, and a DS1307 has 64.
If they start again after any other number, the chip may keep its time elsewhere, so the driver neither reads a time from it nor writes to it, and the X3 has no clock (`hw::SystemWallClock()` returns null).

On the X3 that this project has read, the registers do not start again within the 32, so the driver takes the chip for a DS1307.
Before the clock was first set, they held what a DS1307 holds when it first gets power: a stopped clock at the start of 2000, and 0x03 in the control register.
Other open firmware for the X3 expects a DS3231, so the driver still looks at every start.

The startup report logs the 32 registers, what the driver takes the chip for, and the time.
The driver writes nothing to the chip until someone sets the clock.
Setting it also starts a stopped clock, and on a DS3231 clears the flag and switches off the chip's outputs.

The driver reads the chip at 100 kHz, the most that a DS1307 takes, while the battery gauge on the same bus runs at 400 kHz.

## On the desktop

Every device that the desktop simulates has a clock, except the X4 (`hw/desktop/device_profile.h`, `hw/desktop/sim_wall_clock.h`).
The clock is not set, unless the environment variable `BN_CLOCK` gives the time it starts at, such as `BN_CLOCK="2026-12-24 13:45:10"`.
`BN_CLOCK=now` starts it at the computer's own time.
It counts on from there, and forgets the time when the program ends.
It accepts any time from the start of 2000 on, so that a test that sets a fixed time goes on passing after later commits.

## The clock check

A firmware built with `-DBN_CLOCK_CHECK=ON` lets a computer read and set the clock over USB at start, before the application (`app/firmware/main/clock_check.h`).
The switch goes with any other, so the firmware can also show books, sleep, and switch off as usual.
Its companion on the computer is `tools/clock-check.py`, which needs Python's `pyserial`:

```
tools/idf --device x3 -DBN_CLOCK_CHECK=ON build flash
python tools/clock-check.py COM5 --set
python tools/clock-check.py COM5
```

The script restarts the device, waits for a new second of its clock, and prints the clock's time and how far it is ahead of the computer's local time or behind it.
With `--set` it first sets the clock to the computer's time.
The result is good to a few hundredths of a second, but only as right as the computer's own clock, which can be more than half a second out.
A clock that was stopped can start up to a second late, because its crystal takes that long to start: run `--set` a second time to put it right.
The clocks of the two Metalio boards start about a tenth of a second ahead after every set, which running `--set` again does not change.
The script fails if the clock does not count, or if the firmware found no clock that it knows, and says when the clock is not set.

To find out whether a clock keeps the time while the device is off:

1. Set the clock, and then run the script again without `--set`, to see that the restart left the time as it was.
2. Unplug the device and switch it off for some hours.
3. Plug it in, switch it on, and run the script without `--set`.

A clock that kept its power is a fraction of a second out after a night.
One that lost it is not set.
A clock that stopped while the device was off, and kept its registers, is behind by as long as the device was off.

## Tests

`core_tests` compares the calendar with the C++ standard library's for every day from 2000 to 2099.
`hw_tests` runs both drivers against simulated chips (`tests/support/clock_chip.h`), and `e2e.ClockCheck` runs the script against a simulated device.
