# The Metalio E-Ink 4 Plus

Metalio's E-Ink 4 Plus is a reader with a 1216 by 684 panel, an ESP32-S31 (two RISC-V cores, with 16 MB of PSRAM in the chip) with 16 MB of flash, a battery, a card slot, a touch panel, and four side keys.
The processor generates each frame for the E0470A14-AF panel, which has no built-in controller.
A TPS65185 supplies the panel's voltages.
The firmware is built for it as a separate board, `tools/idf --board metalio4plus` ([Other boards](building.md#other-boards)), for its own chip, and its code is in `hw/metalio4plus`.

The firmware drives the panel (in a build with `-DBN_METALIO4PLUS_PANEL=ON`, [The panel](#the-panel)), the keys and the touch panel, the vibration motor, [the front light](#the-front-light) of a device that has one, the card, the battery as its gauge measures it, the diagnostic stream, crash reports, and the fonts partition.
Nobody has yet tried a crash report on the device ([Crash reports](diagnostics.md#crash-reports)).
In a build without that option, drawing code finds a panel that fails to start.
The pins and parts in this document are those of the maker's own firmware for the board's hardware version 1.4 (`THIRD_PARTY.md`), except where the board was measured to differ; the maker publishes no schematic.

## The chip

The ESP32-S31 is not the ESP32-S3: its cores are RISC-V, and the firmware is built with the S31's own settings (`app/firmware/sdkconfig.defaults.esp32s31`).
Both cores run at 320 MHz, and the PSRAM runs on eight lines at 200 MHz, as the maker runs it.
The flash runs on two lines at 80 MHz, as the maker builds its own firmware.
The S31's ROM has no flash driver, so this build uses ESP-IDF's, where the C3's and the S3's use their ROM's.
Its bootloader goes at 0x2000 in flash, not at 0x0, and `tools/idf flash` writes it there.

## The board's parts

On I2C (GPIO 0 for data, 1 for the clock):

| Address | Part | What the firmware does with it |
|---|---|---|
| 0x20 | TCA9555 expander | Detects the board by it; controls the TPS65185, buzzes the motor, and reads the keys through it |
| 0x51 | PCF8563 clock | Detects the board by it. Keeps the date and the time ([The clock](wall-clock.md)) |
| 0x68 | TPS65185 | Brings the panel's voltages up and down at each refresh; answers only while it is awake |
| 0x38 | FT6336U touch controller | Reads it every 5 ms for touch ([The keys and the touch panel](#the-keys-and-the-touch-panel)) |
| 0x55 | BQ27220 battery gauge | Reads the battery through it ([Power](#power)) |
| 0x6B | CX25601N charger | Sets it up as the maker's firmware does, reads whether USB power is present, and reads its part and status for the startup report ([Power](#power)) |
| 0x19 | SC7A20H motion sensor | Reads its WHO_AM_I register once, for the startup report |

The expander's port 0 controls the TPS65185: VCOM_CTRL on P00, PWRUP on P01, and WAKEUP on P02, and the TPS65185's PWR_GOOD comes back on P07.
Its other lines on port 0 drive the vibration motor (P03), the amplifier (P04), the camera's and the screen's power (P05), and the audio's route (P06).
Port 1 reads the volume keys (P10 and P11) and the power key (P17), resets the touch controller and the modem together (P12), switches the power of the modem, Bluetooth, and the amplifier (P14), and sends the pulses that switch the board off (P13).
The expander keeps its registers while the processor restarts.
Its driver is the one that the E-Ink 4 uses (`hw/parts/tca9555.h`).

## Detecting the board and keeping the panel's power off

Before the firmware drives anything, it checks that it is running in an E-Ink 4 Plus (`kMetalio4PlusBoard.Found()`, `hw/metalio4plus/board.h`).
It looks twice, 2 ms apart, for the expander and the clock on GPIO 0 and 1: the expander's configuration must be readable, and the clock's seconds must be a valid BCD number.
After a look that fails, it frees the bus and [looks again](building.md#other-boards), up to three times.

When it finds the board, the firmware puts the TPS65185 to sleep, so that the panel has no voltages to move its pixels.
It lowers VCOM_CTRL and PWRUP and, if WAKEUP was high, waits 50 ms and lowers WAKEUP, as the maker's firmware does.
The second change also lowers the other two lines again, and the firmware tries each change up to five times, at most 10 ms apart (`hw/metalio4plus/panel_lines.h`).
If the expander accepts none, the firmware logs it.
It lowers the vibration motor's line (P03) with both changes, so either can stop the motor.
It changes no other line of the expander.
The expander may hold whatever the maker's firmware, or a crash, left in it: the TPS65185 may still be awake when the firmware starts, and a restart in the middle of a buzz would leave the motor running.
While the TPS65185 sleeps, it leaves PWR_GOOD open, and the line reads high, as on the T5.

## The keys and the touch panel

The uppermost button on the right side, above the volume rocker, is Menu.
The [maker's pin map](https://github.com/CloudZao/Metalio-E-INK4-Plus#71-esp32-s31-gpio) calls it BOOT (GPIO61).
The power button sits below the rocker.
The firmware reads the side buttons separately from the three touch keys below the page (`hw/metalio4plus/input.cpp`).

| Input | Button | On a page of a book |
|---|---|---|
| The top right key (GPIO61) | Menu | Click to open the menu, or hold for 0.6 s to toggle [the light](#the-front-light) on a device that has one |
| The upper volume key | Up | The previous page |
| The lower volume key | Down | The next page |
| The power key | Power | Hold to sleep |
| Previous, drawn below the page | Up | The previous page |
| Next, drawn below the page | Down | The next page |
| Home, drawn below the page | Back | Back |

The Metalio reports a finger's position, moves, and lift on the page just as the T5 and PaperS3 do (`hw/metalio4plus/touch.h`, `hw::TouchTrail`).
`hw/parts/point_touch.h` reads the controller's report, and `hw/drawn_key_touch.h` tells the page from the keys drawn below it; the [E-Ink 4](metalio4.md#the-keys-and-the-touch-panel) uses both.
Tap the left third for the previous page and anywhere else, including the middle, for the next page.
Swipe down from the top edge to open the [book menu](book-viewer.md), then tap an item or Back, or drag a slider.
A finger that lands on a key drawn below the page holds that key until it lifts.
Sliding between the page and the keys cannot start another action.

The firmware enables the chip's pull-up on GPIO61 because the board has none and the pin otherwise floats low within a second.
The input timer waits for two matching readings and ignores a button held through startup (`hw/debounced_menu_key.h`).
The Menu button and the T5 face button use the same [tap and hold timing](panel-and-buttons.md#front-light-shortcuts).

The volume keys and the power key each read low on the expander while they are pressed.
A timer reads them every 5 ms, with the touch panel.

The touch panel reports in the page's reading orientation, with the keys drawn on the glass below the page: x runs across the page to 684 and y down it to 1216, so the firmware neither swaps nor flips its axes.
On an E-Ink 4 Plus, touches near the four corners, a finger's width in, read (158, 168) at the top left, (541, 165) at the top right, (501, 1054) at the bottom right, and (132, 1055) at the bottom left.
If the touch controller does not return its chip ID as the input starts, the timer looks for it up to ten times a second until it does (`hw/look_again.h`).
So a controller that is slow to start leaves the device without touch only until it answers.
The input logs that the controller is missing, and later that it answers.
Both lines are usual after a sleep on the battery, because the wake has just reset the controller ([Power](#power)).
The input cannot tell what is on the glass before the controller answers, so it also ignores a finger that is there when the controller first answers, until that finger lifts.
The keys drawn below the page come as points far below it, at y 1600: Home at x 100, Previous at 200, and Next at 300, and the firmware takes a point within 30 of one as that key.
A finger counts as lifted once the readings have shown none for 30 ms, or once the controller has not answered for 100 ms (`hw/touch_contact.h`).
The input ignores the page and the drawn keys, and buzzes nothing, until the first page is shown ([Touches as the device starts](panel-and-buttons.md#touches-as-the-device-starts)).

## The vibration motor

A finger landing anywhere on the page or on a key drawn below it buzzes the vibration motor once.
Moving or lifting the finger and pressing a case key do not buzz it.
The motor runs while the expander's P03 is high.
The maker's firmware drives it with pulses at 50 Hz, for 35, 50, or 70 ms, and on for 14, 18, or 20 ms of every 20: at its weakest setting, its default, it is on for 28 ms in all.
The expander has no pulses of its own to give, so this firmware raises P03 for those 28 ms at once (`kTouchBuzzUs`, `hw/metalio4plus/input.cpp`).
The timer that reads the touch panel every 5 ms raises the line at the reading that first sees the finger, before a drawn key's press is debounced, and lowers it at the first reading after the 28 ms, so a buzz lasts 28 to 33 ms (`hw::MotorPulse`, `hw/motor_pulse.h`).
Before starting the timer, the input lowers P03 again in case both writes at board detection failed.
If this write or a later attempt to start or stop the motor fails, the timer tries to lower P03 at each reading until it succeeds, even with vibration turned off.

The book viewer's menu has Vibration, which turns the buzz on or off ([The vibration](book-menu.md#the-vibration)); it is on until the reader turns it off.
The menu runs in the loop, and the buzz in the timer's task, so the switch between them is an atomic: a buzz under way when the reader turns it off ends at its usual time.
The motor's line shares port 0 with the TPS65185's lines, which the panel's task changes, and with the lines that a sleep parks ([Power](#power)).
Each change to a port reads the port and writes it back with its own lines changed, so each holds one FreeRTOS mutex from its read to its write, and no task's change undoes another's.
The application turns the buzz off when it accepts a request to sleep.
The port's sleep then stops the timer and lowers P03, on USB power as well ([Power](#power)), so no buzz runs on into the sleep.
On battery power, parking the board also lowers P03, and the board code refuses to raise it until the port restores the lines, with P03 low.

## The front light

Metalio sells the E-Ink 4 Plus with a front light and without one, and the firmware cannot tell which it runs on.
For a device without a light, build the firmware with `-DBN_METALIO4PLUS_LIGHT=OFF`, in a directory of its own, because a build directory keeps its options:

```
tools/idf --board metalio4plus -B "$PWD/build/fw-metalio4plus-no-light" -DBN_METALIO4PLUS_LIGHT=OFF \
  -DBN_METALIO4PLUS_PANEL=ON -DBN_BOOK_VIEWER=ON build
```

In that firmware, the menu has no Light and no Turn light on, and Menu opens the menu however long it is held.
The firmware holds the pins of both LED drivers low, and the [startup report](#the-startup-report) has a line for the missing light.

No difference between the two that the firmware could read is known.
The LED drivers are on no bus, and the maker's firmware treats every E-Ink 4 Plus as having a light.
The drivers' pins measured the same on one device of each kind: a pin driven high and released fell within 2.2 µs on both, so something on both boards pulls it low, where GPIO61, which has no pull on the board, was still high after 200 µs.

The front light has two colors, cool and warm, and each has its own YX6016N LED driver, whose enable pin the chip dims with a PWM: GPIO 6 for the cool color, and GPIO 7 for the warm one (`hw/metalio4plus/light.h`).
The firmware drives both pins from the chip's LED PWM unit at 19.5 kHz, a rate above what most ears hear, with a period of 2,048 steps.
The maker's firmware uses 20 kHz and as many steps, from an 80 MHz clock that stops while the chip sleeps.
This firmware uses the 40 MHz crystal, which can stay on ([Light sleep while reading](#light-sleep-while-reading)), and 19.5 kHz is the highest rate at which the crystal gives that many steps.
The maker's firmware never gives either color more than a tenth of the period, and this firmware keeps that limit: the light's full current (`core::kLightWhole`) is a duty of 204 steps.
The maker does not say why it sets the limit, and without a schematic the drivers' current is not known, so this firmware never drives the light harder than the maker's does.

The light's warmth mixes the two colors as the maker's firmware mixes them (`hw/light_mix.h`).
At half warmth, both colors light at the level set.
Toward all warm the cool color dims, to nothing at the end, and toward all cool the warm one does.
So at one level the light is brightest at half warmth, where it is twice as bright as at either end.
Each color's duty is its share of the level's 204 steps, rounded to the nearest step, and at least one step at any level above 0: the slider's dimmest position lights each color for one step in 2,048.
At a fixed warmth, brightness positions 1 through 8 all give the same output on this device.
At position 9, at least one color rises to two steps.

The light starts off at half warmth.
`DeviceSettings` restores the [light](book-menu.md#the-light) and leaves it off if the reader switched it off.
The menu's Light page has a slider for the light's brightness and another for its warmth.
To switch the light off or restore the last nonzero brightness, [hold Menu for 0.6 s](panel-and-buttons.md#front-light-shortcuts) or choose Turn light off or Turn light on in the top list.
Only the loop sets the light, and the port's sleep turns it off in the same task, but each change holds a FreeRTOS mutex all the same (`hw::LightLevel`, `hw/light_level.h`).
The light stays on while the chip sleeps lightly between turns.
As the device goes to sleep, the port turns the light off, stops its PWM, and holds both pins low, on USB power as well ([Power](#power)).
The hold keeps each driver's enable at a known level meanwhile.
The hold outlasts the restart that wakes the device, and the light releases it as it starts.

## Light sleep while reading

On its battery, the chip sleeps lightly between turns of the loop while the book viewer waits for a press or a touch ([Light sleep while reading](power.md#light-sleep-while-reading)).
Its clock stays at 320 MHz while it is awake, and the port refuses a lowered clock, which nobody has tried on this board.
This has been built, and its power port and its light tested on the desktop; no E-Ink 4 Plus has slept this way yet, and nobody has measured what it saves.
The rest of the board keeps its power meanwhile, the modem's, Bluetooth's, and the camera's included.
In the device's own sleep, a board powered like that drew about 17 mA ([Power](#power)), so a device that shows a page will not draw less.

The front light goes on while the chip sleeps, because its PWM does (`hw/esp32/light_pwm.h`).
The chip's LED PWM unit makes the PWM from the 40 MHz crystal, which ESP-IDF then leaves on in every light sleep.
That costs power, which nobody has measured, so the firmware gives up the PWM's timer, and with it the crystal, whenever the light is off.
ESP-IDF's guide names only the chip's slower internal oscillator as a clock for a PWM that goes on in light sleep, but its driver keeps the crystal on too, and its own test of such a PWM runs with both.
When the light is switched off, the firmware waits 0.1 ms, two of the PWM's periods, before it stops the timer: the PWM goes low as its next period begins, and a timer that stopped before that could leave the light on.
If a change to either color fails, the PWM runs until the light has been switched off without a failure.
The two pins are among those that this chip holds as they are while it sleeps with their power domain off, so the firmware also keeps that domain on while the light is on.

The chip wakes every 30 ms, and the input then reads the side keys, BOOT, and the touch panel once.
So a tap or a press can wait up to 30 ms longer than on a device that is awake.
The touch controller reports only the fingers on the glass at that moment, so a touch shorter than 30 ms can go unseen.
A finger on the glass, a key that is down or changing, and a buzz keep the chip awake, so the readings after them come every 5 ms, and a buzz ends on time.

While the chip sleeps, ESP-IDF switches its pins off, apart from those that the firmware keeps as they are:

- GPIO0 and GPIO1, the I2C bus.
- GPIO23, GPIO24, and GPIO25, the card's select, clock, and command lines.
- GPIO6 and GPIO7, the front light's enables, which the PWM drives, and which are low while the light is off.
- GPIO18, GPIO19, and GPIO37, the panel's XOE, MODE, and border, which stay low.
- GPIO36, the USB socket's switch, which stays low on the battery so that a computer can attach the board later ([Power](#power)).

An input left on can restart the chip as it wakes, so the firmware switches BOOT (GPIO61) and the card's D0 to D2 (GPIO20 to GPIO22) off like the other pins, but keeps their pull-ups on.

None of the processor's pins switches the panel's voltages.
The expander holds the lines that do, and it keeps its outputs while the processor sleeps.
The panel's driver keeps the chip awake from before it wakes the TPS65185 until the voltages are down (`hw/s3panel/panel_controller.h`), also while it tries again to bring them down.

The timer that asks the charger about USB power does not wake the chip either, and runs once each time the chip wakes, if it is due.
So the device notices a cable within about 0.3 s, and then stays awake for as long as USB power is present.

When the device goes to sleep, the port switches this light sleep off before it does anything else, and then puts the chip to sleep itself ([Power](#power)).

Power management adds a few steps to each interrupt, also to the one that ends each row of a refresh.
On a PaperS3, whose panel has the same driver, that made a fast refresh about 3 ms longer; it has not been measured on an E-Ink 4 Plus.

## The card

The card's slot is wired for the S31's SDMMC host, with four data lines: CLK on GPIO24, CMD on 25, and D0 to D3 on 20 to 23.
The firmware drives the card in SPI mode on the same wires, as it drives every board's card ([Storage](storage.md)): CLK is the clock, CMD carries data to the card, D0 carries data from it, and D3 selects it (`hw/metalio4plus/card_bus.cpp`).
SPI mode does not use D1 and D2.
These pins are ordinary GPIOs until ESP-IDF's SDMMC driver gives them to that host, which this firmware never asks it to do.

The maker's firmware turns on the chip's pull-ups on all six lines, so the board may have none of its own.
The firmware turns them on for D0, which the card drives only while it is selected, and for D1 and D2.
Before it starts the bus, it releases any hold on the six pins, because the maker's firmware holds them low while it sleeps.

## Power

The power port reads the battery through the BQ27220 (`hw/metalio4plus/power.cpp`, `hw/parts/bq27220.h`).
It can retry the gauge without setting up the charger or starting its timer a second time ([Power](power.md)).
The startup report marks a failed voltage reading or a failed reading of current and charge as unavailable.
The gauge holds TI's default capacity of 3,000 mAh, not that of the board's 2,000 mAh battery, so its remaining charge and percentage are not the battery's.

When the firmware starts, before the startup report, the port sets the CX25601N up as the maker's firmware does at every start, in the same order (`hw/metalio4plus/power.cpp`).
It turns off the charger's detection of the adapter on D+ and D-, which would limit the charging current to 500 mA on a computer's port.
It takes the input out of high impedance, and turns off the charger's I2C watchdog, which would otherwise return every register to its default.
It writes three private registers after the charger's unlock sequence, sets five more fields whose meaning is not documented, and enables charging.
It does not set the charging voltage and currents, where the maker's firmware sets 4.4 V and 500 mA, so the charger uses the last ones it was given, or its own defaults after a reset.
The model of the battery is for a charge to 4.4 V ([Calibrating the battery gauges](battery-calibration.md#2-the-end-of-a-charge)).

The port reads whether USB power is present from bit 7 of the charger's register 0x1F, which the charger sets while no USB power reaches it.
On the device the register reads 0x80 on the battery and 0x00 on a computer's port; the maker's driver does not read it.
The input bits of the status register (0x1E, bits 0 to 2), which the maker's firmware reads, are no sign of USB power once D+ and D- detection is off: they read "none" while the charger charges from a computer's port.
A timer asks the charger four times a second.
If the input flags cannot be read, the port keeps the last known USB state.
A failed read of the input flags or the charging status restarts the ten seconds of idle readings needed to report a full charge.
When the [inactivity timer](power.md#sleep-when-nobody-uses-the-device) expires, the port reads the input flags again and allows automatic sleep only if the charger reports no USB power.

GPIO36 drives an analog switch between the USB socket and the S31's two USB units.
High connects the socket to the USB-Serial-JTAG unit, through which the console and flashing pass, and low connects it to the high-speed unit, which the maker's firmware uses to offer the card to a computer as a disk.
While GPIO36 is high and no USB power reaches the board, the board leaves a voltage on the socket's VBUS.
A computer's USB-C port supplies power only to a device whose VBUS starts at zero.
So after an unplug, a Mac's port neither attached the board nor powered it when the cable was plugged in again, and the board ran on its battery until it restarted; a charger with a USB-A socket, which supplies power without that check, charged it.
The timer therefore drives GPIO36 low and turns off the USB-Serial-JTAG unit's pad while no USB power is present, and drives GPIO36 high and turns the pad on when power comes (`ConnectMetalio4PlusUsb()`, `hw/metalio4plus/board.h`).
On the device, turning off the pad alone let no computer attach in 45 seconds, and driving GPIO36 low as well let a Mac attach within a second.
Whether driving GPIO36 low alone would do has not been tried.
With the timer, a Mac attached the board as soon as the cable went back in, and found its console a second later.

ESP-IDF's driver for the USB-Serial-JTAG unit then sent nothing more: it moves the next part of its buffer into the unit only when the host has collected the last part, and after the replug that did not happen.
So when a host connects after USB power returns, the timer writes one line straight into the unit, as the ROM writes, and the host's collecting it sets the driver going again.
On the device, the firmware's output then resumed, with the lines that the driver had buffered while the cable was out, and only the line in flight at the unplug was lost.

Holding Power puts the device to sleep ([The panel and the buttons](panel-and-buttons.md)), and so does the application by itself when nobody uses the device ([Power](power.md#sleep-when-nobody-uses-the-device)): once the panel is asleep, the port's `Sleep()` waits for the power button and then restarts the chip, so the device wakes with a fresh start.
It first keeps the chip from sleeping by itself between turns, as it may while the reader reads, and turns the front light off ([The front light](#the-front-light)).
Then it stops the timer that reads the keys and the touch panel, and the timer that asks the charger, and waits until neither uses the I2C bus.
A timer still running would use the bus while the port parks the board and as the chip goes to sleep, where a transfer cut short could leave a part holding the bus.
From then on, the port asks the charger itself, before each light sleep and every 20 ms while it waits awake, so the USB socket still follows USB power.

On its battery, the port sleeps lightly meanwhile, as the maker's firmware does for standby.
Before the first light sleep, the port parks the board (`ParkMetalio4PlusForSleep()`, `hw/metalio4plus/board.h`):

- it lowers the TPS65185's three lines (P00 to P02), first and whatever else fails;
- it makes the expander's P03 to P06, P13, P14, and P16 outputs at low;
- it puts the touch controller into hibernation, resetting it first (P12) and waiting for it if it does not return its chip ID;
- it holds the panel's pins and the card's six lines low.

Then it puts the chip into light sleep until the expander's interrupt line (GPIO2) falls, as it does whenever one of the expander's inputs changes.

The TPS65185's lines are already low unless the power-down after the last refresh failed ([The panel](#the-panel)); while they are high, the panel has its voltages, which must not last through a sleep of days.
The port tries up to five times to lower them, and tries again each time the chip wakes, until the expander accepts it.

Each of those expander lines reads low while it is an input, so the board pulls it down, and the expander's own 100 kΩ pull-up on it draws about 30 µA (the TCA9555's datasheet, figure 23).
As an output at low, a line draws nothing through its pull-up.
Two of the lines switch power, both active high: P05 the camera's and the screen's, and P14 the modem's, Bluetooth's, and the amplifier's.
While they are inputs, the board's pull-downs keep both off, as on the device after its battery and USB power have both been cut, which leaves every line of the expander an input.
The maker's firmware drives both high, and they stay high under this firmware, except while the device sleeps, until both power sources are cut.
P13 carries the pulses that switch the board off, and the park holds it low, as the maker's firmware does while it sends none.
The touch controller draws 4.3 mA while it scans and 55 µA in hibernation (its datasheet).
On the device, it stopped answering within 0.12 s of the command to hibernate.
One of the panel's pins, GPIO39 ([The panel](#the-panel)), is the UART input of the Bluetooth chip, which has no power while P14 is low, and held high it could power that chip through its input's protection.
The maker's firmware likewise holds the panel's pins low while it sleeps.
As the chip wakes, the port reads the keys at once, while the key that woke it is still down, and sleeps again unless the power button is down: a volume key, or a key released, does not wake the device.
The power button must then stay down for 0.6 s, as long as any button takes to count as held, or the port sleeps again, so that a bump of the button, in a bag or as the device is held, does not wake the device; on USB power, the same hold restarts the chip.
Light sleep, which wakes in milliseconds, makes that possible: after a deep sleep, the chip would take about half a second to reach the firmware's first code (calculated from a start's console log), by which time a short press is over.
On USB power, the chip stays awake, so that a computer can still reach the console and flash it, and the port looks at the power button every 20 ms.
A charger that does not answer says nothing about USB power, so the port then stays awake too, and asks again every 20 ms.
Only once the charger has not answered for a second does the port let the chip sleep (`hw/metalio4plus/light_sleep_gate.h`), so that a charger that has stopped answering does not keep the device awake until its battery is empty.

Before it restarts, the port puts the expander's lines back as the park found them, except the motor's and the TPS65185's, which it leaves low, and resets the touch controller again, since only a reset wakes it from hibernation (`hw/metalio4plus/touch_sleep.h`).
A reset holds P12 low for 10 to 20 ms, where the controller's datasheet asks for at least 5 ms.
On the device, the controller acknowledged its address at once after a reset, but returned its chip ID only 1.58 s after it.
The port does not wait for that: the chip restarts at once, and nothing in the start resets the controller again.
The input finds the controller within 0.1 s of its first answer ([The keys and the touch panel](#the-keys-and-the-touch-panel)), so within about 1.7 s of the restart, and until the first page is shown it ignores the glass anyway.
The chip's own start and the first page's full refresh take more than 1.4 s of that time by themselves, before the card and the book are opened, so touch should work from the moment the page is shown (calculated, not timed on the device).
Only the park waits for the controller, for up to 2.5 s, where it had to reset the controller before the hibernation.
The panel's pins and the card's lines stay held until the panel's power and the card bus start again.
The port also records what the sleep cost, in memory that a restart keeps, and the startup report logs it ([The startup report](#the-startup-report)): how long the device slept, how many times the chip woke, and the battery's remaining charge before and after, from which it estimates the current.
The gauge counts the charge in whole milliampere-hours, so the estimate means something only after hours of sleep.
If either reading fails, the report marks the change in charge as unavailable and omits the estimate.
The firmware ignores sleep records from older versions that did not record whether both reads succeeded.
The port records the sleep as partly on USB power if it saw USB power while it waited awake, or finds it present as the chip wakes.
USB power that arrives during a light sleep changes none of the expander's inputs, so the chip sleeps on until a key wakes it.
A cable plugged in and pulled out again within one light sleep goes unseen, and the charge it brought makes the estimate too low.
The record also counts the light sleeps the port tried and those that did not sleep, with what the last returned and what woke the chip from it, and, for each of the expander's inputs, the wakes that found it changed: a key's press and its release are a wake each.
It also records whether the port parked the board, whether the expander took the change to its lines, and whether the touch controller answered after its reset and stopped answering after the command to hibernate.
On the device, a volume key pressed and released did not wake the device, and the power button did; in a sleep of 14 minutes in which no key was pressed, the chip woke only for the power button.
On the device, the parked board drew about 1.4 mA through a sleep of 15.5 hours on its battery (21 mAh by the gauge's count), where the board drew about 17 mA in light sleep without the park.
At 1.4 mA, a full battery of 2,000 mAh would last about two months asleep.

The port switches the device off with a train of pulses on the expander's P13, high for 100 ms and low for 100 ms, up to 15 times, as the maker's firmware does (`PulseMetalio4PlusOff()`, `hw/metalio4plus/board.h`).
The power key then starts the device.
While USB power is present, the port leaves the device on, because the battery is charging.
When the battery is low, the maker's firmware cuts the battery off through the charger instead (register 0x18).
The port does not, because TI's BQ25620, whose registers match the charger's where the two have been compared, then starts again only when USB power arrives.
Switching off has not been tried on the device with this firmware ([Measuring a battery](power.md#measuring-a-battery) describes a quick way to try it).

The application switches the device off by itself once the battery has read under 3,400 mV three times in a row, a minute apart ([Power](power.md#switching-off-when-the-battery-is-low)).
The power check does the same at the end of its run.
If the pulses leave the device on, both the application and the power check put it to sleep.

The port reports the charge done when USB power is present, the charger has reported for 10 s that it does not charge, and the battery reads no more than 200 mV under the voltage that the charger charges it to, which the port reads from the charger's registers 0x04 and 0x05.
The charger has no state that means only "done", and 200 mV is how far the BQ25620 lets a full battery fall before it charges it again, with the setting that the maker gives register 0x14.
No charge to the end has been watched on the device, so this rule rests on the BQ25620's datasheet.

The application counts the charge itself from what the gauge measures ([How much charge is left](power.md#how-much-charge-is-left)), by an estimated model of the battery.
The model comes from the maker's table of the voltage at each tenth of the charge.
The maker measured it while the battery gave about 1,000 mA, many times what this firmware draws, so the model is higher.
[Calibrating the battery gauges](battery-calibration.md) gives the figures, and describes the run that replaces them.

While it is awake, the device stays at full speed.

## The panel

A firmware built with `-DBN_METALIO4PLUS_PANEL=ON` drives the panel as the display (`hw/metalio4plus/panel.h`).
It wakes the TPS65185 and brings the panel's voltages up at every refresh.
With the book viewer as well, the firmware also refreshes the panel with nobody at the device: ten minutes after the last press it shows the screen for sleep ([Power](power.md#sleep-when-nobody-uses-the-device)).
Flash it only while the device's owner is watching:

```
tools/idf --board metalio4plus -DBN_METALIO4PLUS_PANEL=ON build
```

The E-Ink 4 Plus uses the [shared panel driver](panel-and-buttons.md#panels-driven-by-the-processor) with its own E0470A14-AF settings (`kE0470a14af`).
The [refresh task](architecture.md#sharing-work-between-tasks) drives the frames on core 1 of the S31.

The panel's pins are the maker's: the data on GPIO 8 to 15, the source driver's clock on 16 and its start line on 4, the latch on 17, and the gate driver's clock on 40 and its start on 35.
Its output enable (XOE) is on GPIO18, MODE on 19, and its border on 37, which the firmware holds low, as the maker's does.
The LCD unit's bus needs a data-or-command line, which the panel lacks, and every pin of the S31 is either the flash's (GPIO 26 to 32), USB's (33 and 34), or wired to a part on this board.
So the firmware puts the line on GPIO39, the processor's UART line to the board's Bluetooth chip, which only the processor drives: the bus holds it high, as the UART would when idle.
While the device sleeps, the port holds it low with the panel's other pins ([Power](#power)).

The panel is 1216 pixels wide and 684 rows tall, and the firmware sends its rows as the maker does: at 20 MHz, with ten clocks that drive nothing after each row's data.
Each row is driven for 40 us, so that a frame of 684 rows lasts about as long as a frame of the T5's panel, 540 rows at 50 us.
The [frame sequence](panel-and-buttons.md#refreshing-the-panel) uses the [gray levels measured on this panel](#the-grays).

A refresh:

1. wakes the TPS65185 (WAKEUP), reads its revision until the chip gives one that a TPS65185 has, for up to 50 ms, and sets VCOM to 1,200 mV below 0, the maker's value;
2. raises PWRUP, switches on every rail, waits until its power-good register reports every rail good, and raises VCOM_CTRL;
3. drives the panel's lines, and raises XOE and MODE;
4. sends the refresh's frames;
5. lowers MODE and XOE, and waits 20 us, more than the 12 us by which the maker's code says XOE must fall before the rails;
6. lets the lines go, and reports the refresh finished;
7. lowers VCOM_CTRL and PWRUP, waits until the rails are down, and lowers WAKEUP, which puts the TPS65185 to sleep.

The first read of the revision sometimes returns another byte, so one wrong answer does not fail the refresh.
The [TPS65185 driver](panel-and-buttons.md#panel-power-and-completion) handles steps 1, 2, and 7 and retries power-down if the expander fails to respond.
Before the chip restarts, the [crash handler](panel-and-buttons.md#crashes-during-a-refresh) lowers XOE and MODE, then tries to lower the TPS65185's three lines and the motor line with one write to the expander.
If the [bus stalls](panel-and-buttons.md#row-timing-and-bus-failures) during step 4, the controller starts step 5 within 9.5 ms and step 7 within a further 2 ms.
The caller does not wait for step 7, which takes about 182 ms.
A refresh that the caller requests before step 7 is over waits for it, and then starts at step 1.

The firmware does not keep the rails up between refreshes.
With the rails kept up for a second after each refresh, quick page turns waited less, but the picture became grainy.
The cause has not been established.

Before step 1, it releases any hold on the panel's pins: the maker's firmware and this firmware's sleep hold them low, and a hold outlasts a restart of the processor.

On an E-Ink 4 Plus, the caller waited 929 ms for a full refresh when the rails were down at the start.
By calculation, from times measured with two more frames in each refresh, the caller waits about 260 ms for a fast refresh and about 530 ms for a half refresh.
By the same calculation, a fast refresh requested while the rails are still going down takes 340 to 420 ms.
Up to 10 rows per refresh [stayed driven past their deadline](panel-and-buttons.md#row-timing-and-bus-failures).

The panel is wider than it is tall, and the E-Ink 4 Plus is read in portrait.
The panel lies in the board as in the T5 and the PaperS3, turned a quarter clockwise (`PanelTurn::kClockwise`).

### The grays

On the E-Ink 4 Plus, a gray is a black pixel driven toward white for one frame (dark gray) or two (light gray).

These counts come from photographs of patches that a trial firmware drove from black toward white by different amounts, next to the panel's white.
The table gives each patch's brightness as a share of the brightness of the white beside it.
The figures are rough: they come from a phone's photographs, and reflections lighten the darker patches by up to a tenth.

| Frames toward white | Brightness |
|---|---|
| 0 (black) | 10 to 18% |
| 1 | 32 to 36% |
| 2 | 72 to 88% |
| 3 | 76 to 94% |
| 4 | 96% |

With two frames and four, dark gray was nearly a light gray, and light gray looked like paper.

No count of frames makes a gray between black and the first frame's.
Driving each row for less of its time does not make one either: one frame that drove each row for 4 us made the same gray as one that drove it for 20 us.
One frame toward black turns a pixel that was driven toward white for two to four frames black again.
Seen by eye on the device, text and a book's cover look right with these grays.

### Measuring VCOM

VCOM is `BN_METALIO4PLUS_VCOM_MV`, in millivolts below 0, which is 1200, the maker's value, unless a build sets it.
Give the value in decimal without leading zeros.
Each panel has its own value, and the TPS65185 can measure it, as on the T5 ([First light](t5.md#first-light)).
A firmware built with `-DBN_METALIO4PLUS_MEASURE_VCOM=ON` does so at start, before the application, once a volume key is pressed; a press of the power key skips it.
It switches on the panel's high voltages.
Flash it only while the device's owner is watching:

```
tools/idf --board metalio4plus -B "$PWD/build/fw-metalio4plus-vcom" -DBN_METALIO4PLUS_PANEL=ON \
  -DBN_METALIO4PLUS_MEASURE_VCOM=ON build
```

The rails come up with VCOM floating, frames that drive no pixel scan the panel for 45 seconds, and the TPS65185 measures the floating line at a tenth of a second and every second after that.
Each conversion must finish within its second, including the last one.
If a reading is missing, or the bus stops, the firmware ends the measurement, lowers the rails, and reports failure.
The firmware [checks for outstanding transfers](panel-and-buttons.md#row-timing-and-bus-failures) before raising the rails again.
The firmware logs each reading, and at the end of a complete run either the value at which VCOM settled or that it did not settle.
It counts as settled if the last three readings are within 10 mV of each other and between 500 and 3,000 mV.
On the T5 the line takes about 22 s to settle; how long it takes on this board has not been measured.
The firmware does not use the result: give it to a build when the build is first configured (`-DBN_METALIO4PLUS_VCOM_MV=1300`).
It never stores a value in the TPS65185, which would be permanent.

## What the firmware does not drive

- The panel, in a firmware built without `-DBN_METALIO4PLUS_PANEL=ON`.
  In the panel's place, such a firmware has a stand-in controller whose `Start()` fails (`hw/s3panel/absent_panel.h`).
- The card on four data lines: the firmware uses one ([The card](#the-card)).
- The motion sensor, beyond its ID.
- The camera, the microphone, the speaker, Bluetooth, and the modem.

## The startup report

After the line that names the firmware, the E-Ink 4 Plus's firmware prints on the console what it found on the board (`SayMetalio4PlusBoard()`, `hw/metalio4plus/board.h`).
The lines that every board's report has (the addresses that answer, the clock, and the PSRAM) come from `hw/esp32/bring_up.h` and `hw/esp32/board_clock.h`.
The report itself changes no setting on the board's chips, except that it switches off [the clock's unused output, alarm, and timer](wall-clock.md#the-pcf8563) if they are on.
The power port, which starts just before the report, sets up the charger ([Power](#power)).
It prints:

- which addresses answer on I2C;
- the expander's registers, as the firmware found them and after it put the TPS65185 to sleep;
- the TPS65185's control lines;
- the clock's first sixteen registers as the firmware found them, and the time it keeps, or `not set`;
- the motion sensor's and the touch controller's IDs, of which the second is missing while the controller starts after a wake;
- the battery as the gauge measures it, the charger's part and status, and whether the port's setup of the charger succeeded;
- where the port has recorded a sleep since the battery or USB power was last cut: how many starts ago it ended, what it cost, how many light sleeps the port tried in it, how many of them did not sleep, what woke the chip from the last, which of the expander's inputs had changed at each wake, and, where the port parked the board, what the park did;
- that there is no front light, in a firmware built for a device without one or where the light's PWM did not start;
- the level of BOOT;
- and the PSRAM, of which it writes and reads back a quarter of a megabyte.

For example:

```
Biblionaut 0.1.0-dev+6e023951 (metalio4plus)
Metalio 4 Plus: devices answer on I2C at 0x19 0x20 0x38 0x51 0x55 0x6B
Metalio 4 Plus: expander at 0x20, as found: inputs 80 A7, outputs 00 A7, polarity 00 00, configuration F0 FF
Metalio 4 Plus: expander at 0x20, now: inputs 80 A7, outputs 00 A7, polarity 00 00, configuration F0 FF
Metalio 4 Plus: panel power: WAKEUP low, PWRUP low, VCOM_CTRL low; PWR_GOOD reads high, and the TPS65185 sleeps
Metalio 4 Plus: clock: registers 00 to 0F: 00 80 97 81 99 81 92 01 00 FF D0 F7 F7 14 17 7F
Metalio 4 Plus: clock: not set
Metalio 4 Plus: motion sensor: at 0x19, WHO_AM_I 11
Metalio 4 Plus: touch: chip ID 64, an FT6336U, firmware 04
Metalio 4 Plus: battery: 4350 mV, 532 mA, 2651 of 2872 mAh (93 percent)
...
Metalio 4 Plus: charger: part 02, status 10: input none; charging at constant voltage; set up as the maker's firmware sets it up
Metalio 4 Plus: BOOT key (GPIO61) reads high
Metalio 4 Plus: PSRAM: 16384 KB, 16380 KB free; 256 KB written and read back correctly
```

In this report the clock has never been set: the top bit of its seconds register (0x97) reports that its voltage dropped.
After a sleep, the report has three more lines where the sample has `...`, and a fourth where the port parked the board, here after a sleep of 15.5 hours on the battery, in which no key was pressed until the power button:

```
Metalio 4 Plus: the last sleep, which ended 1 starts ago, lasted 55696 s, in which the chip woke 1 times; the battery went from 1970 to 1949 mAh, about 1357 uA
Metalio 4 Plus: in it, the inputs that changed as the chip woke: P17 (power) 1; none changed in 0 wakes
Metalio 4 Plus: in it, 2 light sleeps tried, 1 of them not slept; the last returned 0 and woke for causes 00000008
Metalio 4 Plus: in it, the port parked the board: the expander's lines driven low; the touch controller in hibernation (chip ID 0 ms after a reset, 0 where none was needed; silent 14 ms after the command)
```

The causes are ESP-IDF's mask of wake causes (`esp_sleep_get_wakeup_causes()`), in which bit 3, the expander's line, is the only cause the port sets.
Where the port found USB power for any part of the sleep ([Power](#power)), the battery charged meanwhile, and the first line gives no estimate of the current.

A firmware built with the panel adds a line after its first refresh, once the voltages are down, with the TPS65185's revision and VCOM:

```
Metalio 4 Plus: panel power: TPS65185 revision 65, VCOM 1200 mV below 0
```

The refresh task logs that line, and any step of the panel's power that fails, while the loop sends the diagnostic stream.
So it sends each as a text frame of the stream ([Diagnostics](diagnostics.md)), and `bn-trace` shows them among the application's log lines.

`bn-trace` shows the report among the console lines.
