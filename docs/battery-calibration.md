# Calibrating the battery gauges

Every device shows how much of its battery's charge is left, as a percentage ([Power](power.md#how-much-charge-is-left)).
To work it out, each device's port has a model of its battery (`core::BatteryModel`): the charge that a full battery gives until it reads 3,400 mV, and its voltage at each tenth of that charge.
Only the T5's model was measured on the device.
The others are estimates from published figures, and this document describes where each came from, how far off it can be, and the runs that replace it with a measurement.

## What each device uses now

| Device | How the application works out the level | Capacity | The model |
|---|---|---|---|
| T5 | Counts the charge with its gauge | 1,462 mAh | Measured |
| X3 | Counts the charge with its gauge | 630 mAh | Estimated |
| Metalio E-Ink 4 | Counts the charge with its gauge | 970 mAh | Estimated |
| Metalio E-Ink 4 Plus | Counts the charge with its gauge | 1,950 mAh | Estimated |
| X4 | From the voltage alone | 630 mAh | Estimated |
| PaperS3 | From the voltage alone | 1,750 mAh | Estimated |
| Eegoread A4 and A4 Lite | Takes the percentage that its gauge works out | 1,950 mAh | Not used |
| Older Eegoread units, without a gauge | From the voltage alone | 1,950 mAh | Estimated |

The voltage of each model at each tenth of the charge, in millivolts:

| Charge left | 0% | 10% | 20% | 30% | 40% | 50% | 60% | 70% | 80% | 90% | 100% |
|---|---|---|---|---|---|---|---|---|---|---|---|
| T5, measured | 3398 | 3484 | 3542 | 3577 | 3603 | 3636 | 3698 | 3776 | 3865 | 3963 | 4098 |
| X4 and X3 | 3400 | 3645 | 3720 | 3755 | 3775 | 3805 | 3855 | 3920 | 3985 | 4025 | 4110 |
| PaperS3 and Eegoread | 3400 | 3645 | 3720 | 3755 | 3775 | 3805 | 3855 | 3905 | 3965 | 4045 | 4130 |
| Both Metalios | 3400 | 3580 | 3665 | 3725 | 3765 | 3810 | 3870 | 3950 | 4050 | 4190 | 4370 |

## Where the estimates come from

`THIRD_PARTY.md` lists the sources.

**The capacities** are 97% of the rated ones: 650 mAh for the X4 and the X3, 1,000 mAh for the E-Ink 4, 1,800 mAh for the PaperS3, and 2,000 mAh for the E-Ink 4 Plus and the Eegoread.
The T5's battery gave 1,462 mAh, which is 97% of the 1,500 mAh published for the T5 S3 Pro.
This project has found no rating published for the T5 S3 Pro Lite itself, so the 97% is itself an assumption.

**The PaperS3's and the Eegoread's voltages** follow the curve that FreeInk's SDK uses for a battery charged to 4.2 V: 3450, 3680, 3740, 3770, 3790, 3820, 3870, 3920, 3980, 4060, and 4200 mV.
That curve describes a battery at rest, so the table is 15 mV lower, an assumed allowance for the load of a device that is awake.
It is then stretched to reach 3,400 mV at 0%, on the assumption that 1% of the charge lies below the curve's end.
Its 100% is a PaperS3's reading, 4,130 mV, with a full battery and USB power present.

**The X4's and the X3's voltages** follow the same curve up to 50%.
From 60% to 90% they come from an X4 that ran for 12.8 hours at a steady load, in which its battery fell from 4,060 to 3,823 mV.
That run did not reach the end of the battery, so its place on the scale is an assumption: that it began with 97% of the charge and used 3.3% an hour, which is 21 mA.
The 100% is what an X4 with a full battery read on its cable, 4,107 to 4,112 mV.
No X3 has been measured; it has the X4's table because it has the same maker and a battery of the same rating.

