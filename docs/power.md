# Power

`core/power.h` is the interface through which the rest of the firmware learns about and controls the device's power.
It reports the battery's voltage, the current through the battery where a gauge measures it, the percentage left where a gauge works that out, whether USB power is present, and how long and how many times the chip has slept in light sleep.
It sets how the device spends the time when it has nothing to do (a `PowerMode`: awake, in light sleep, or with its clock lowered).
It also puts the device to sleep when the reader holds Power, chooses Sleep, or leaves the device idle, and switches the device off when its battery is low.

Three of these are easy to confuse:

- **Light sleep** is a way of spending idle time.
  The chip enters and leaves it by itself, many times a second, and everything in memory stays as it was.
- **Sleep** begins when the reader holds Power, chooses Sleep in the book menu, or [leaves the device idle](#sleep-when-nobody-uses-the-device).
  [Waking](panel-and-buttons.md#sleep) starts the application again.
  The X4, the T5, the PaperS3, the Metalio E-Ink 4 Plus, the Eegoread A4, the Metalio E-Ink 4, and the desktop's simulated devices support it.
  The X3 stays awake.
  The X4, the T5, the PaperS3, the Eegoread A4, and the Metalio E-Ink 4 sleep by switching off (below, [The Eegoread A4 and A4 Lite](eegoreada4.md#power), and [The Metalio E-Ink 4](metalio4.md#power)), and the Metalio E-Ink 4 Plus sleeps lightly with its board parked ([The Metalio E-Ink 4 Plus](metalio4plus.md#power)).
- **Switching off** disconnects the battery, for when the battery has too little charge left ([below](#switching-off-when-the-battery-is-low)), and for sleep on the X4, T5, PaperS3, Eegoread A4, and Metalio E-Ink 4.

All ports share the implementation of `Power::Controls()` in `hw/device.cpp`, which reads the selected device's physical traits.
If only the power controller can read the key, the book menu offers Sleep.
The sleep screen separately tells the reader whether to press or hold the key to wake the device.

## The battery, and switching off

On an X4 (`hw/x4/power.cpp`) the battery's voltage reaches an analog pin, halved, and the firmware reads it with the same converter the buttons use.
The firmware reads both through one owner of the converter (`hw/xteink/adc.h`).
ESP-IDF's timer task reads the buttons and the application's task reads the battery, and the converter rejects a reading while it makes another, so a FreeRTOS mutex admits one reading at a time.
The battery's reading releases the mutex after each of its 64 readings, so the buttons wait for one of them at the most.
The shared converter gets a second attempt at creation and at setting up each channel if the first fails.
If a channel fails again, a later start can try it again using the same converter.
On the X4, retrying the battery channel leaves the USB pin and sleep callbacks in place.
A voltage is the mean of 64 readings, corrected with the chip's own calibration where the chip has one.
One pin reports whether USB power is present.
The firmware reads that pin with the chip's internal pull-up switched off.
The chip starts with the pull-up on, and the board pulls the pin low by itself when there is no USB power.
With the two working against each other, the pin reads high for an instant, thousands of times a second, while the panel's supply is on.
Another pin keeps the battery connected for as long as the pin is high.
The firmware switches the device off by pulling that pin low and entering the chip's deepest sleep.
On battery the chip then has no power at all until someone presses the Power button, which starts the firmware from nothing.
If someone plugs in a USB cable just as the firmware does this, the chip only sleeps, and the hold that keeps the pin low through that sleep outlasts the restart that ends it.
So at every start the firmware releases the hold (`X4ReleaseHoldPin()`, `hw/xteink/power.h`); with the pin still low, the device would lose its power when the USB cable was unplugged.

The X4 sleeps by switching off: Power held puts it to sleep ([The panel and the buttons](panel-and-buttons.md#sleep)), and once the panel shows the screen for sleep, the port switches the device off, so that it draws nothing until Power starts it again.
On USB power, which would keep the chip powered, the port instead keeps the chip awake, so that a computer can still reach it, and looks at the Power button every 20 ms; the button held for 0.6 s restarts the chip, and the port switches the device off if USB power goes meanwhile (`hw/esp32/usb_wait.h`).
After a start from power-off, the button must also [stay down for 0.6 s](#holding-power-to-start), or the X4 switches off again.

The X3 uses the same pins for I2C that the X4 uses to read its battery voltage and detect USB power.
The firmware [detects the board](building.md#which-device) before it selects a power port or panel driver (`hw/xteink/platform.cpp`).
After each probe it releases both pins.
Only on an X3 does it reopen the bus, to read the battery gauge (`hw/x3/power.cpp`) and [the clock](wall-clock.md#the-x3s-clock).

The X3 logs voltage, current, and the gauge's charge estimate on the console at startup.
The firmware cannot put the X3 to sleep or switch it off, and no pin is known that shows whether USB power is present, so the port reports none.
The battery's level does not need that pin.
A current into the battery shows that it charges, and no current at all shows that USB power runs the device, because an X3 that is awake draws more than the gauge's dead band (below).

The X3, T5 (`hw/t5/power.cpp`), Metalio E-Ink 4 Plus, and Metalio E-Ink 4 read TI's BQ27220 gauge over I2C (`hw/parts/bq27220.h`).
The gauge's driver gives all four power ports their readings.
It checks that the gauge answers by reading its voltage, and reports nothing until the gauge has answered.
It retries once on failure and can try again on a later start, reusing the gauge's handle.
On the T5 and Metalio, a retry leaves the charger running.
The gauge reports the battery's voltage as it measures it, the current through the battery, the charge it counts as remaining, the charge it counts a full battery as holding, and the remaining charge as a percentage of the full one.
It counts those charges against the capacity that its settings give the battery, its design capacity, which is 3,000 mAh in TI's defaults and which a board's maker sets for its own battery.
The firmware reads the gauge's settings but never changes them, and the T5's startup report shows the design capacity and whether the gauge is sealed ([The startup report](t5.md#the-startup-report)).
The gauge measures once a second, in whole milliamps, so the firmware takes one reading of the voltage, not a mean of several as on the X4.
With TI's defaults, which the board's maker may have changed, the gauge reports a current within 5 mA of zero as zero.
With those defaults, below 10 mA the gauge puts itself to sleep and measures only once every 20 s.
So the current distinguishes a device that is awake from one with its clock lowered, but it does not show what light sleep draws.
For that, use the charge that the gauge counts, over a long run.

The T5 polls its BQ25896 charger for USB power up to four times a second.
Its power key wakes the board, but the firmware cannot read the key.
On battery, the reader can choose [Sleep](book-menu.md#its-lists) or wait for the inactivity timer.

Before saving the page for sleep or low-battery shutdown, the application asks the charger for a fresh reading.
If the charger reports USB power or fails to answer, the application keeps running.
After the panel rests, the port waits 200 ms for the card and checks the charger again.
Only a fresh reading that confirms battery power lets it turn off the front light and disconnect the battery through the charger's ship mode.
USB power would keep the board running and the command would only stop charging.
Holding Power or connecting USB starts the device again.
If the board stays powered after the application has ended its run, the port restarts the reader so it can respond to input again.
This also covers a cable connected while the panel refreshed.
The port avoids the chip's deepest sleep, which would cost about 2.5 KB of internal RAM and leave the firmware unable to detect Power.

The desktop has a stand-in (`hw/desktop/sim_power.h`).
It reports the voltage that `BN_BATTERY_MV` sets (4000 if the variable is not set), and assumes USB power is present unless `BN_ON_BATTERY` is set.
Switching it off ends the program.
It has a gauge only if `BN_BATTERY_MA` sets the current the gauge measures, in milliamps, negative for a battery that is discharging.
That gauge counts 1,000 mAh remaining of the 2,000 mAh it counts a full battery as holding, 50 percent, and counts nothing out of the battery.
The stand-in's battery has a made-up model: 2,000 mAh, and a voltage that rises evenly from 3,400 mV empty to 4,100 mV full.
So on the battery, the application works out a level on the desktop (below): 84% at 3,987 mV, and 86% at 4,000 mV.
With a gauge it counts from that level, and without one it follows the voltage.
The stand-in is empty at 3,400 mV, under which the application [switches it off](#switching-off-when-the-battery-is-low).
So a run with `BN_ON_BATTERY=1 BN_BATTERY_MV=3390` ends by itself a little more than two minutes after its start, and the last picture that [`BN_DISPLAY_OUT`](panel-and-buttons.md) saves is the screen for an empty battery.

## Holding Power to start

The X4, the Eegoread A4, and the Metalio E-Ink 4 sleep by switching off, and a press of Power gives them their power again, as can a bump of the key in a bag.
So when one of them starts from power-off on its battery, Power must stay down until the chip has run for 0.6 s (`core::kHoldUs`), or the firmware switches the device off again (`hw/esp32/start_press.h`).
The firmware does not wait for that before it works: meanwhile it starts the card and the panel, reads the settings, and prepares the first page.
Only the panel's first refresh waits, so a bump never changes what the panel shows.
On the A4, the front light can come on before that, if the reader left it on.

- At the start, `StartPress::Watch()` works out when the 0.6 s end.
  It reads the RTC's counter, which starts with the chip, because ESP-IDF's timer starts only once the bootloader has loaded the firmware.
- The timer that reads the keys notes whether Power comes up before then, even if someone presses it again (`StartPress::See()`).
- Before the first refresh, `StartPress::Confirm()` waits out what is left of the 0.6 s, and switches the device off if Power came up too soon.
  It reads the key itself too, so it does not depend on that timer.

Plugging in a USB cable can start a device too, with no key down, so the firmware switches nothing off while its power port reports USB power.
The X4 has a pin that shows USB power, and does not watch the key at all if the pin is high at the start.
The A4 and the E-Ink 4 have none, and learn of a computer only once it talks to the chip, so they ask after the 0.6 s.
They cannot tell a wall charger that does not charge the battery from no charger, so one that is plugged in with the battery full may start the device for a moment, after which it switches off again.

The panel's driver calls `StartPress::Confirm()` in the application's task, so the power never goes in the middle of a write to the card.
After a bump, the device therefore stays on, with its panel unchanged, until the first page is ready.
A start that opens a book writes nothing to the card before that, unless it must first import the book or its chapter.
An import that a bump cuts short loses no more than one that the battery cuts short ([The bundle](bundle.md)).
A firmware that never refreshes the panel does not switch off after a bump.

After a restart, or a start from the chip's deep sleep, the key need not stay down.
A device that switches off while something else still powers its chip enters deep sleep instead, and any press of Power ends that.
Nobody has tried a bump on any of the three devices yet.

## How much charge is left

The application works out how much of the battery's charge is left (`settings/battery_level.h`) on a device whose power port has a model of its battery (`core::Power::Model()`): the battery's capacity, and its voltage at each tenth of the charge.
Every port has one.
Only the T5's was measured on the device.
The others are estimates, which can be far off ([Calibrating the battery gauges](battery-calibration.md) gives their sources and describes how to measure them).

The application works out the level in one of three ways, by what the device has:

- **It counts the charge** where a gauge measures the current: on the T5, the X3, the Metalio E-Ink 4, and the Metalio E-Ink 4 Plus.
- **It takes the gauge's percentage** where the gauge works that out from a profile of this battery (`core::Power::GaugePercent()`): on the Eegoread A4 and A4 Lite.
- **It follows the voltage** where nothing measures the charge: on the X4, the PaperS3, and the older Eegoread units without a gauge.

### Counting the charge

The T5's gauge has TI's default settings, and the gauges of the two Metalios have at least TI's default capacity.
The gauge reckons against a battery of 3,000 mAh, where the T5's gives about 1,460 mAh down to 3.4 V, and its end-of-discharge thresholds are set for a different cell.
So its own percentage is wrong from full to empty.
On the run described below it read 57% with the battery full, fell from 32% to 7% within a quarter of an hour with 46% of the charge left, and read 0% for the last seven hours.
The current that the gauge measures, and the charge that it counts from that current, depend on none of those settings.
So the application counts the charge itself, and uses the gauge only as a meter.

The level is 100% when the port reports the charge done ([The end of a charge](#the-end-of-a-charge)).
From then on, it falls by the charge that the gauge counts out of the battery (TI's `RawCoulombCount()`), as a share of the battery's capacity, and rises by the charge that the gauge counts back in.
TI's reference describes that count as unsigned, cleared whenever the gauge counts the battery as full.
The T5's gauge never counts its battery as full, so the count is never cleared, and it runs below zero once more charge has gone in than came out.
After a run and a charge it read 63,812 on a T5, which is -1,724 in 16 bits.
So the firmware reads the count as signed, and the level follows its change from one reading to the next, which stays correct when the count wraps.
Until the port first reports the charge done, the level starts from the battery's voltage, by a table of the voltage at each tenth of the charge, and counts from there.
It does not start from the voltage while USB power is present or a current goes into the battery, because a battery that is charging reads a higher voltage than its charge gives.
Until the charge is done or the battery no longer charges, there is then no level.
If the gauge counts less out of the battery than it had counted when the battery was full, the level is 100% again.
Either the gauge has counted the battery as full by itself and cleared its count, or the battery took more charge than a start from the voltage assumed.
A clear moves a count below zero up instead, so the level is also 100% again after the count moves by more than a quarter of the capacity between two readings.
On the T5 that would take 22 A for the minute between the application's readings (calculated), so no current the battery gives or takes moves the count that far.

The T5's capacity and its table come from one run of the power check with page turns (below), measured on a T5.
The T5 ran from a full charge until its battery read 3,400 mV, awake, with its front light at full, and with its panel refreshing every 10 s in every other quarter of an hour.
Its battery gave 1,462 mAh, summed from the current that the gauge measured, in 21 hours and 51 minutes.
The voltage at each tenth of that charge, under a load of 66 to 70 mA:

| Charge left | 0% | 10% | 20% | 30% | 40% | 50% | 60% | 70% | 80% | 90% | 100% |
|---|---|---|---|---|---|---|---|---|---|---|---|
| mV | 3398 | 3484 | 3542 | 3577 | 3603 | 3636 | 3698 | 3776 | 3865 | 3963 | 4098 |

So 0% is the power check's stop at 3.4 V, not the end of the cell, which has more charge below that voltage.

### Following the voltage

Where nothing counts the charge, the level is what the model's table gives for the battery's voltage.
A refresh or a write to the card lowers the voltage for a moment, so the application uses the median of its last five readings, which are a minute apart.
The level falls with that median, and rises only when the median gives at least 5% more, so that it does not go up and down with the noise of the readings.
While the battery charges, its voltage gives no level, and there is none until the charge is done.
The X4 cannot tell when that is, so it shows no level on USB power.

This level is rougher than a counted one.
The voltage hardly changes in the middle of a discharge, where 3 mV are 1% by the estimated tables, and it also depends on the load and the temperature.

### The gauge's percentage

The Eegoread's CW2015 measures no current.
It works out the percentage from the voltage and a profile of the battery, which the maker's firmware gave it, and the level is that percentage.
A value over 100 is no reading.
Once a gauge has given a level, by its count or its percentage, the level stays as it was while the gauge does not answer.

### The end of a charge

The T5's charger reports that the charge is done, and the Metalio E-Ink 4 Plus's port works it out from what its charger reports ([Power](metalio4plus.md#power)).
The X3, the Metalio E-Ink 4, the PaperS3, and the Eegoread infer it (`hw/charge_end.h`): the battery has rested on USB power for 10 s at a voltage close to the one it is charged to.
"Rested" means that USB power runs the device and no charge goes into the battery.

| Device | How the port tells that the battery rests | At least |
|---|---|---|
| X3 | Its gauge measures no current | 4,050 mV |
| Metalio E-Ink 4 | Its gauge measures no current | 4,300 mV |
| PaperS3 | USB power is present, and the charger's pin shows that it does not charge | 4,050 mV |
| Eegoread A4 | A computer is connected, and the charger's pin shows that it does not charge | 4,050 mV |

The charge stays done until the battery charges again or USB power goes.
No charge has been watched to its end on any of these devices.

### The log line

The application reads the battery once a minute, and logs the level whenever it, or where it counts from, changes.
The line also gives the voltage and, where a gauge counts the charge, its count and its own percentage, so that the level can be checked against them.
On a device that follows the voltage, it reads `battery: 70 percent, from the voltage alone; 4070 mV`.

### Its limits

- **All the models but the T5's are estimates.**
  Until a device's battery has been measured, its level can be tens of percent off ([How far off an estimate can be](battery-calibration.md#how-far-off-an-estimate-can-be)).
- **It lives in memory only.**
  After a restart, a counted level starts from the voltage again, or, while the battery charges, there is none until the next full charge.
  The T5, the PaperS3, the X4, the Eegoread, and both Metalios restart whenever they wake from [sleep](#sleep-when-nobody-uses-the-device).
- **The capacity is fixed.**
  The level does not learn the capacity again as the battery ages.
- **The T5's table comes from one run, at one load and at room temperature.**
  A level from the voltage is only as close as the battery's voltage at that moment is to the table's.
- **Only the book viewer shows the level on the screen**, at the top right of each page ([The book viewer](book-viewer.md)).
  The diagnostic stream carries it too.

## Idle time

Every firmware has ESP-IDF's power management compiled in (`app/firmware/sdkconfig.power`), so that one build directory serves all of a board's firmwares.
Two kinds of firmware set a mode other than awake: the book viewer, which lets the device sleep lightly while it waits for a press ([Light sleep while reading](#light-sleep-while-reading)), and the power checks.
Every other firmware stays awake and at full speed.
Even so, every firmware does two things that serve a firmware that can sleep:

- **The hardware layer makes the loop's pause.**
  When the application requests a pause before its next turn (`App::PauseUs()`, [Diagnostics](diagnostics.md)), the loop waits in `hw::WaitForTurn()`.
  That wait ends early when the hardware layer has something for the loop: a button event, or the panel coming to rest.
  The loop reports to the hardware layer whether the application has work in progress (`App::Idle()`: the panel is busy, or a check is working).
  If it does, the hardware layer keeps the chip awake and at full speed, and the wait is 10 ms.
  If not, the wait is 30 ms, which is the shortest wait that always lets the chip sleep.
  When the firmware runs a viewer instead of the test pattern, the application reports that it is idle only while the book viewer waits for a press; the drawing viewer never does.
- **The buttons keep the chip awake while anything is happening with them.**
  The buttons' timer does not wake a sleeping chip, so while the chip sleeps the firmware reads the buttons once at each wakeup, every 30 ms.
  A reading that shows a change keeps the chip awake for the readings after it, which are 5 ms apart as always.
  So the time between the firmware first seeing a press and accepting it is the same as in a firmware that does not sleep.
  A button that is held down keeps the chip awake until it is released.
  The X4's Power button wakes the chip by itself, and so does a finger on the glass of [the Eegoread A4](eegoreada4.md#light-sleep-while-reading).
  On every board with a touch panel, a finger on the glass keeps the chip awake as a button does.

While the chip is in light sleep, ESP-IDF switches its pins off, as it must on the ESP32-C3 and does by default on the ESP32-S3 and the ESP32-S31.
The firmware keeps the pins that something outside the chip depends on as they are instead (`KeepPinThroughSleep()` in `hw/esp32/loop.h`).
On the X4 these are the bus's clock and data-out wires, the card's and the panel's select lines, the panel's reset and data-or-command lines, and the pin that keeps the battery connected.
Without that last pin, the device would switch itself off the first time it slept.
Each of the other boards has its own list: [the T5](t5.md#light-sleep-while-reading), [the PaperS3](papers3.md#light-sleep-while-reading), [the Metalio E-Ink 4 Plus](metalio4plus.md#light-sleep-while-reading), [the Eegoread A4](eegoreada4.md#light-sleep-while-reading), and [the Metalio E-Ink 4](metalio4.md#light-sleep-while-reading).
Where only the chip's pull-up holds an input high, the firmware keeps that pull-up on, and the input off (`KeepPullUpThroughSleep()`), and it does the same with a pull-down (`KeepPullDownThroughSleep()`).

### Light sleep while reading

The book viewer lets the device sleep lightly between turns while it waits for nothing but a press (`BookViewer::Idle()`).
That is while a page, a note, or the menu is on the panel and at rest, with no press waiting, nothing left to find or draw ahead, and the place and the settings saved.
It is not idle while it counts the pages of the chapter shown ([The lines above and below a page](book-viewer.md#the-lines-above-and-below-a-page)), imports a chapter ahead, or opens the chapter shown again after one ([Importing ahead](book-viewer.md#importing-ahead)).
After two seconds of counting on one displayed page the viewer pauses the count until it shows another page, so an unfinished count alone no longer keeps the device awake.
During the two seconds that a page rests before an import ahead, the device may sleep lightly; the loop still wakes every 30 ms, so the import begins on time.
The viewer saves them half a second after it shows a page ([Where a book was left](book-viewer.md#where-a-book-was-left)), so the device stays awake for that half second, and a restart while it sleeps loses no page turned.

At its start the application asks the device's port for light sleep (`App::StartLightSleep()`) if the screen it shows wants it (`Screen::WantsLightSleep()`), which only the book viewer does.
It asks before the viewer starts and allocates its memory, because ESP-IDF allocates room to keep the processor's state while the chip sleeps.
Every port but the X3's accepts.
The X3's port does not read USB power, so it could not keep the rule below, and the X3 stays awake while it shows a book.

A PaperS3 has slept lightly on its battery for a few minutes; what that saves has not been measured.
Light sleep while reading has not been tried on a T5, an Eegoread A4, or either Metalio.

The T5, the Metalio E-Ink 4 Plus, and the Eegoread A4 sleep with their front light on as well.
The first two then keep the crystal on that the light's PWM runs from, which costs some power in each sleep.
The Eegoread A4's light has a driver of its own, which needs nothing from the processor but a pin held high.
On the T5 and the Metalio E-Ink 4 Plus, the lines that switch the panel's high voltages are on an expander, which keeps its outputs while the processor sleeps.
On the X4, the Eegoread A4, and the Metalio E-Ink 4, the panel's own controller switches them.

As the power check does, the application keeps the device awake while USB power is present and for the first minute after each start (`App::kAwakeAtStartUs`), because a computer cannot reach a chip that sleeps.
For that it starts the port, which then reads USB power.
The application logs which way the device spends the time, and, at the end of each minute in which the chip slept, how long it slept and in how many sleeps.

Plugging a computer into an X4 while the chip sleeps lightly restarts the firmware, and leaves no crash report: the chip's RTC watchdog resets it inside the sleep.
The book viewer then opens the book where it was left.
Plugging the X4 into a wall charger did not restart it when this was tried.
This project has not found the cause.
A PaperS3 that had shown a page for a minute on its battery did not restart when it was plugged into a computer, the one time this was tried.
Nobody has tried it on a T5, an Eegoread A4, or either Metalio yet.

### Sleep when nobody uses the device

While the device shows a book, the application puts the device to sleep by itself ten minutes after the last press or touch (`BookViewer::kSleepAfterUs`).
It does what it does when Power is held: the viewer saves where the book was left and shows the screen for sleep, and the device then sleeps ([Going to sleep](book-viewer.md#going-to-sleep)).
The X4, the T5, the PaperS3, the Eegoread A4, and the Metalio E-Ink 4 switch off, and the Metalio E-Ink 4 Plus sleeps lightly with its board parked.
To wake the device, press Power briefly on the [PaperS3](papers3.md#power) or hold it on the other devices.
The book opens where the reader left it.
The same timer runs in the library.
Whether the timer expires or Power is held, a message at the foot of the list says that the device is asleep and how to wake it.
The X3 stays awake.

The screen that the application shows says how long to wait (`Screen::SleepAfterUs()`), and the application counts (`App::SleepIfUnused()`).
Every event from the buttons or the touch panel starts the count again, including a tap or hold on the T5 face button or Metalio Menu button.
The screen switcher reports the book viewer's timeout while reading and in the library.
The test pattern, other viewers, and a firmware running a check stay awake.
On a tour, which presses nothing, the book viewer names no time until the tour is done.

The application does not put the device to sleep by itself while USB power is present, so that a computer can reach the device.
The Eegoread A4 detects USB power only while charging or connected to a computer ([The Eegoread A4](eegoreada4.md#power)), and so does the Metalio E-Ink 4 ([The Metalio E-Ink 4](metalio4.md#power)).
The count begins when USB power goes, so a device taken off its charger stays on for the ten minutes.
When the time is up, the application asks the port to confirm that the device is running on its battery (`Power::ConfirmOnBattery()`).
If the port detects USB power or cannot get a reading, the device stays awake and the count begins again.

Work that the viewer does ahead does not put the sleep off.
An import ahead that is still running after ten minutes ends as it does when Power is held: the chapters imported so far stay on the card, and the viewer imports the rest after the device wakes.
A press made after the application has begun to put the device to sleep does not stop it.

The application logs that it puts the device to sleep: `power: no press or touch for 600 s, so the device goes to sleep`.

On the desktop, `BN_BOOK_SLEEP_MS` sets the time in milliseconds, and 0 means never.
The desktop assumes USB power unless `BN_ON_BATTERY` is set, so only a run with `BN_ON_BATTERY` goes to sleep by itself.

### How a start is kept short

A device that sleeps by switching off starts from nothing each time it wakes on battery, so every wake lasts as long as a start.
ESP-IDF makes two checks before the application's first code runs, and the firmware's settings leave both out:

- **The bootloader does not verify the firmware after a power-on** (`CONFIG_BOOTLOADER_SKIP_VALIDATE_ON_POWER_ON` in `app/firmware/sdkconfig.defaults`).
  By default, the bootloader reads the whole firmware from flash at every start, to compare its checksum and its hash.
  In the book viewer's firmware, loading and verifying took 0.19 s on an X4 and 0.18 s on an Eegoread A4, as their console logs show.
  With the setting, the bootloader reads only the parts that it copies into RAM.
  The partition table has one application, so a failed check would leave the bootloader nothing else to start.
  After any other kind of reset, such as a crash or a restart, the bootloader still verifies the firmware.
  The Metalio E-Ink 4 Plus restarts to wake, so it makes this check at every wake.
- **ESP-IDF does not test the PSRAM** (`CONFIG_SPIRAM_MEMTEST` in the settings of the ESP32-S3 and the ESP32-S31).
  By default, ESP-IDF writes and reads back every eighth word of the PSRAM at every start, and stops the firmware if one is wrong.
  The test took 0.41 s for the 8 MB of an Eegoread A4 and 0.32 s for the 16 MB of a Metalio E-Ink 4 Plus, as their console logs show.
  The report that each of these boards prints as it starts still writes and reads back a quarter of a megabyte (`SayPsram()`, `hw/esp32/bring_up.h`).

## Switching off when the battery is low

On a device whose port names a voltage for it (`core::Power::SwitchOffUnderMv()`), the application switches the device off by itself when the battery is low (`App::SwitchOffIfLow()`).
The T5, the PaperS3, and the Metalio E-Ink 4 Plus all use 3,400 mV.
The X4, the Eegoread A4 and A4 Lite, and the Metalio E-Ink 4 name no voltage, because this project has not run the battery of any of them down to find out where it is empty ([The full discharge](battery-calibration.md#3-the-full-discharge)).
Such a device runs until its battery gives out, and says nothing about it.
The X3 names none because the firmware can neither switch it off nor put it to sleep.

The application reads the battery's voltage as it starts and then once a minute, and switches the device off once three readings in a row are under that voltage, so that a moment of heavy load does not.
If the power port fails to start, the application tries again at the next scheduled reading.
A reading at or above the voltage or USB power begins the count again, even if USB power comes and goes between two readings.
A failed voltage reading does not count.
After the third low reading, the application asks the port to confirm battery power before putting the screen to sleep.
If the port detects USB power or cannot confirm the power source, the device stays awake and the count begins again.
On battery power, the viewer saves where the book was left and shows the screen for sleep.
That screen then says `Battery empty. Charge the device, then hold the power button to start.` in place of how to wake the device (`Screen::SleepOnEmptyBattery()`), over a book, the library, or its other tabs ([The sleep drawer](sleep-drawer.md#the-screens)).
Then the application switches the device off instead of putting it to sleep.
Power starts the device again, and the book opens where it was left.

If the battery is still low at that start and no charger is connected, the device switches off again after the third reading, two minutes after the start, with the same message.
The application does not act on the first reading alone.
The device does the most work as it starts, which can pull that reading down, and an empty battery that has rested can read above the limit.
A device that trusted one low reading could switch off at every start until someone connects a charger, although its battery is not empty.
Waiting costs little: at the 45 mA that a T5 draws awake, two minutes take 1.5 mAh of its battery's 1,460 (calculated).

If the device still has power after the shutdown attempt, the application calls the sleep routine.
The T5 tries the charger again and restarts if it still has power, and the PaperS3 asks its power controller again and does the same.

The application logs why: `power: the battery has read under 3400 mV 3 times in a row, now 3390 mV, so the device switches off`.
It does not read the battery while the device sleeps.
A firmware with a check does not switch the device off this way: the power check has its own rule (below).

## Keeping a record of the battery

A firmware built with `-DBN_POWER_CHECK=awake`, `light`, or `clock` puts the device in that mode and records what happens to its battery (`checks/power_check.h`), so that one mode can be compared with another.
For each mode, charge the device and unplug it.

On the X3, use only `awake` and supervise the run.
The check records voltage, current, and charge, but `usb=0` means the firmware cannot detect USB power on this board.
At the voltage limit the check closes the log and stops recording, but the X3 stays on.

On boards that can switch off, you can leave the check running on battery.
`awake` leaves the device as it is in a firmware without the check, awake and at full speed.
A build directory keeps the switches that it was configured with.
So you build each kind in its own directory, and leave the ordinary firmware's directory as it is:

```
tools/idf -B "$PWD/build/fw-power-light" -DSDKCONFIG="$PWD/build/fw-power-light/sdkconfig" \
  -DBN_POWER_CHECK=light build flash
```

You build a T5's power check the same way, with `--board t5` before the other arguments and its own directory (`tools/idf --board t5 -B "$PWD/build/fw-t5-power-awake" -DBN_POWER_CHECK=awake build`), and a Metalio E-Ink 4 Plus's with `--board metalio4plus`.
Use `--board papers3` for the [PaperS3](papers3.md#power).
The T5, the PaperS3, the Eegoread A4, and both Metalios accept `awake` and `light`, and refuse `clock`, which nobody has tried on them.
A T5 whose build sets `-DBN_T5_LIGHT` sleeps in a `light` check with its front light on, so the check then measures the light's own current too.
The check leaves the panel and its power circuits off unless the build enables the panel (`-DBN_T5_PANEL=ON`, `-DBN_PAPERS3_PANEL=ON`, or `-DBN_METALIO4PLUS_PANEL=ON`).
If the board stays on after a shutdown request, the check asks the power port whether it can safely fall back to sleep (`CanSleepAfterFailedShutdown()`).
The T5 and PaperS3 ports require a fresh reading that confirms battery power.
This keeps USB power from restarting the check each time it stops.

To find out what the refreshes cost, build the check with page turns: `-DBN_POWER_CHECK_TURN_S=10` has it alternate 15 minutes in which it turns no page with 15 minutes in which it turns the test pattern's page every 10 seconds, for as long as it runs.
The two kinds of phase differ only in the refreshes, so the difference between the current the gauge measures in each is what the refreshes cost, measured in one firmware.
A run on a T5 for that purpose builds the panel in too:

```
tools/idf --board t5 -B "$PWD/build/fw-t5-power-awake" -DBN_POWER_CHECK=awake -DBN_T5_PANEL=ON \
  -DBN_POWER_CHECK_TURN_S=10 build
```

### Draining the battery faster

A run that measures a battery ([below](#measuring-a-battery)) takes up to two days, because an awake device draws little while its processor waits.
`-DBN_POWER_CHECK_BUSY=ON` shortens it: while the battery powers the device, the check keeps every core of the processor busy (`hw::KeepProcessorBusy()`) for 25 of every 30 lines.
By Espressif's datasheets, that adds about 60 mA on an ESP32-S3 and 7 mA on an ESP32-C3; it has not been measured on a device.

A heavier load lowers the battery's voltage, so the check leaves the processor idle for the other five lines, whose voltages are those of a device in normal use.
It begins with those five, because the first lines after a charge give the voltage of a full battery.
It changes over just after it writes a line, so that each line covers one load only, and records each change:

```
power check: on the battery, in turn 5 lines with the processor idle and 25 with it kept busy
...
t=300 the check keeps the processor busy from now
...
t=1800 the check leaves the processor idle from now
```

The first line under the stop voltage ends the busy phases for the rest of the run, and only lines with the processor idle count toward switching the device off.
On USB power the check leaves the processor idle, so that the charge ends as it does without the option.
On a device that cannot tell whether USB power is present, it does so while the gauge measures no current out of the battery.
The option needs `awake`, and does not combine with page turns.

### The record

The record is a text file on the card, `/biblionaut-power/0001.log` and so on.
The check creates a new file at each start, with the first number that no file on the card has.
It keeps the record on the card and not on the diagnostic stream, because a device on USB is charging, and the USB port does not work while the chip sleeps.
The check writes and flushes every line as soon as it produces it, so a run that ends without warning loses at most one line.
On the desktop, run it with `BN_POWER_CHECK=light`, with `BN_STORAGE` naming the folder that stands for the card, `BN_POWER_CHECK_LINE_MS=1000` for a line every second instead of every minute, `BN_DISPLAY_SPEED=20` for a panel twenty times faster than the X4's, and `BN_BATTERY_MA=-38` for a gauge.
`BN_POWER_CHECK_TURN_MS` and `BN_POWER_CHECK_PHASE_MS` set how often the check turns a page and how long each phase lasts.
`BN_POWER_CHECK_BUSY_LINES` and `BN_POWER_CHECK_IDLE_LINES` set for how many lines the processor is busy and idle in turn; the desktop only records the changes.
With a page turned every 500 ms in phases of a second, and two buttons pressed:

```
power check: version 0.1.0-dev+3bb0edd2, build light, started by power on, a line every 1 s, off under 3400 mV
power check: alternately 1 s with no page turns and 1 s with a page turned every 500 ms
t=0 refresh 1 took 190616 us
t=0 press down, received by the loop 7479 us after the reading that first showed it
...
t=1 the check turns a page every 500 ms from now
t=1 usb=0 mv=3987 lo=3987 hi=3987 asleep_ms=0 awake_ms=1001 sleeps=0 turns=81 turn_gap_us=20820 reads=0 read_gap_us=0 unsettled=0 events=2 refreshes=2
t=1 gauge ma=-38 lo=-38 hi=-38 readings=1 mah=1000 full_mah=2000 percent=50 counted_mah=0 level=84
...
t=2 the check turns no pages from now
...
```

The first line names the firmware and the kind of check, and why the device started.
That way you can distinguish a start in the night caused by a watchdog, or by the supply falling too low, from a start by the device's owner.
On a device, the next line reports what the hardware says of the start beyond that: the chip's own reason for its last reset and, on the X4, whether the chip was in light sleep or awake when the reset came, as the stream's `start:` line does ([Diagnostics](diagnostics.md)).
A check with page turns then describes its phases on a line of its own, and records the start of each phase.

The lines that begin with a time and `usb=` come at the set interval.
Each one records:

- the seconds since the start;
- whether USB power is present;
- the battery's voltage in millivolts, with the lowest and highest of the readings that went into it;
- how long the chip was asleep and how long it was awake since the last such line, and how many times it went to sleep;
- how many turns the loop made, and the longest gap between two turns;
- how many times the firmware read the buttons, and the longest gap between two readings, which, added to the 5 ms the firmware takes to accept a press, is the longest a first press can wait;
- how many changes a reading showed that the next reading reversed;
- and how many button events and refreshes there were.

(The desktop does not sleep and has no buttons to read.)

On a device whose battery has a gauge, the check follows each of these lines with a line that begins with the time and `gauge`.
The check queries the gauge once a second.
That line reports the current the gauge measured since the last such line: the mean of its readings in milliamps, negative while the battery is discharging, with the lowest and highest of them.
It also reports how many readings there were, and, from the last of them, the charge the gauge counts as remaining and as a full battery's, in milliamp hours, the percentage it reports, and the charge it has counted out of the battery (`counted_mah`).
On a device whose port has a battery model, it ends with the level that the application works out (`level`, [How much charge is left](#how-much-charge-is-left)), and `level=-` where there is none.
A run on battery from full to the stop voltage shows how much charge the battery really gave, summed from the current, against what the gauge counted, the percentages it reported, and the levels on the way.
`gauge unread` means the check queried the gauge and the gauge did not answer.
The check writes the gauge's data on its own line because a line of log text carries at most 192 bytes, and the interval's line uses most of them.

On a device whose battery has no gauge that measures the current, the line after each interval's begins with the time and `battery`, and gives only the level: `t=60 battery level=70`.
Where a gauge works out the percentage, the line gives that too, as it does on the Eegoread: `t=60 battery percent=41 level=41`.

The check writes each button event on its own line, with how long the loop took to receive the event after the reading that first showed it.
It writes each refresh on its own line too, with how long the refresh took, and does the same when USB power arrives or goes away, and when the port reports the charge done (`the charger reports the charge done`, on every device).
The check writes lines during its own turn, after the application has acted on a press, so that writing to the card does not delay the response to the press.

The check does three things for the device's sake and its owner's:

- **It keeps the device awake while USB power is present, and for the first minute after every start.**
  A computer cannot reach a chip that sleeps over USB.
  This lets a computer reach the device and flash other firmware to it: the device answers when it is plugged in, or within a minute of a press of the reset button.
- **At every start it sends the end of the previous file on the stream**, its last kilobyte in whole lines.
  So you can read with `bn-trace` what a run on battery recorded as soon as you plug the device in again, without removing the card.
- **It switches the device off when the battery has read under 3.40 V on three lines in a row, so that a run nobody stops does not drain the cell** (`-DBN_POWER_CHECK_STOP_MV=` sets another voltage).
  Before it switches the device off, it logs that in the file and closes the file.
  Where the panel works, it then shows a screen all black, which the panel keeps with no power, so that anyone can see that the run has ended; it waits at most a minute for the panel.
  When USB power is present, the battery is charging, so the check waits until the reading is 200 mV below that voltage.
  At that reading it asks the port to switch the device off even with USB power present, because the USB reading may be wrong.
  If the device stays on and can sleep, the check puts it to sleep once the panel is at rest.
  While the panel stays busy, the check tries to switch off again once a minute.

The check writes to the card only in `/biblionaut-power`, and deletes nothing.
It can be combined with any of the other checks, though a check that keeps the device busy leaves little to record.
With both built in, Power runs the other check again, as it does without the power check.
It cannot be combined with the viewers of drawings, text, or books, because the refreshes it records are the test pattern's.
With the power check built in, Power does not put the device to sleep.

On an X4 built with `light`, plugging in a computer while the chip sleeps restarts the firmware, as it does while reading ([Light sleep while reading](#light-sleep-while-reading)).
The record ends there, and the next start begins another file.

`e2e.PowerCheck` runs the check on the desktop over a folder that stands for the card, with a battery and a gauge that report the values the test sets.
It tests the record the check keeps, which part of the previous record the check sends, and how it switches the device off.

### Measuring a battery

One run of the power check from a full battery to the stop voltage gives a port the model of its battery (`core::BatteryModel`).
[Calibrating the battery gauges](battery-calibration.md) describes the run for each device, and the tests to make before and after it.
This section describes the script that reads the run's record:

```
tools/battery-model.py 0001.log
```

The script prints the battery's capacity and its voltage at each tenth of the charge, as the port's code has them.
It takes the charge from the gauge's count, and each voltage from the median of five lines of the record.
If the record has the level that the application worked out, the script also prints how far that level was from the charge left, at worst.

For a device whose gauge counts no charge, or that has no gauge, `--capacity` gives the battery's capacity in milliamp hours.
The script then takes the charge to fall evenly with time, which holds only at a steady load, so it rejects a record of a device that slept.
A record with page turns does not have a steady load either, and the script cannot tell.

From a record of a check that keeps the processor busy, the script takes only the voltages of lines at least two minutes after the processor became idle, and interpolates between them.
Where the charge comes from the time, the last lines, with the processor idle, count for more than the charge they use, which makes the table slightly less accurate ([The full discharge](battery-calibration.md#3-the-full-discharge)).
The script does not compare a level that comes from the voltage alone in such a run, because the busy processor lowers it.

It fails, and says why, if the record does not show a run from a full battery to the stop voltage, if the voltage does not fall with the charge, or if the gauge's count and the sum of its currents are more than 5% apart.
The script checks for USB power in both connection events and interval lines, even when the gauge missed a reading.
On a device that cannot tell whether USB power is present, it takes the run to begin with the first current out of the battery, and a later current into the battery to mean that the power came back.
The first and last intervals on the battery must each have a voltage, and a gauge reading with the same timestamp where the script uses the gauge's count.
If the device started again during the run, give the script each file, in order.
The final file must name a positive stop voltage and end with a battery reading below it.
Where the record does not have `the charger reports the charge done`, `--from-start` takes its first line on the battery as full.

Check that the device can switch itself off before leaving it to discharge, since even a sleeping device still draws some current.
On a board where that has not been tried, try it first, with a check whose stop voltage is above any the battery reads (`-DBN_POWER_CHECK_STOP_MV=5000`): unplugged within two minutes of its start, the device switches itself off at the check's third line, three minutes after the start.

A table holds for a load like the run's: at a heavier load, the same charge gives a lower voltage.
The end-to-end test `e2e.BatteryModel` runs the script on records of made-up batteries.
