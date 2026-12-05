# Power

`core/power.h` is what the rest of the firmware knows of the device's power: the battery's voltage, the current through it where a gauge measures it, whether USB power is there, how the device spends the time in which it has nothing to do (a `PowerMode`: awake, in light sleep, or with its clock lowered), how much light sleeping it has done, putting it to sleep at a press of Power, and switching it off.

Three of those are easily taken for one another:

- **Light sleep** is a way of spending idle time.
  The chip goes into it and comes out of it by itself, many times a second, with everything in memory as it was.
- **Sleep** is what the Power button asks for, and waking from it is a new start ([The panel and the buttons](panel-and-buttons.md#sleep)).
  No device can do it yet.
- **Switching off** lets go of the battery, for when it has too little left.

## The battery, and switching off

On an X4 (`hw/x4/power.cpp`) the battery's voltage is on an analogue pin, halved, and read on the converter the buttons use: the two go through one owner of it (`hw/xteink/adc.h`), and a voltage is the mean of 64 readings, with the chip's own calibration where it has one.
One pin says whether USB power is there.
It is read with the chip's own pull-up switched off: the chip starts with it on, the board pulls the pin low by itself when there is no USB power, and with the two against each other the pin reads high for an instant, thousands of times a second, while the panel's supply is on.
Another pin keeps the battery connected for as long as it is high: pulling it low and going into the chip's deepest sleep is how the device is switched off, and on its battery the chip then has no power at all until the Power button is pressed, which is a start from nothing.

On an X3 (`hw/x3/power.cpp`) nothing is read yet.
Its battery is read by a fuel gauge on I2C, and the two pins the X4 reads its battery and USB power on are the X3's I2C wires, so which port a firmware uses goes by the device it finds itself in (`hw/xteink/platform.cpp`), as its panel's driver does.
The X3's says it has nothing to offer: every reading is "not ok", it takes no mode but awake, and it is not switched off.
Its gauge is the T5's, and the T5's reader of it is to serve the X3 too, once the X3 keeps its I2C bus after finding the board.

On a T5 (`hw/t5/power.cpp`) the battery has a gauge of its own, TI's BQ27220, read over I2C (`hw/esp32/battery_gauge.h`): the voltage as the gauge measures it, the current through the battery, and the charge it counts as left.
The gauge measures once a second, in whole milliamps, so one reading is all there is to take.
With TI's defaults, which the board's maker may have changed, a current within 5 mA of none is said to be none, and below 10 mA the gauge sleeps itself and measures once every 20 s.
So the current tells a device awake from one with its clock lowered, but not what light sleep draws: for that, the charge the gauge counts, over a long run.
Its charger, TI's BQ25896, says whether USB power is there, and is asked at most four times a second.
Switching off is the charger's ship mode: it lets go of the battery, and the board then has no power until USB power comes or, as LilyGo has it, the power key is pressed, which is a start from nothing.
With USB power there the device is left on, since the charger would feed the board from it whatever it was told, and only stop charging; and so it is if the charger does not take it.
The chip's deepest sleep is not used for that: ESP-IDF keeps the code that goes into it in the internal RAM, and on the T5 it took about 2.5 KB of it.
The T5 takes no mode but awake, and is not put to sleep: its power key is not the firmware's to read.

The desktop has a stand-in (`hw/desktop/sim_power.h`) that reads whatever `BN_BATTERY_MV` says (4000 if it is not set) and takes itself to be on USB power unless `BN_ON_BATTERY` is set; switching it off ends the program.
It has a gauge only if `BN_BATTERY_MA` says what current the gauge measures, in milliamps, less than none for a battery drawn on, and that gauge counts 1,000 mAh left.

## Idle time

A firmware as it is ordinarily built never sleeps and never lowers its clock: ESP-IDF's power management is compiled out of it, and of the modes it can only be awake.
Two things it does are there for a firmware that can:

- **The loop's pause is the hardware layer's to make.**
  When the application asks for a pause before its next turn (`App::PauseUs()`, [Diagnostics](diagnostics.md)), the loop waits in `hw::WaitForTurn()`, which ends early when the hardware layer has something for the loop: a button event, or the panel coming to rest.
  The loop tells it whether the application has anything in hand (`App::Idle()`: the panel busy, or a check at work).
  If it has, the chip is held awake and at full speed and the wait is 10 ms.
  If not, the wait is 10 ms in an ordinary firmware and 30 ms in one that can sleep, which is the shortest that always lets it.
  With a viewer in place of the test pattern the application never says it is idle.
- **The buttons hold the chip awake while anything is going on with them.**
  Their timer does not wake a sleeping chip, so asleep they are read once at each waking, every 30 ms.
  A reading that shows a change keeps the chip awake for the readings after it, 5 ms apart as ever, so a press is believed as soon after it is first seen as it always was; and a button that is down keeps it awake until it is let go.
  The Power button wakes the chip by itself.

While the chip is in light sleep ESP-IDF switches its pins off, as it has to on this chip.
The pins that drive something outside it are kept as they are instead (`KeepPinThroughSleep()` in `hw/esp32/loop.h`): the bus's clock and data-out wires, the card's and the panel's select lines, the panel's reset and data-or-command lines, and the pin that keeps the battery connected, without which the device would switch itself off at its first sleep.

## Keeping a record of the battery

A firmware built with `-DBN_POWER_CHECK=awake`, `light` or `clock` puts the device in that mode and keeps a record of what becomes of its battery (`reader/power_check.h`), so that one mode can be set beside another: the device is charged, unplugged and left, once for each.
`awake` is the firmware as it otherwise is.
`light` and `clock` have ESP-IDF's power management compiled in, which is a change to ESP-IDF's settings (`app/firmware/sdkconfig.power`, added to `sdkconfig.defaults`), and ESP-IDF keeps the settings a build directory was first made with.
So each kind is built in a directory of its own, and the ordinary firmware's directory is left as it is; a build refuses to go on in a directory whose settings are not the ones it needs:

```
tools/idf -B "$PWD/build/fw-power-light" -DSDKCONFIG="$PWD/build/fw-power-light/sdkconfig" \
  -DBN_POWER_CHECK=light build flash
```

A T5's is built the same way, with `--board t5` before the rest and a directory of its own (`tools/idf --board t5 -B "$PWD/build/fw-t5-power-awake" -DBN_POWER_CHECK=awake build`), and takes only `awake` for now.
Built without `-DBN_T5_PANEL=ON`, it wakes nothing of the panel's power.

The record is a file of text on the card, `/biblionaut-power/0001.log` and so on, a new one at each start with a number not yet used.
It is kept there and not on the diagnostic stream because a device on USB is being charged, and the USB port does not work while the chip sleeps.
Every line is written and made safe as it is made, so a run that ends without warning has lost one line at the most.
On the desktop (`BN_POWER_CHECK=light`, with `BN_STORAGE` naming the folder that stands for the card, `BN_POWER_CHECK_LINE_MS=1000` for a line a second in place of one a minute, `BN_DISPLAY_SPEED=20` for a panel twenty times quicker than the X4's, and `BN_BATTERY_MA=-38` for a gauge):

```
power check: version 0.1.0-dev+0a59cd9, build light, started by power on, a line every 1 s, off under 3400 mV
t=0 refresh 1 took 193275 us
t=0 press down, with the loop 8027 us after it was first read
t=0 refresh 2 took 24157 us
t=0 release down, with the loop 11130 us after it was first read
t=1 usb=0 mv=3987 lo=3987 hi=3987 asleep_ms=0 awake_ms=1010 sleeps=0 turns=81 turn_gap_us=18336 reads=0 read_gap_us=0 unsettled=0 events=2 refreshes=2
t=1 gauge ma=-38 lo=-38 hi=-38 readings=1 mah=1000
t=1 press back, with the loop 4872 us after it was first read
t=1 refresh 3 took 209593 us
t=2 usb=0 mv=3987 lo=3987 hi=3987 asleep_ms=0 awake_ms=1001 sleeps=0 turns=80 turn_gap_us=23435 reads=0 read_gap_us=0 unsettled=0 events=1 refreshes=1
t=2 gauge ma=-38 lo=-38 hi=-38 readings=1 mah=1000
```

The first line says which firmware and which kind, and why the device started, so that a start in the night by a watchdog or by the supply falling too low is told from one by its owner.
The lines that begin with a time and `usb=` come at the interval.
Each has the seconds since the start; whether USB power is there; the battery's voltage in millivolts, with the least and the most of the readings that went into it; how long the chip was asleep and awake since the last such line, and how many times it went to sleep; how many turns the loop made and the longest it went between two; how many times the buttons were read and the longest between two readings, which with the 5 ms it takes to believe a press is the longest a first press can wait; how many changes a reading showed that the next took back; and how many button events and refreshes there were.
(The desktop does not sleep and has no buttons to read.)
On a device whose battery has a gauge, each is followed by a line that begins with the time and `gauge`: what the gauge measured of the current since the last such line, asked once a second, the mean of its readings in milliamps, less than none while the battery is drawn on, with the least and the most of them; how many readings there were; and the charge the gauge counts as left, in milliamp hours.
`gauge unread` says the gauge was asked and did not answer.
The gauge's line is a line of its own because a line of log text carries at most 192 bytes, and the interval's line takes most of them.
A button event has a line of its own, with how long after the reading that first showed it the loop had it, and so has a refresh, with how long it took, and USB power coming or going.
Lines are written at the check's own turn, after the application has acted on a press, so that writing to the card does not come between the two.

Three things it does are for the device's sake and its owner's:

- **It holds the device awake while USB power is there, and for the first minute after every start.**
  A chip that sleeps cannot be reached over USB, and this is what keeps a computer able to reach it and to put other firmware on it: plugged in, or within a minute of a press of the reset button, it answers.
- **It sends the end of the file before on the stream at every start**, the last kilobyte of it in whole lines, so that what a run on battery recorded can be read with `bn-trace` as soon as the device is plugged in again, without taking the card out.
- **It switches the device off when the battery has read under 3.40 V three lines running** (`-DBN_POWER_CHECK_STOP_MV=` sets another voltage), having said so in the file and closed it, so that a run nobody ends does not empty the cell.
  With USB power there it waits until the reading is 200 mV lower than that: the battery is being charged, unless what says so is wrong.

It writes to the card only in `/biblionaut-power` and removes nothing.
It goes with any of the other checks, though one that keeps the device at work leaves little to record, and Power then runs that check again as it does without this one; it does not go with the viewers of drawings, text or books, since the refreshes it records are the test pattern's.
With the power check built in, Power does not put the device to sleep.

On an X4 built with `light`, USB power plugged in while the chip sleeps restarts the firmware, and leaves no crash report: the record ends there, and the next start begins another.
Why is not yet known.

`e2e.PowerCheck` runs it on the desktop over a folder standing for the card, with a battery and a gauge that read what they are told: the record it keeps, what it sends of the record before, and its switching off.
