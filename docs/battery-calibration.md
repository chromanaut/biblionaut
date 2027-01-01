# Calibrating the battery gauges

Every device shows the charge left in its battery, as a percentage ([Power](power.md#how-much-charge-is-left)).
To calculate the percentage, each device's port has a model of its battery (`core::BatteryModel`, in `hw/*/power.cpp`).
The model states the charge that a full battery gives until its voltage is 3,400 mV, and the voltage at each tenth of that charge.
Only the T5's model was measured on the device.
This document gives the sources and the possible errors of the other models, which are estimates, and describes the runs that replace them with measurements.

## The models

| Device | Source of the level | Capacity (`capacityMah`) | Model |
|---|---|---|---|
| T5 | The gauge's count | 1,460 mAh | Measured |
| X3 | The gauge's count | 630 mAh | Estimated |
| Metalio E-Ink 4 | The gauge's count | 970 mAh | Estimated |
| Metalio E-Ink 4 Plus | The gauge's count | 1,950 mAh | Estimated |
| X4 | The voltage alone | 630 mAh | Estimated |
| PaperS3 | The voltage alone | 1,750 mAh | Estimated |
| Eegoread A4 and A4 Lite | The gauge's percentage | 1,950 mAh | Not used |
| Older Eegoread units, without a gauge | The voltage alone | 1,950 mAh | Estimated |

Each model's voltage at each tenth of the charge, in millivolts (`millivoltsAtTenths`):

| Charge left | 0% | 10% | 20% | 30% | 40% | 50% | 60% | 70% | 80% | 90% | 100% |
|---|---|---|---|---|---|---|---|---|---|---|---|
| T5, measured | 3398 | 3484 | 3542 | 3577 | 3603 | 3636 | 3698 | 3776 | 3865 | 3963 | 4098 |
| X4 and X3 | 3400 | 3645 | 3720 | 3755 | 3775 | 3805 | 3855 | 3920 | 3985 | 4025 | 4110 |
| PaperS3 and Eegoread | 3400 | 3645 | 3720 | 3755 | 3775 | 3805 | 3855 | 3905 | 3965 | 4045 | 4130 |
| Both Metalios | 3400 | 3580 | 3665 | 3725 | 3765 | 3810 | 3870 | 3950 | 4050 | 4190 | 4370 |

## Where the models come from

`THIRD_PARTY.md` lists the published sources.

**The T5's model** comes from one full discharge at room temperature.
The T5 stayed awake with its front light at full, and refreshed its panel every 10 s during every other quarter of an hour.
It drew about 70 mA, and its battery gave 1,462 mAh in 22 hours.
A level of 0% is the end of that run at 3,400 mV, where the cell still has some charge.

**The other capacities** are 97% of the rated capacities: 650 mAh for the X4 and the X3, 1,000 mAh for the E-Ink 4, 1,800 mAh for the PaperS3, and 2,000 mAh for the E-Ink 4 Plus and the Eegoread.
The T5's battery gave 97% of the 1,500 mAh published for the T5 S3 Pro.
This project has found no rating for the T5 S3 Pro Lite itself, so the 97% is an assumption.

**The PaperS3's and the Eegoread's voltages** follow the curve that FreeInk's SDK uses for a battery charged to 4.2 V: 3450, 3680, 3740, 3770, 3790, 3820, 3870, 3920, 3980, 4060, and 4200 mV.
That curve describes a battery at rest, so the table is 15 mV lower, an assumed allowance for the load of an awake device.
The table also extends the curve to 3,400 mV at 0%, and assumes that 1% of the charge is below the curve's end.
The voltage at 100% is from a PaperS3 with a full battery and USB power present.

**The X4's and the X3's voltages** follow the same curve up to 50%.
The voltages from 60% to 90% come from an X4 that ran for 12.8 hours at a steady load, from 4,060 to 3,823 mV.
To assign a percentage to each voltage, the model assumes that the run began with 97% of the charge and used 3.3% an hour, or 21 mA.
The voltage at 100% is from an X4 with a full battery and USB power present.
Nobody has measured an X3, which has the X4's table because it has the same maker and the same rated capacity.

**The Metalios' voltages** come from a table in the maker's firmware for the E-Ink 4 Plus: 3300, 3481, 3565, 3624, 3663, 3702, 3757, 3828, 3919, 4021, and 4211 mV.
After a charge to 4.3 V, the maker measured the table at a current of about 1,000 mA.
The model adds 95 mV for the much lighter load of this firmware, which assumes a resistance of 0.1 Ω.
The model also stretches the table to 4.4 V, the voltage to which the maker's firmware charges the battery.
This firmware does not set the voltage in either charger.
If a charger loses the maker's setting, it charges to a lower voltage, and the table is then too high ([The end of a charge](#2-the-end-of-a-charge)).
The E-Ink 4 has a smaller battery, for which this project has found no table.

## How far off an estimate can be

Two batteries that charge to the same voltage can have very different curves.
At 3,750 mV, the T5's measured model gives 67%, and the PaperS3's estimate 29%.
The effect of such an error depends on the source of the level:

- **The gauge's count:** the table gives the level at each start of the firmware, and the count gives every change after that.
  The T5 and both Metalios start again at each wake, so the table matters each time.
  From a full charge until the next start, only the capacity matters.
  If the battery gives 10% less than the model's capacity, the level reads 10% when the battery is empty.
- **The voltage alone:** the level depends on the table all the time, and not on the capacity.
  In the flat middle of the estimated curves, from 20% to 50%, 1% is only about 3 mV, so an error of 30 mV in the table is an error of about 10% in the level.
- **The gauge's percentage:** the level depends on the profile that the maker's firmware gave the gauge.

The X4 and the PaperS3 therefore need a measured table the most.

## The tests, in order

| Test | Devices | How long | Result |
|---|---|---|---|
| [1. Switching off](#1-switching-off) | E-Ink 4, E-Ink 4 Plus | 5 minutes | You can leave a run alone |
| [2. The end of a charge](#2-the-end-of-a-charge) | All but the T5, where it works | One charge | The firmware detects a full battery |
| [3. The full discharge](#3-the-full-discharge) | All | [10 hours to 2 days](#how-long-a-discharge-takes) | The model |
| [4. Checking the new model](#4-checking-the-new-model) | All | A second discharge | The remaining error |

All four use the [power check](power.md#keeping-a-record-of-the-battery), which keeps the device awake and writes a line a minute to a new file in `/biblionaut-power` on the card.
`-DBN_POWER_CHECK_BUSY=ON` shortens the discharge ([Draining the battery faster](power.md#draining-the-battery-faster)).
You need a card reader to read a whole record, because the check sends only its last kilobyte on the diagnostic stream.

Build the check for the device's board, in a separate directory:

```
tools/idf -B "$PWD/build/fw-power" -DSDKCONFIG="$PWD/build/fw-power/sdkconfig" \
  -DBN_POWER_CHECK=awake -DBN_POWER_CHECK_BUSY=ON build
tools/idf --board metalio4 -B "$PWD/build/fw-metalio4-power" \
  -DBN_POWER_CHECK=awake -DBN_POWER_CHECK_BUSY=ON build
```

The first command is for the X4 and the X3.
The second is for the E-Ink 4; for another board, replace `metalio4` with `t5`, `papers3`, `metalio4plus`, or `eegoreada4`.
To flash the check, add `--device NAME` before those options and `flash` after `build` ([Which device](building.md#which-device)).
Flash the usual firmware again after the last test.

**Do not build in the panel of the T5, the PaperS3, or the E-Ink 4 Plus**, because nobody watches the panel during these runs.

### 1. Switching off

The check switches the device off at 3,400 mV, so that an unattended run does not drain the battery further.
Nobody has seen either Metalio switch off with this firmware, so test that first.

1. Add `-DBN_POWER_CHECK_STOP_MV=5000` to the build, and flash the check.
   Every battery's voltage is below 5,000 mV.
2. Unplug the device within two minutes of its start.
3. Four minutes after the start, connect USB power again and read the record.
   Its last line gives the time at which the check switched the device off, about three minutes after the start.
   If the device was off, the check began a new file when it started again.

**If the device does not switch off, do not leave it alone with a battery that is nearly empty.**
Supervise the end of its discharge, as for [the X3](#the-x3).

### 2. The end of a charge

A discharge must begin with a full battery, and a counted level starts again at 100% after each full charge.
The T5's charger reports that the charge is done.
On the other devices, the firmware [infers it](power.md#the-end-of-a-charge), and nobody has seen any of these devices reach that state.

1. Flash the check with the usual stop voltage, and leave the device on USB power overnight.
   Use a wall charger to charge a battery that is low, except for the Eegoread, whose firmware detects a full battery only while a computer is connected.
2. Look for the line `the charger reports the charge done` in the record.
3. In the lines before it, find the voltage at which `mv=` stopped rising and, if the gauge counts the charge, the last `ma=` above zero.

Each device needs a different check:

- **X3**: the line comes after `ma=0` at 4,050 mV or more.
  Note also whether `counted_mah` returns to 0, as TI's reference says it does when the gauge counts the battery as full.
- **E-Ink 4**: the line comes after `ma=0` at 4,300 mV or more.
  An E-Ink 4 read 4,383 mV while it charged, so a full battery should rest near 4,400 mV.
  If it rests near 4,200 mV, the charger has lost the maker's settings.
  The line then never comes, and the model is for the wrong voltage.
- **E-Ink 4 Plus**: the console shows `the charge is done`, with the voltage that the charger charges to.
  It should be 4,400 mV, which the maker's firmware sets and this firmware does not change.
  If it is lower, such as 4,200 mV, the charger has returned to its default.
  The model is then wrong: a full battery has less charge than the model's capacity, so the level is above 0% when the battery is empty.
  Choose the voltage that the port should charge to before you run the full discharge, because the model applies only to that voltage.
- **PaperS3**: the line comes at 4,050 mV or more, after the charger's pin shows that the charge has stopped.
- **Eegoread**: the same as the PaperS3, while a computer is connected.
  On a unit with a gauge, `percent=` should be 100.
- **X4**: the firmware cannot detect the end of a charge, so the record has no such line.
  Leave the device on USB power until `mv=` has not risen for an hour.

If the line never comes although the battery is full, correct the port's rule or its voltage (`kFullMv` in the port's `power.cpp`) to match the record.
You can still run the discharge, with `--from-start` (below).

### 3. The full discharge

1. Charge the device with the check running, as in the second test, until the battery is full.
2. Put the device at room temperature, uncovered, with its front light off.
3. Unplug it, and leave it alone until the check switches it off.
   USB power would end the run.
4. Copy the record from `/biblionaut-power` on the card, and pass it to the script:

```
tools/battery-model.py 0001.log                               # T5, X3, E-Ink 4, E-Ink 4 Plus
tools/battery-model.py --capacity 1750 0001.log               # PaperS3
tools/battery-model.py --capacity 630 --from-start 0001.log   # X4
tools/battery-model.py --capacity 1950 0001.log               # Eegoread
```

Add `--from-start` if the record has no line `the charger reports the charge done`.
The script then assumes that the battery was full at the record's first line on battery power, so make sure that it was.

If the gauge counts the charge, the script measures the capacity and the table.
Otherwise it assumes that the charge falls evenly with time, and prints the capacity that you gave it.
The assumption is good enough because the check repeats the same load every half hour.
The capacity then affects neither the table nor the level, which comes from the voltage.

A busy processor lowers the battery's voltage, so the script takes the voltages only from the idle phases.
In a simulation of these models, the level from the resulting table differed from the charge left by at most 2% if a gauge counts the charge, and by at most 3% otherwise.
[Measuring a battery](power.md#measuring-a-battery) lists the records that the script rejects.

The run also shows whether the application can switch the device off at 3,400 mV ([Switching off when the battery is low](power.md#switching-off-when-the-battery-is-low)).
If the record reaches that voltage without a restart, and the check then switched the device off, make `SwitchOffUnderMv()` return 3,400 in the port of the X4, the Eegoread, or the E-Ink 4.
If the device stops or restarts earlier, use a limit above the voltage at which that happened.

#### How long a discharge takes

These times are calculated: the model's capacity divided by an assumed current.

| Device | Current, idle and busy | With `BN_POWER_CHECK_BUSY` | Without it |
|---|---|---|---|
| X4, X3 | 21 and 28 mA | 24 hours | 30 hours |
| E-Ink 4 | 45 and 105 mA | 10 hours | 22 hours |
| PaperS3 | 45 and 105 mA | 18 hours | 39 hours |
| Eegoread A4 and A4 Lite | 45 and 105 mA | 21 hours | 43 hours |
| E-Ink 4 Plus | 45 to 60 mA idle, busy not known | Not known | 33 to 43 hours |

The current of a busy processor comes from Espressif's datasheets, and nobody has measured it on a device.
If the gauge measures the current, compare `ma=` in the record before and after the first `the check keeps the processor busy` to find the real difference.

#### The X3

**The X3 cannot switch itself off.**
At 3,400 mV the check closes the record and turns the panel black, and the device continues to drain the battery.
Someone must then plug it in.

With a busy processor, begin the run in the middle of the day, so that it ends about a day later.
The run may be shorter than that, so check the device from the morning of the second day on.

Every record of an X3 has `usb=0`, even on USB power, so the script detects the discharge from the current.

#### The Eegoread

On a unit with a gauge, the run tests the gauge's profile.
The script prints the largest difference between the gauge's percentage and the charge left.
If the difference is at most 10%, leave the port unchanged.
Otherwise, put the measured table into the port, and make `GaugePercent()` return nothing, so that the level comes from the voltage.

No older unit, without a gauge, has run this firmware.
On such a unit, first read the voltage in the startup report.
With a full battery it should be 4,100 to 4,200 mV.
If it is not, correct the divider in the port (`kDividerThousandths`) before the run.

### 4. Checking the new model

1. Replace the port's `capacityMah` and `millivoltsAtTenths` with the values that the script printed.
   Change the comment beside them, and the tables above, to state that they were measured, and at which load.
2. Build the check again, and run the full discharge a second time.
   For the X4, the PaperS3, and an Eegoread without a gauge, build it with `-DBN_POWER_CHECK_BUSY=OFF`, and allow for the longer run.
   A busy processor changes a level that comes from the voltage alone, so the script does not compare such a level in a busy run.
3. Pass the new record to the script, which prints the largest difference between the level and the charge left.

Aim for 5% or less if a gauge counts the charge, and for 10% or less if the level comes from the voltage.

## Limits of a calibration

- **The load.**
  The table applies to the load of the run.
  A front light or a refreshing panel lowers the voltage, and [light sleep while reading](power.md#light-sleep-while-reading) raises it.
  This matters most on the devices whose level comes from the voltage.
- **The temperature.**
  A cold battery has a lower voltage and gives less charge.
- **Age.**
  A battery loses capacity over the years, and the firmware does not adjust the model, so measure an old battery again.
- **Differences between units.**
  Each model comes from one device at most.
  If you have two of the same device, run the check on both.
