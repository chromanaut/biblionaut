# The Metalio E-Ink 4 Plus

Metalio's E-Ink 4 Plus is a reader with a 1216 by 684 panel, a touch panel, four side keys, a card slot, and a battery.
Its chip is an ESP32-S31, with 16 MB of PSRAM inside it and 16 MB of flash beside it.
The panel, an E0470A14-AF, has no controller, so the processor generates each frame of a refresh, and a TPS65185 supplies the panel's voltages.
`tools/idf --board metalio4plus build` builds its firmware ([Other boards](building.md#other-boards)), and the board's code is in `hw/metalio4plus`.

To drive the panel, add `-DBN_METALIO4PLUS_PANEL=ON` ([The panel](#the-panel)).
For a device without a front light, add `-DBN_METALIO4PLUS_LIGHT=OFF` ([The front light](#the-front-light)).

The maker publishes no schematic.
The pins and parts in this document are those of the maker's own firmware for hardware version 1.4 of the board (`THIRD_PARTY.md`), except where a measurement on a device differed.

The chip's two RISC-V cores run at 320 MHz (`app/firmware/sdkconfig.defaults.esp32s31`).
The bootloader goes at 0x2000 in flash, and not at 0x0; `tools/idf flash` writes it there.

## The board's parts

On I2C (GPIO0 for data, GPIO1 for the clock):

| Address | Part | What the firmware does with it |
|---|---|---|
| 0x20 | TCA9555 expander | Detects the board by its answer, and switches the lines below |
| 0x51 | PCF8563 clock | Detects the board by its answer, and keeps the time ([The clock](wall-clock.md)) |
| 0x68 | TPS65185 | Switches the panel's voltages at each refresh; the chip answers only while it is awake |
| 0x38 | FT6336U touch controller | Reads it every 5 ms |
| 0x55 | BQ27220 battery gauge | Reads the battery ([Power](#power)) |
| 0x6B | CX25601N charger | Sets it up, and reads from it whether USB power is present ([The charger](#the-charger)) |
| 0x19 | SC7A20H motion sensor | Reads its ID once, for the startup report |

The expander's lines (`hw/parts/tca9555.h`):

| Line | What it does |
|---|---|
| P00, P01, P02 | The TPS65185's VCOM_CTRL, PWRUP, and WAKEUP |
| P03 | Runs the vibration motor while high |
| P05 | Powers the camera and the screen while high |
| P04, P06 | The amplifier, and the audio's route |
| P07 | The TPS65185's PWR_GOOD, which reads high while the chip sleeps |
| P10, P11, P17 | The upper volume key, the lower one, and the power key, low while pressed |
| P12 | Resets the touch controller, the modem, and the camera while low |
| P13 | Switches the board off when pulsed |
| P14 | Powers the modem, Bluetooth, and the amplifier while high |
| P16 | The clock's interrupt |

When an input changes, the expander pulls GPIO2 low until the firmware reads the inputs.
It keeps its registers while the processor restarts.

## Detecting the board

Before it drives any other pin, the firmware looks for the expander and the clock on the I2C bus ([Other boards](building.md#other-boards)).

If it finds them, it puts the TPS65185 to sleep, so that the panel has no voltages.
A crash or the maker's firmware may have left that chip awake.
The firmware lowers VCOM_CTRL and PWRUP and, if WAKEUP was high, waits 50 ms before it lowers WAKEUP, as the maker's firmware does.
It tries each of the two changes up to five times, at most 10 ms apart (`hw/metalio4plus/panel_lines.h`).
Both changes also lower the motor's line, because a restart during a buzz leaves the motor running.

## The panel

A firmware built with `-DBN_METALIO4PLUS_PANEL=ON` switches on the panel's high voltages at every refresh (`hw/metalio4plus/panel.h`).
The book viewer refreshes the panel even when nobody is using the device: ten minutes after the last press, it shows the sleep screen ([Power](power.md#sleep-when-nobody-uses-the-device)).
**Flash this firmware only while the device's owner is watching:**

```
tools/idf --board metalio4plus -DBN_METALIO4PLUS_PANEL=ON build
```

Without that option, the firmware keeps the TPS65185 asleep, and the display fails to start (`hw/s3panel/absent_panel.h`).

The board uses the [shared driver for panels without a controller](panel-and-buttons.md#panels-driven-by-the-processor), whose [refresh task](architecture.md#sharing-work-between-tasks) sends the frames from core 1.

| GPIO | The panel's line |
|---|---|
| 8 to 15 | Data, D0 to D7 |
| 16, 4 | The source driver's clock (CKH) and start (STH) |
| 17 | The latch (LE) |
| 40, 35 | The gate driver's clock (CKV) and start (STV) |
| 18, 19 | Output enable (XOE) and MODE |
| 37 | The border, which the firmware holds low, as the maker's does |

The chip's LCD unit also requires a data-or-command line, which the panel does not have.
Because the processor has no free pin, the firmware puts this line on GPIO39, its UART output to the Bluetooth chip, and holds it high, as an idle UART would.

The firmware clocks the data at 20 MHz, with ten clocks that drive nothing after each row, as the maker's firmware does (`kE0470a14af`).
It drives each of the 684 rows for 40 us, so that a frame lasts about as long as on the T5.

In a refresh, the firmware:

1. releases the panel's pins, which a sleep may have left held, because a hold outlasts a restart;
2. raises WAKEUP, reads the TPS65185's revision until it is valid (for up to 50 ms, because the first answer is sometimes wrong), and sets VCOM;
3. raises PWRUP, enables every rail, waits until the power-good register reports every rail good, and raises VCOM_CTRL;
4. starts the bus, which drives the panel's lines, and raises XOE and MODE;
5. sends the frames;
6. lowers MODE and XOE, and waits 20 us, because XOE must fall at least 12 us before the rails, as the maker's code states;
7. releases the panel's lines, and reports the refresh finished;
8. lowers VCOM_CTRL and PWRUP, waits until the rails are down, and lowers WAKEUP, which puts the TPS65185 to sleep.

The shared driver handles [a power-down that fails](panel-and-buttons.md#panel-power-and-completion), [a bus that stalls](panel-and-buttons.md#row-timing-and-bus-failures), and [a crash during a refresh](panel-and-buttons.md#crashes-during-a-refresh).

The application does not wait for step 8, which takes about 180 ms, but the next refresh does.
The firmware lowers the rails even between quick page turns: in a trial that kept them up for a second after each refresh, the image became grainy.

The application waits about 0.9 s for a full refresh (measured).
It waits about 0.53 s for a half refresh and 0.26 s for a fast refresh, both calculated from measurements of refreshes with two more frames.

### The grays

The firmware makes a gray by driving a black pixel toward white, for one frame (dark gray) or two (light gray).
A trial firmware drove patches from black toward white for different numbers of frames.
This table gives each patch's brightness in photographs, as a share of the brightness of the white beside it:

| Frames toward white | Brightness |
|---|---|
| 0 (black) | 10 to 18% |
| 1 | 32 to 36% |
| 2 | 72 to 88% |
| 3 | 76 to 94% |
| 4 | 96% |

The figures are rough, because reflections lighten the darker patches.

### Measuring VCOM

Each panel needs its own [VCOM](t5.md#vcom), the panel's common voltage.
The firmware sets the maker's value, 1,200 mV below 0, unless you configure the build with another (`-DBN_METALIO4PLUS_VCOM_MV=1300`).

The TPS65185 can measure it, as on the T5 ([First light](t5.md#first-light)).
A firmware built with `-DBN_METALIO4PLUS_MEASURE_VCOM=ON` waits for a key before it starts the application.
A volume key starts the measurement, which switches on the panel's high voltages, and the power key skips it.
**Flash this firmware only while the device's owner is watching:**

```
tools/idf --board metalio4plus -B "$PWD/build/fw-metalio4plus-vcom" -DBN_METALIO4PLUS_PANEL=ON \
  -DBN_METALIO4PLUS_MEASURE_VCOM=ON build
```

The firmware brings up the rails with VCOM floating, and scans the panel for 45 seconds with frames that drive no pixel.
Meanwhile the TPS65185 measures the floating line once a second, and the firmware logs each reading.
At the end, the firmware logs the VCOM, or that VCOM did not settle.
VCOM has settled if the last three readings are within 10 mV of each other and between 500 and 3,000 mV below 0.
If a reading is missing or the bus fails, the firmware logs that the measurement failed.

Pass the result to your next build, because this firmware only logs it.
The firmware never stores it in the TPS65185, because that would be permanent.

## The keys and the touch panel

The four keys are on the right side, from top to bottom: Menu, the two volume keys, and the power key.
The [maker's pin map](https://github.com/CloudZao/Metalio-E-INK4-Plus#71-esp32-s31-gpio) calls the Menu key BOOT.
Three more keys, Home, Previous, and Next, are drawn on the glass below the page.

| Input | Button | On a page of a book |
|---|---|---|
| Menu (GPIO61) | Menu | Press to open the menu, or hold for 0.6 s to [switch the light](panel-and-buttons.md#front-light-shortcuts), if the device has one |
| The upper volume key, and Previous | Up | The previous page |
| The lower volume key, and Next | Down | The next page |
| The power key | Power | Hold to sleep |
| Home | Back | Back |

A timer reads the keys and the touch panel every 5 ms (`hw/metalio4plus/input.cpp`).
GPIO61 has no pull-up on the board and reads low within a second if it floats, so the firmware enables the chip's.

The touch controller reports positions in the page's reading orientation: x from 0 to 684 across the page, and y from 0 to 1216 down it.
It reports a finger on a drawn key as a point at y 1600: Home at x 100, Previous at x 200, and Next at x 300.
The firmware accepts a point up to 30 from these, across and down (`hw/metalio4plus/touch.h`).
Until a finger lifts, it acts only on the page or the key where it landed, even if it slides onto another.
The firmware ignores the glass [until it shows the first page](panel-and-buttons.md#touches-as-the-device-starts).

If the touch controller does not return its chip ID when the input starts, the timer tries again ten times a second until it does.
The input logs the first failure and the later success.
Both are usual after a sleep on the battery, because the wake resets the controller, which takes about 1.6 s to start.
The input ignores a finger that is on the glass when the controller first answers, until the finger lifts.

## The front light

Metalio sells the E-Ink 4 Plus with and without a front light, and the firmware has no known way to tell the two apart.
The LED drivers are not on a bus, and their pins measured the same on one device of each kind.
For a device without a light, build in a separate directory, because a build directory keeps its options:

```
tools/idf --board metalio4plus -B "$PWD/build/fw-metalio4plus-no-light" -DBN_METALIO4PLUS_LIGHT=OFF \
  -DBN_METALIO4PLUS_PANEL=ON -DBN_BOOK_VIEWER=ON build
```

That firmware offers no light in its menu, and holds the pins of both LED drivers low.
The Menu key then opens the menu however long the reader holds it.

The light has two colors, each with a YX6016N LED driver whose enable pin the chip dims with a PWM: GPIO6 for cool, and GPIO7 for warm (`hw/metalio4plus/light.h`).
The PWM runs at 19.5 kHz, above what most people hear, with 2,048 steps in a period.
Its clock is the 40 MHz crystal, which can stay on in light sleep.

**Never drive either color for more than a tenth of the period.**
The maker's firmware has this limit but gives no reason for it, and this project does not know the LED drivers' current.
The light's full current (`core::kLightWhole`) is therefore a duty of 204 steps.

The firmware mixes the colors by warmth as the maker's does (`hw/light_mix.h`), so the light is twice as bright at half warmth as at either end.
At a given warmth, positions 1 to 8 of the brightness slider give the same light, because each duty is then at most one step.

The light starts off, until the application restores the reader's [setting](book-menu.md#the-light).
When the device goes to sleep, the [power port](#power) stops the PWM and holds both pins low until the firmware next starts the light.

## The vibration motor

The motor buzzes once when a finger lands on the page or on a drawn key, unless the reader switches [vibration](book-menu.md#the-vibration) off.

The input's timer starts the buzz, and ends it after `kTouchBuzzUs`, at the next reading (`hw/motor_pulse.h`).

A motor that stays on drains the battery.
If a write to the expander fails, the timer therefore tries to stop the motor at each reading until it succeeds.
A buzz ends when the device goes to sleep, and the firmware cannot start one while the board is [parked](#sleep).

## The card

The card slot is wired for the S31's SDMMC host: CLK on GPIO24, CMD on GPIO25, and D0 to D3 on GPIO20 to GPIO23.
The firmware instead drives the card in SPI mode, as on every board ([Storage](storage.md)): CLK is the clock, CMD carries data to the card, D0 carries data from it, and D3 selects it (`hw/metalio4plus/card_bus.cpp`).
The board may have no pull-ups, so the firmware enables the chip's on D0, D1, and D2.

## Power

The power port (`hw/metalio4plus/power.cpp`) is the board's `core::Power`.
It reads the BQ27220 gauge and the CX25601N charger.
The gauge has TI's default capacity of 3,000 mAh, and not the battery's 2,000 mAh, so its remaining charge and percentage are wrong.
The application therefore [counts the charge itself](power.md#how-much-charge-is-left), with an [estimated model of the battery](battery-calibration.md).

### The charger

At each start, the port sets up the charger as the maker's firmware does, and enables charging.
It turns off the detection of adapters on D+ and D-, which would limit the charging current to 500 mA on a computer's port.
It also turns off the I2C watchdog, which would reset the charger's registers.
The maker's firmware also sets a charging voltage of 4.4 V and a current of 500 mA.
This port leaves both alone, so the charger uses the last values that it received, or its defaults after a reset.

Four times a second, a timer reads bit 7 of the charger's register 0x1F, which is 1 while no USB power is present.
If the charger does not answer, the port keeps the last known state.
Before the device goes to sleep by itself or switches off, the port reads the charger again, and the device stays on unless the charger reports that no USB power is present.

The charger has no state that means only "done".
The port reports that the charge is done if all of these are true:

- USB power is present.
- The charger has reported for 10 s that it does not charge.
- The battery is at most 200 mV below the voltage to which the charger charges it (registers 0x04 and 0x05).

Nobody has yet watched a charge to its end on a device.

### The USB socket

GPIO36 connects the USB socket to one of the chip's two USB units: high for the USB-Serial-JTAG unit (the console and flashing), and low for the high-speed unit, which this firmware does not use.

While no USB power is present, GPIO36 must be low.
If GPIO36 is high, the board leaves a voltage on the socket's VBUS, and a computer's USB-C port supplies power only to a device whose VBUS starts at zero.
With GPIO36 high, a Mac did not attach or power the board after a replug until the board restarted.

The timer that reads the charger therefore switches GPIO36 and the USB-Serial-JTAG unit's pad when USB power arrives or goes away (`ConnectMetalio4PlusUsb()`).

### Sleep

The device goes to sleep when the reader holds the power key, or [after ten minutes without a press](power.md#sleep-when-nobody-uses-the-device).
It wakes by restarting, when someone holds the power key for 0.6 s.

The port first turns the front light off, and stops the two timers that use the I2C bus.
A transfer that the chip's sleep cuts short could leave a part holding the bus.

**On the battery**, the port *parks* the board (below) to lower its current, and puts the chip into light sleep until an input of the expander changes.
It then reads the keys immediately, and puts the chip back to sleep unless the power key is down and stays down for 0.6 s.
So a volume key or a bump of the power key does not wake the device.
The port does not use deep sleep, from which the chip would take about half a second to reach the firmware's first code (calculated), too late to see a short press.

**On USB power**, the chip stays awake, so that a computer can reach the console and flash the device, and the port checks the power key and the charger every 20 ms.
It also stays awake if the charger does not answer, but only for a second, so that a faulty charger cannot drain the battery (`hw/metalio4plus/light_sleep_gate.h`).

To park the board (`ParkMetalio4PlusForSleep()`), the port:

- lowers the TPS65185's lines (P00 to P02) first, even if another step fails.
  If the last refresh failed to lower them, the panel would otherwise keep its voltages through the sleep.
  The port tries again at each wake until the expander accepts the change;
- makes P03 to P06, P13, P14, and P16 outputs at low.
  The board pulls each of these lines down, so as an input each draws about 30 µA through the expander's own pull-up.
  The maker's firmware leaves P05 and P14 high.
  Under this firmware, they stay high, except while the device sleeps, until the board loses all power;
- puts the touch controller into hibernation, where it draws 55 µA instead of 4.3 mA (its datasheet).
  If the controller does not return its chip ID, the port first resets it, and waits for up to 2.5 s;
- holds the panel's pins and the card's lines low, so that they do not power a part through its inputs.
  GPIO39, for example, leads to the Bluetooth chip, which has no power while P14 is low.

In a sleep of 15.5 hours, a parked device drew about 1.4 mA, at which a full battery lasts about two months.
A device that was not parked drew about 17 mA.

Before the restart, the port restores the expander's lines, except the TPS65185's and the motor's, which stay low.
It also resets the touch controller, because only a reset ends the hibernation, and does not wait for the controller to start (`hw/metalio4plus/touch_sleep.h`).
The panel's pins and the card's lines stay held until the firmware starts the panel's power and the card's bus.

The port records each sleep in memory that a restart keeps, for the [startup report](#the-startup-report).
The report estimates the current from the charge that the gauge counted, in whole mAh, so the estimate is useful only after hours of sleep.
USB power does not wake the chip.
If someone plugs in a cable and removes it within one light sleep, the port does not notice, and the estimate is too low.

### Switching off

The port switches the board off with pulses on P13, as the maker's firmware does: high for 100 ms and low for 100 ms, up to 15 times (`PulseMetalio4PlusOff()`).
The power key then starts the device.
Nobody has tried this on a device yet; [Measuring a battery](power.md#measuring-a-battery) describes a quick way to do it.
The application switches the device off [when the battery is low](power.md#switching-off-when-the-battery-is-low), and puts it to sleep if it stays on.

## Light sleep while reading

On the battery, the chip sleeps lightly between turns of the loop while the book viewer waits for a press or a touch ([Light sleep while reading](power.md#light-sleep-while-reading)).
No E-Ink 4 Plus has slept this way yet.
The rest of the board keeps its power, so expect at least the 17 mA that an unparked board drew in [the device's sleep](#sleep).
While the chip is awake, its clock stays at 320 MHz, because nobody has tried a lower clock on this board.

The loop wakes the chip every 30 ms, and the input then reads the keys and the touch panel once.
A press can therefore wait up to 30 ms longer than on an awake device, and a touch shorter than 30 ms can go unnoticed.
A finger on the glass, a key that is down or changing, a buzz, and a panel with its voltages up keep the chip awake.
The device notices a USB cable within about 0.3 s, and then stays awake.

The front light can stay on, because its PWM continues during the sleep (`hw/esp32/light_pwm.h`).
For this, ESP-IDF keeps the crystal on, which costs power, so the firmware stops the PWM's timer while the light is off.

ESP-IDF switches the chip's pins off during light sleep, except these, which the firmware keeps on:

- the I2C bus (GPIO0 and GPIO1);
- the card's select, clock, and command lines (GPIO23 to GPIO25);
- the front light's enables (GPIO6 and GPIO7);
- the panel's XOE, MODE, and border (GPIO18, GPIO19, and GPIO37);
- the switch of the USB socket (GPIO36).

For the Menu key (GPIO61) and the card's D0 to D2 (GPIO20 to GPIO22), the firmware keeps only the pull-ups on.
The firmware lets ESP-IDF switch the inputs of these pins off, because an active input can restart the chip as it wakes.

## What the firmware does not drive

- The card's SDMMC mode, with four data lines.
- The motion sensor, except to read its ID.
- The camera, the microphone, the speaker, Bluetooth, and the modem.

Nobody has yet tried a [crash report](diagnostics.md#crash-reports) on this board.

## The startup report

At start, the firmware logs on the console what it found on the board (`SayMetalio4PlusBoard()`).
The report changes no setting, except that it switches off [the clock's unused output, alarm, and timer](wall-clock.md#the-pcf8563).

```
Biblionaut 0.1.0-dev+6e023951 (metalio4plus)
Metalio 4 Plus: devices answer on I2C at 0x19 0x20 0x38 0x51 0x55 0x6B
Metalio 4 Plus: expander at 0x20, as found: inputs 80 A7, outputs 00 A7, polarity 00 00, configuration F0 FF
...
Metalio 4 Plus: panel power: WAKEUP low, PWRUP low, VCOM_CTRL low; PWR_GOOD reads high, and the TPS65185 sleeps
...
Metalio 4 Plus: battery: 4350 mV, 532 mA, 2651 of 2872 mAh (93 percent)
Metalio 4 Plus: charger: part 02, status 10: input none; charging at constant voltage; set up as the maker's firmware sets it up
...
```

"As found" gives the expander's registers before the firmware put the TPS65185 to sleep.
After a sleep on the battery, the touch controller is still starting, and the report shows no FT6336U.
If the firmware offers no front light, the report gives the reason.

After the battery's line, the report describes the last sleep, if the board has had power since:

```
Metalio 4 Plus: the last sleep, which ended 1 starts ago, lasted 55696 s, in which the chip woke 1 times; the battery went from 1970 to 1949 mAh, about 1357 uA
...
```

Three more lines report:

- the expander's inputs that had changed at the wakes;
- how many light sleeps the port tried, how many failed, and what woke the chip from the last (bit 3 is the expander's interrupt line);
- what the park did, if the port parked the board.

A firmware that drives the panel logs one more line after its first refresh, when the voltages are down:

```
Metalio 4 Plus: panel power: TPS65185 revision 65, VCOM 1200 mV below 0
```

The [diagnostic stream](diagnostics.md) carries this line, and any failure of the panel's power.

## Tests

The tests are `tests/unit/hw/metalio4plus_*_test.cpp`, `light_sleep_gate_test.cpp`, and `vcom_readings_test.cpp` in the same folder.
