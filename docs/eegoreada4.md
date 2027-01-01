# The Eegoread A4 and A4 Lite

Eegoread's A4 and A4 Lite are readers with a 768 by 552 panel, a touch panel, and three keys.
Both have the same board, with an ESP32-S3, 16 MB of flash, 8 MB of PSRAM, a battery, and a card slot.
Only the A4 has a front light.
One firmware runs on both: `tools/idf --board eegoreada4` builds it ([Other boards](building.md#other-boards)), and its code is in `hw/eegoreada4`.

The maker publishes no schematic.
The pins and parts in this document come from FreeInk's notes on the A4 (`THIRD_PARTY.md`).
They were checked against the log that the maker's firmware (V1.1.7) writes at startup on both models.

## Try the desktop simulator

After [building the window](panel-and-buttons.md#a-window-on-the-desktop), run either model:

```
BN_DEVICE=a4 ./build/window/app/desktop/biblionaut-desktop --window
BN_DEVICE=a4lite ./build/window/app/desktop/biblionaut-desktop --window
```

Click or drag on the page to simulate a finger, or click Up, Down, and Power on the edges.
The window shows the whole 552 by 768 rectangle, including the corners that the housing covers.
The desktop simulates neither the Home sensor nor the A4's front light.

## The board's parts

On I2C (GPIO 2 for data, 1 for the clock):

| Address | Part | What the firmware does with it |
|---|---|---|
| 0x51 | PCF8563 clock | Uses it to detect the board, and to keep the date and the time ([The clock](wall-clock.md)) |
| 0x62 | CW2015 battery gauge | Uses it to detect the board, and to read the battery ([Power](#power)) |
| 0x40 | GSLX680 touch controller | Uses it to detect the board if the gauge does not answer, and to read [touch](#touch) |
| 0x36 | LM3630A, which drives the A4's front light | Checks it at startup, and sets [brightness and warmth](#the-front-light) |

On other pins:

| GPIO | What it is |
|---|---|
| 4 | High keeps the board's power on ([Power](#power)) |
| 5, 7 | Up and Down, low while the key is down |
| 8 | Power, high while the key is down |
| 6 | The card's power, on while low; on an older unit, the battery's divider ([Two kinds of unit](#two-kinds-of-unit)) |
| 38, 39, 40, 47 | The card's SPI bus: MOSI, the clock, MISO, and select |
| 10 | The battery's voltage, divided, on a unit without a gauge |
| 11 | High while the battery charges |
| 12 | High enables the light's driver |
| 3, 9 | The touch controller's reset and its interrupt |
| 42, 45, 21, 14, 13, 41 | The panel's SPI bus: the clock, data, select, data or command, reset, and BUSY |

### Two kinds of unit

Newer units have the battery gauge.
On them, GPIO6 switches the card's power, which is on while the pin is low.
Older units have no gauge.
On them, GPIO6 must be high to connect the battery's voltage to an analog pin (GPIO10), and the card always has power.

[Board detection](#detecting-the-board) probes the gauge twice, and sets GPIO6 by the results:

- If both probes get a negative acknowledgement, the firmware drives GPIO6 high.
- If the gauge answers either probe, or a bus error leaves the result uncertain, the firmware drives GPIO6 low, so that a newer unit's card has power.
  After a bus error on an older unit, the firmware cannot read the battery.

The firmware has not run on an older unit.

## Detecting the board

The firmware checks that it is running in an A4 or an A4 Lite before it drives anything (`kEegoreadA4Board.Found()`, `hw/eegoreada4/board.h`).
It looks on the I2C bus twice, 2 ms apart, for two parts:

- the clock, whose seconds must be a valid BCD number;
- the gauge or the touch controller.
  The firmware accepts either, because each can be missing.
  An older unit has no gauge.
  The maker's firmware holds the touch controller in reset while the device sleeps, and the controller may then not answer.

If a look fails, the firmware frees the bus and [looks again](building.md#other-boards), up to three more times.

When the firmware finds the board, it drives GPIO4 high to keep the board's power on, and sets GPIO6 for the kind of unit.
Then it releases any hold on the two pins, because the maker's firmware holds pins while the device sleeps, and a hold outlasts a restart of the processor.
Detection does not touch the panel's pins.

## The panel

The panel's controller is a UC8279C, a relative of the X3's UC8253.
One driver drives both (`hw/parts/uc82xx.h`), and `hw/eegoreada4/display.cpp` supplies what this panel needs.
`hw::PlanePanel` uses the driver as it uses the X4's and the X3's ([The panel and the buttons](panel-and-buttons.md)).
The controller has its own SPI bus, which the driver runs at 20 MHz.
The controller drives a refresh by itself and [signals the end on BUSY](architecture.md#panel-interrupts-and-other-shared-state).

Both models have rounded corners, with an estimated radius of 64 pixels, and the book viewer keeps its title and footer clear of them.

The driver does the following as it does for [the X3's panel](panel-and-buttons.md#the-x3s-panel):

- It sends a waveform of five tables before each refresh, because the controller stores none (`hw/eegoreada4/waveforms.h`).
- It relies on the controller to copy the new image into the old one after every refresh ([The panel's two planes](panel-and-buttons.md#the-panels-two-planes)).
- It switches the drive voltages on and off with separate commands, each with its own BUSY period and its own span in the trace.
- It sends the rows in reverse, row y to the controller's row 551 − y.
- It does not read the planes back, so the plane check cannot check them.

The controller's memory has 600 rows, and the glass shows the first 552.
The driver fills all 600 rows of both planes with white when it starts the panel, and later writes only the first 552.

The driver sets the common electrode's voltage (VCOM) to the value that the maker's firmware sets on every unit.
The best value differs a little from one panel to another.

### The refreshes

| Refresh | Frames | What it does |
|---|---:|---|
| Fast | 18 | For 16 frames, drives changed pixels toward their new color, and pixels that stay black toward black. Does not drive pixels that stay white. The last two frames are a rest |
| Half | 62 | Drives every pixel away from its new color, and then toward it |
| Full | 118 | Drives every pixel to the other color and back, and then runs the steps of a half refresh |
| The gray pass | 6 | Lightens the gray pixels ([The grays](#the-grays)), and does not drive other pixels |

- **A half refresh** drives every pixel with the tables that the maker made for pixels that keep their color.
  It therefore depends on the new image alone, as `PlanePanel` requires.
  The maker has other tables for pixels that change, which drive them only toward their new color.
  Those tables are correct only if the old image holds what the panel shows.
  After a page of text, a large black area drawn by a half refresh shows the text faintly.
- **A full refresh** left no trace of a page of text in a large black area on an A4 Lite.
- **Only a half or a full refresh drives the edge around the picture**, as a pixel that goes from black to white.
  On an A4 Lite, the edge stays white.

### The early interrupt

The interrupt for the end of a BUSY period also fires as a refresh begins.
On an A4 Lite, it fired about 25 µs after each refresh's command, although BUSY fell only once and then stayed low.
So after each command that begins a BUSY period, the driver first waits, for at most 2 ms, until BUSY has been low for 0.2 ms.
Only then does it watch for the end (`hw/eegoreada4/busy.h`), and it samples BUSY again, in case the period ended while another task ran.
If BUSY never stayed low for 0.2 ms, and is high less than 20 ms after the command, the driver reports that the controller did not begin.
The shortest period measured on an A4 Lite lasted 40 ms.

### Stopping the controller

The effect of a reset on the drive voltages is unknown.
The driver therefore switches the voltages off before it resets the controller, as FreeInk's driver does.
It treats them as on from the moment it sends the command that switches them on, even if BUSY never falls.
It treats them as off only once the controller has finished switching them off.

A busy controller accepts no command.
So the driver first waits for the controller to finish, for at most 2.5 s, which is longer than any refresh.
Then it sends the command that switches the voltages off, up to three times.
If the controller never finishes, the driver resets it with its voltages on, because only a reset can still stop it.

The driver holds the reset line low for 10 ms, because FreeInk's notes say that the X3's 2 ms are too short for this controller.

The controller does not restart with the processor, and a run that crashed may have ended in the middle of a refresh.
So after a crash or a watchdog reset, the driver also switches the voltages off before its first reset.
This can delay the first page by up to about 3 s.

### The grays

A fast, half, or full refresh first draws both grays as black.
The gray pass then drives them toward white, dark gray for 3 frames (`kDarkFrames`) and light gray for 6 (`kLightFrames`).

These counts come from photographs of an A4 and an A4 Lite that showed patches driven for different numbers of frames, each drawn as a page turn draws it.
On a scale from the reader's own black (0%) to its white (100%):

| Gray | Frames | A4 | A4 Lite |
|---|---:|---:|---:|
| Dark | 3 | 29% | 29% |
| Light | 6 | 77% | 79% |

- **Both models use the same counts.**
  The A4 looks lighter overall, its black included, because the layer that spreads its front light also reflects light.
- **The gray pass must begin immediately after the refresh that draws the black.**
  If it begins a second or two later, the same count makes a lighter gray.
- **A gray depends a little on what the pixel showed before.**
  In the photographs, light gray was darker where the previous page was black than where the page was white.
  The difference was 15% of the paper's brightness on the A4, and 20% on the A4 Lite.
- **The gray pass keeps the maker's frame rate.**
  At that rate a frame lasts 12 or 13 ms, and one frame changes a gray by up to a quarter of the scale.
  Frames of 8 ms set a gray more finely, but they draw lines along the panel's rows where a large part of each row is gray, as on a cover.
  The maker's rate also leaves faint lines on a cover.
  Small patches do not show the lines, so a trial of another rate must fill most of the panel's width.

### Page turn timing

A page turn with grays takes about 610 ms on an A4 Lite, by calculation.
This is the time from the start of switching the voltages on until they are off.
The page appears in black and white after about 330 ms, and its grays about 240 ms later.
An A4 takes about 9% longer for each step.
These times were measured on an A4 Lite:

| Step | Time |
|---|---|
| Starting the panel: its reset, its set-up, and both planes filled with white | 209 ms |
| Drive voltages switched on | 40 ms |
| A fast refresh | 293 ms |
| A half refresh | 814 ms |
| A full refresh | 1,478 ms |
| The gray pass | 150 ms |
| Drive voltages switched off | 47 ms |
| Writing a whole plane in rows | 25.6 ms |

## The keys

A timer reads the three keys every 5 ms (`hw/eegoreada4/input.cpp`).
Up shows the previous page, Down shows the next page, and holding Power puts the device to sleep.
The firmware turns on the chip's pull-ups for Up and Down, and its pull-down for Power.

## Touch

Tap the left third of the page to go back, and the rest of the page to go forward.
To open the menu, swipe down from the top, or tap and release the center of the bottom bezel.
Aim halfway between the visible display and the bottom of the case, where the A4 has its Home mark.
On the A4, [hold Home for 0.6 s](panel-and-buttons.md#front-light-shortcuts) to toggle the light, even while the menu is open.
The Lite senses the same spot, but has no mark there, and opens the menu on release after a press of any length.

**Keep the screen clear for the first two seconds after startup**, while the controller measures its baseline without a finger.

### Building the controller's program

A reset erases the GSLX680's program, so the firmware loads one at every start.
Every build for this board includes the program of [gslx680-lab v0.2.1](https://github.com/chromanaut/gslx680-lab/releases/tag/v0.2.1), which is independent of the maker's, so no backup of the maker's firmware is needed.
The build downloads the program's source, assembles it, packs it into 22 pages, and checks the result's SHA-256 hash against the release's (`app/firmware/gslx680.cmake`).

The assembler is `llvm-mc` with `llvm-objcopy`, from an LLVM with the SPARC target:

- On macOS, run `brew install llvm`.
- On Ubuntu, run `tools/setup-ubuntu.sh`, which installs the version that `tools/llvm-version` names.
- Anywhere else, put both programs on PATH, which the build searches first.

### Reading the controller

A separate task owns the controller (`hw/eegoreada4/touch.cpp`, `hw/eegoreada4/gslx680.h`).
At startup it resets the controller with GPIO3, and loads the program over I2C at 100 kHz.
It pauses after each half page, so that the gauge and the clock can use the bus.
Then it checks the program's signature, and waits for its scan counter to advance.

The program raises GPIO9 for about 1 ms at each scan that finds something on the glass, and at the first scan that finds nothing.
Each rising edge wakes the task, which reads one report of 24 bytes from register `0x80`.
If the controller updated the report during the read, the task reads again, up to four times in all.
While something is on the glass, the task also reads after 30 ms without an edge, in case it missed the release.

After three failed readings in a row, or if the controller restarts, the task ends any active contact and disables touch until the device restarts.
The `touch_failed` counter records this.
The three keys work while the program loads, and also if touch fails.
The task ignores touches until the panel shows the first page ([Touches as the device starts](panel-and-buttons.md#touches-as-the-device-starts)).
When the device goes to sleep, the task holds the controller in reset.

The task follows only one contact.
It cancels a pending tap or hold, and then waits until nothing is on the glass, in each of these cases:

- A second contact joins.
- The finger's ID changes.
- The controller cancels tracking.
- A finger slides between the screen and the bezel.

If a page turn began when the first finger landed, the page turn still finishes.

The mapping from the controller's grid of 640 by 896 to the page is provisional, especially near the edges.

## The front light

On the A4, [Light](book-menu.md#the-light) in the book menu sets brightness and warmth, and holding Home toggles the light.
At startup, the firmware switches the light on or off, as the reader last left it.
The toggle restores the last brightness in this session, or the saved brightness if the light has been off since the start.

The A4 Lite has no light, and its menu shows neither control.
To tell the two apart, the firmware raises GPIO12 at startup, checks the LM3630A's revision and reset values with the LEDs off, and lowers GPIO12 again.

Bank A of the LM3630A drives the warm LEDs, and bank B the cool ones (`hw/eegoreada4/lm3630a.h`).
The driver splits the current between the two colors, and converts each share to a code on the chip's [exponential curve](https://www.ti.com/lit/ds/symlink/lm3630a.pdf) (section 7.3.1.13).
Full brightness is 1.5 mA in total, and a lit bank needs at least code 4, so the lowest slider positions can give the same light.
The warm share ranges from 10% to 90%, because starting the cool bank alone tripped the chip's protection.
The driver does not change the LM3630A's voltage limit (24 V) or its switch current limit from their reset values.
It leaves the chip's extra shutdown latch off, because the latch is for manufacturing tests.

The chip's [interrupt status register](https://www.ti.com/lit/ds/symlink/lm3630a.pdf#page=35) records faults until the driver reads it.
On the A4, it can report an overvoltage when the chip wakes with both outputs off, and an overvoltage or an overcurrent when both banks start.
The driver accepts each of these once, and then requires the flags to stay clear.
It waits 35 ms before it checks the start of the banks, because the dimmest setting takes longer to start.
After a repeated flag, any other fault, a failed transfer, or an unexpected value in a register, the driver lowers GPIO12, which cuts the light's power.
The firmware also lowers GPIO12 when the reader turns the light off and when the device goes to sleep, even if USB power keeps the board awake.

## Power

`hw/eegoreada4/power.cpp` is the board's power port ([Power](power.md)).

**The battery.**
The CW2015 measures the battery's voltage.
It estimates the charge from the voltage and from a profile of the battery that the maker's firmware stored in it (`hw/eegoreada4/cw2015.h`).
The application uses that percentage as the battery's level ([The gauge's percentage](power.md#the-gauges-percentage)).
No measured discharge confirms it yet ([Calibrating the battery gauges](battery-calibration.md#the-eegoread)).
The gauge measures no current, so the port reports none.

On an older unit, the port measures the voltage on GPIO10 as the mean of 64 readings, and multiplies it by 1.559 for the divider (`THIRD_PARTY.md`).
The level then comes from the voltage, by an estimated table.

**USB power.**
No known pin shows USB power.
The port reports USB power while the battery charges (GPIO11 is high), or while the chip's USB unit finds a computer.
So it does not report a wall charger once the battery is full.
It reports that the charge is done once a computer has been connected for 10 s without charging the battery, and the battery reads at least 4,050 mV.

**Switching off and sleep.**
The port switches the device off by pulling GPIO4 low, and the Power key then starts the device again.
The device also sleeps this way, as the X4 does ([The battery, and switching off](power.md#the-battery-and-switching-off)).

On USB power, the port instead keeps the chip awake, so that a computer can reach it (`hw/esp32/usb_wait.h`).
Holding Power for 0.6 s then restarts the chip.
When USB power ends, the port switches the device off.

After a start from power-off on the battery, Power must [stay down for 0.6 s](power.md#holding-power-to-start), or the firmware switches the device off again.

## Light sleep while reading

On its battery, the chip sleeps lightly while the book viewer waits for a press or a touch ([Light sleep while reading](power.md#light-sleep-while-reading)).
While the chip is awake, its clock stays at 240 MHz.
Light sleep works in the desktop's tests, but no A4 or A4 Lite has slept this way yet.

The chip wakes every 30 ms, and the timer then reads the three keys once.
A press can therefore wait up to 30 ms longer than on a device that is awake.
A finger on the glass, a key that is down or changing, and the loading of the controller's program keep the chip awake.

### Waking on a touch

A finger on the glass wakes the chip (`hw/eegoreada4/touch.cpp`).
The controller does not record a touch that has ended, so the firmware must detect one of the pulses on GPIO9 while the finger is on the glass.
The pulses are about 1 ms long and 18.5 ms apart, so a chip that read the pin only every 30 ms would miss most of them.

Only a level can wake the chip from light sleep, but an interrupt on a level would repeat throughout a pulse.
So just before each sleep, the firmware sets the pin to wake the chip at a high level.
Just after the sleep, it sets the pin to interrupt at the rising edge again.
If the pin woke the chip, or is high as the chip wakes, the keys' timer makes the touch task read the controller.

The authors of the controller's program [woke an A4 Lite with this pin](https://github.com/chromanaut/gslx680-lab/blob/v0.2.1/REVERSE_ENGINEERING.md#light-sleep-and-gpio9) in a firmware that did nothing else.

### The pins during light sleep

While the chip sleeps, ESP-IDF switches its pins off, except those that the firmware keeps as they are:

- GPIO4, which keeps the board's power on.
  Without it, the device would switch itself off at its first light sleep.
- GPIO6, the card's power, or an older unit's divider.
- GPIO1 and GPIO2, the I2C bus.
- GPIO3, the touch controller's reset, which would erase the program.
- GPIO9, which wakes the chip.
- GPIO12, the front light's enable.
  The LM3630A keeps the light on while the line is high.
- The card's select, data-out, and clock lines.
- The panel's select, data-out, clock, data-or-command, and reset lines.

The firmware lets ESP-IDF switch the keys and GPIO11 off too, because an input that is on can restart the chip as it wakes.
It keeps their pull-ups and pull-downs on.

The panel's controller generates the panel's voltages.
The application is not idle while the panel is busy, so the chip never sleeps during a refresh.

### USB power during light sleep

The device stays awake while the port reports USB power.
The chip's USB unit has no clock while the chip sleeps, so the port may not notice a computer if the battery is full.
In that case, switch the device off and on: it stays awake for the first minute after each start, and then for as long as it finds the computer.

## The startup report

After the line that names the firmware, the firmware logs to the console what it found on the board (`SayEegoreadA4Board()`, `hw/eegoreada4/board.h`).
`bn-trace` shows these lines too.
For example, on an A4 Lite:

```
Biblionaut 0.1.0-dev+6e023951 (eegoreada4)
Eegoread A4: devices answer on I2C at 0x40 0x51 0x62
Eegoread A4: clock: registers 00 to 0F: 08 00 89 51 17 19 05 00 00 80 80 80 80 00 03 00
Eegoread A4: clock: not set
Eegoread A4: battery: 4158 mV, 94 percent, by a CW2015 (version 73); charging
Eegoread A4: front light: no LM3630A answers at 0x36
Eegoread A4: keys: Up (GPIO5) up, Down (GPIO7) up, Power (GPIO8) up
Eegoread A4: power pins: the board's (GPIO4) high, held on; GPIO6 low, the card's power on
Eegoread A4: PSRAM: 8192 KB, 8189 KB free; 256 KB written and read back correctly
```

- The clock's registers are as the firmware found them.
  Here the clock has never been set: the top bit of its seconds register (0x89) reports that its voltage dropped, and its month is 0.
- The battery line also shows whether the unit is an older one, whether the gauge answered but failed to start, or whether a bus error left the gauge's presence uncertain.
- If one reading fails, the report marks only that reading as unavailable.

## Tests

```
./build/host/tests/panel_tests --gtest_filter='EegoreadA4*'
./build/host/tests/hw_tests --gtest_filter='EegoreadBusy.*:A4Touch.*:Gslx680.*:Lm3630a.*'
```