**The Metalios' voltages** come from a table in the maker's firmware for the E-Ink 4 Plus: 3300, 3481, 3565, 3624, 3663, 3702, 3757, 3828, 3919, 4021, and 4211 mV.
The maker measured it on the Plus's battery, after a charge to 4.3 V, at about 1,000 mA.
The model adds 95 mV, for a load of about 50 mA in place of 1,000 and an assumed resistance of 0.1 Ω, and stretches the table to a charge of 4.4 V, as the maker's firmware charges the Plus.
An E-Ink 4 has read 4,383 mV while it charged.
This firmware sets neither charger's voltage, so a charger that has lost its maker's setting charges to less, and the table is then too high ([The end of a charge](#2-the-end-of-a-charge)).
The E-Ink 4 has a smaller battery, for which this project has found no table.

## How far off an estimate can be

Batteries that charge to the same voltage can have very different curves.
At 3,750 mV, the T5's measured model gives 67%, and the PaperS3's estimate 29%.
Until a device has been measured, its level can be wrong by that much.
What an error in the model does depends on how the device works out its level:

- **Where a gauge counts the charge**, the table gives the level at each start of the firmware, and the level counts from there.
  The T5 and both Metalios start again whenever they wake from sleep, so the table matters on them at every waking.
  After a full charge, and until the next start, the level depends only on the capacity.
  If the battery really gives 10% less than the model's capacity, the level then reads 10% when the battery is empty.
- **Where the level comes from the voltage alone**, it depends on the table all the time, and not on the capacity.
  In the flat middle of the curve, from 20% to 50%, 3 mV are 1%, so a table that is 30 mV out is 10% out.
- **Where the gauge works out the percentage**, the level depends on the profile that the maker's firmware gave the gauge.

So every device but the Eegoread needs a measured table, and the X4 and the PaperS3 need it the most.

## The tests, in order

| Test | Devices | How long | What it shows |
|---|---|---|---|
| [1. Switching off](#1-switching-off) | E-Ink 4, E-Ink 4 Plus | 5 minutes | That a run can be left alone |
| [2. The end of a charge](#2-the-end-of-a-charge) | All but the T5, where it works | One charge | That the firmware sees a full battery |
| [3. The full discharge](#3-the-full-discharge) | All | 10 to 24 hours, by calculation | The model |
| [4. Checking the new model](#4-checking-the-new-model) | All | A second discharge | How far off the level still is |

One night is enough for the third test on the E-Ink 4; the X4, the X3, the PaperS3, and the Eegoread need up to a day, and the Plus's time is not known ([the table below](#how-long-a-discharge-takes)).

All four use the [power check](power.md#keeping-a-record-of-the-battery), built with `-DBN_POWER_CHECK=awake`.
It keeps the device awake, and writes a line a minute to a new file in `/biblionaut-power` on the card.
With `-DBN_POWER_CHECK_BUSY=ON`, it also keeps the processor busy for 25 of every 30 minutes on the battery, so that a discharge takes less time ([Draining the battery faster](power.md#draining-the-battery-faster)).
Reading the whole record takes a card reader on a computer.
At its next start the check also sends the end of the record on the diagnostic stream, but only the last kilobyte.

Build the check for the device's board, in a directory of its own:

```
tools/idf -B "$PWD/build/fw-power" -DSDKCONFIG="$PWD/build/fw-power/sdkconfig" \
  -DBN_POWER_CHECK=awake -DBN_POWER_CHECK_BUSY=ON build
tools/idf --board metalio4 -B "$PWD/build/fw-metalio4-power" \
  -DBN_POWER_CHECK=awake -DBN_POWER_CHECK_BUSY=ON build
```

The first command serves the X4 and the X3.
The second serves the E-Ink 4; for another board, put `t5`, `papers3`, `metalio4plus`, or `eegoreada4` in place of `metalio4`.
To flash the check, add `--device NAME` before those options and `flash` after `build` ([Which device](building.md#which-device)), and flash the reader again after the last test.
Leave out the option that builds the T5's, the PaperS3's, or the Plus's panel in, because nobody watches the panel during these runs.

### 1. Switching off

The check switches the device off at 3,400 mV, so that a run left alone does not drain the battery further.
Neither Metalio has been seen to switch off with this firmware, so try that first.

1. Build the check with `-DBN_POWER_CHECK_STOP_MV=5000` added, which every battery is below, and flash it.
2. Unplug the device within two minutes of its start.
3. Four minutes after the start, connect USB power again and read the record.
   Its last line gives the time at which the check switched the device off, about three minutes after the start.
   If the device was off, the check began a new file when the device started again.

If the device does not switch off, do not leave it alone with a battery that is nearly empty.
Supervise the end of its discharge, as for the X3 (below).

### 2. The end of a charge

A discharge must begin with a full battery, and a level that counts the charge begins again at each full one.
Only the T5's charger reports that the charge is done.
On the other devices the firmware infers it: USB power runs the device, no charge has gone into the battery for 10 s, and the battery reads close to the voltage it is charged to.
The E-Ink 4 Plus asks its charger for this ([Power](metalio4plus.md#power)), and the others use what they have (`hw/charge_end.h`).
No device has been seen to reach that state yet, except the T5.

1. Flash the check, with the usual stop voltage, and leave the device on USB power overnight.
   Use a wall charger for a charge from low, except on the Eegoread, whose firmware sees a full battery only while a computer is connected.
2. Look for the line `the charger reports the charge done` in the record.
3. In the lines before it, find the voltage at which `mv=` stopped rising, and, on a device with a counting gauge, the last `ma=` above zero.

What to look for on each device:

- **X3**: the line comes once `ma=0` and at least 4,050 mV.
  Note also whether `counted_mah` returns to 0 then, as TI's reference says it does when the gauge counts the battery as full.
- **E-Ink 4**: the line comes once `ma=0` and at least 4,300 mV.
  An E-Ink 4 has read 4,383 mV while it charged, so its battery should rest near 4.4 V once it is full.
  If it rests near 4.2 V, the charger has lost the settings that the maker's firmware gave it.
  The line then never comes, and the model's table is for the wrong voltage.
- **E-Ink 4 Plus**: the firmware reads the charger's voltage from its registers, and logs `the charge is done` with that voltage.
  It should be 4,400 mV: the maker's firmware sets that, and this firmware leaves the charger as it is.
  A Plus has read 4,373 mV with 74 mA still going into its battery, so its charger had that setting then.
  If the console shows a lower voltage, such as the 4,200 mV that is the default of TI's BQ25620, the charger has gone back to its default.
  The model is then for the wrong voltage: a full battery has less charge than the model's capacity, so the level still reads above 0% when the battery is empty.
  Decide which voltage the port should charge to before the full discharge, because the model holds only for that one.
- **PaperS3**: the line comes once the charger's pin shows that it no longer charges, at 4,050 mV or more.
- **Eegoread**: the same, while a computer is connected.
  On a unit with a gauge, `percent=` should read 100.
- **X4**: nothing shows the end of a charge, so there is no such line.
  Leave it on USB power until `mv=` has not risen for an hour.

If the line never comes although the battery is full, note what the record shows instead, and correct the port's rule or its voltage (`kFullMv` in the port's `power.cpp`).
The discharge can go ahead without it, with `--from-start` (below).

### 3. The full discharge

1. Charge the device with the check running, as in the second test, until the battery is full.
2. Put the device somewhere at room temperature, uncovered, with its front light off.
3. Unplug it, and leave it alone until the check switches it off: no presses, and no USB power, which would end the run.
4. Take the card out, copy the record from `/biblionaut-power`, and give it to the script:

```
tools/battery-model.py 0001.log                               # T5, X3, E-Ink 4, E-Ink 4 Plus
tools/battery-model.py --capacity 1750 0001.log               # PaperS3
tools/battery-model.py --capacity 630 --from-start 0001.log   # X4
tools/battery-model.py --capacity 1950 0001.log               # Eegoread
```

Add `--from-start` wherever the record has no `the charger reports the charge done`.
The script then takes the record's first line on the battery as full, so be sure that it was.

On a device with a counting gauge, the script measures the capacity and the table.
On the others nothing measures the charge.
The script takes it to fall evenly with time, which holds because the check does the same thing in every half hour, and the capacity it prints is the one you gave it.
That number changes neither the table nor the level, which on those devices comes from the voltage.

A busy processor lowers the battery's voltage, so the script takes the voltages from the five minutes of every half hour in which the processor is idle.
The table then holds for a device in normal use.
In a simulation of these models, with 45 mA while the processor is idle, 105 mA while it is busy, and a battery of 0.1 to 0.2 Ω, the level from the resulting table was at most 1.5% off where a gauge counts the charge, and 2.6% where nothing does.
Without the busy processor it was at most 1.1% off.

[Measuring a battery](power.md#measuring-a-battery) describes what else the script checks.

The run also tells whether the reader can switch the device off by itself at 3,400 mV ([Switching off when the battery is low](power.md#switching-off-when-the-battery-is-low)).
It can if the record goes down to that voltage without a restart, and the check then switched the device off.
In the ports of the X4, the Eegoread, and the E-Ink 4 (`hw/*/power.cpp`), `SwitchOffUnderMv()` returns 0, and such a run is what it needs to return 3,400.
A device that stops or restarts before 3,400 mV needs a limit above the voltage at which it did.

#### How long a discharge takes

These are calculations, not measurements: the model's capacity divided by an assumed current.

| Device | Current, idle and busy | With `BN_POWER_CHECK_BUSY` | Without it |
|---|---|---|---|
| X4, X3 | 21 and 28 mA | 24 hours | 30 hours |
| E-Ink 4 | 45 and 105 mA | 10 hours | 22 hours |
| PaperS3 | 45 and 105 mA | 18 hours | 39 hours |
| Eegoread A4 and A4 Lite | 45 and 105 mA | 21 hours | 43 hours |
| E-Ink 4 Plus | 45 to 60 mA idle, busy not known | Not known | 33 to 43 hours |

The difference between busy and idle comes from Espressif's datasheets: 60 mA for an ESP32-S3 with both cores at work, and 7 mA for the single core of the X4's and the X3's ESP32-C3.
No device has run with a busy processor yet.
On a device with a counting gauge, compare `ma=` in the record before and after the first `the check keeps the processor busy` to see what it really draws.
Only the T5 has made a full discharge: 21 hours and 51 minutes, at 66 to 70 mA with its front light at full and its processor idle.

#### The X3

The X3 cannot switch itself off.
At 3,400 mV the check closes the record, and the device stays on and goes on draining the battery.
So someone must be there at the end to plug it in.
With a busy processor, begin the run in the middle of the day: it should end about a day later.
The run may be shorter than that estimate, so look at the device now and then from the morning of the second day on.
When the record has ended, the screen turns all black: plug the X3 in then.
Every record of an X3 has `usb=0`, on the cable too; the script tells the discharge by the current.

#### The Eegoread

On a unit with a gauge, the run does not replace a model: it tests the gauge.
The script compares the level, which is the gauge's percentage, with the share of the run that was left, and prints the largest difference.
If they stay within 10% of each other, leave the port as it is.
If they do not, the profile in the gauge does not suit the battery.
Then put the measured table into the port, and have `GaugePercent()` return nothing, so that the level comes from the voltage.

On an older unit, first look at the startup report, which gives the voltage that the firmware measures on GPIO10.
No older unit has run this firmware.
With a full battery it should read 4,100 to 4,200 mV; if it does not, correct the divider in the port (`kDividerThousandths`) before the run.

### 4. Checking the new model

1. Replace the port's `capacityMah` and `millivoltsAtTenths` (`hw/*/power.cpp`) with what the script printed.
   Change the comment beside them, and the tables above, to say that they were measured, and at which load.
2. Build the check again, and run the full discharge a second time.
   For the X4, the PaperS3, and an Eegoread without a gauge, build it with `-DBN_POWER_CHECK_BUSY=OFF`, and allow for the longer run.
   Their level comes from the voltage alone, which a busy processor lowers, so the script does not compare it in a run with one.
3. Give the script the new record.
   It prints how far the level was from the charge left, at worst.

A model that is right gives a largest difference of a few percent.
Aim for 5% or less where a gauge counts the charge, and 10% or less where the level comes from the voltage.
A second run on the same model also shows how much two runs differ, which one run cannot.

## What a calibration leaves out

- **The load.**
  The table holds for the load of the run.
  A front light, or a panel that refreshes, lowers the voltage, and a device that sleeps lightly while someone reads raises it ([Light sleep while reading](power.md#light-sleep-while-reading)).
  To see how much, read a book for an hour, and compare the level in the log with the level after ten minutes without a press.
  This affects only the devices whose level comes from the voltage.
- **The temperature.**
  A cold battery reads lower and gives less.
- **Age.**
  A battery loses capacity over the years, and the firmware does not learn the new one.
  Measure an old battery again.
- **Differences between units.**
  Each model comes from one device at most.
  If you have two of the same device, run the check on both.
