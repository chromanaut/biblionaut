# The Eegoread A4 and A4 Lite

Eegoread's A4 and A4 Lite are readers with a 768 by 552 panel, an ESP32-S3 with 16 MB of flash and 8 MB of PSRAM, a battery, a card slot, a touch panel, and three keys.
The two are one board: the A4 has a front light, and the Lite has none.
One firmware, built as a separate board, runs on both: `tools/idf --board eegoreada4` ([Other boards](building.md#other-boards)).
Its code is in `hw/eegoreada4`.

The firmware drives the panel, the card, the three keys, the battery as its gauge measures it, switching off, the diagnostic stream, crash reports, and the fonts partition.
Both models support [single-finger touch and the Home sensor](#touch) alongside the three keys.

The maker publishes no schematic.
The pins and parts in this document are those of FreeInk's notes on the A4, checked against what the maker's own firmware (V1.1.7) logs as it starts on an A4 and on an A4 Lite (`THIRD_PARTY.md`).

## Try the desktop simulator

After [building the window](panel-and-buttons.md#a-window-on-the-desktop), run either model with the following commands.

```
BN_DEVICE=a4 ./build/window/app/desktop/biblionaut-desktop --window
BN_DEVICE=a4lite ./build/window/app/desktop/biblionaut-desktop --window
```

Click or drag on the page to simulate a finger, or click Up, Down, and Power on the edges.
The window shows the whole 552 by 768 rectangle, including the corners the housing covers.
The reader uses the same 64-pixel corner radius for layout as the hardware.
The desktop omits the Home sensor and the A4's front light.

## The board's parts

On I2C (GPIO 2 for data, 1 for the clock):

| Address | Part | What the firmware does with it |
|---|---|---|
| 0x51 | PCF8563 clock | Detects the board by it. Keeps the date and the time ([The clock](wall-clock.md)) |
| 0x62 | CW2015 battery gauge | Detects the board by it, and reads the battery through it ([Power](#power)) |
| 0x40 | GSLX680 touch controller | Checks it if the gauge does not answer and reads touch |
| 0x36 | LM3630A, which drives the A4's front light | Checks the chip at startup and sets [brightness and warmth](#the-front-light) |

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

## Two kinds of unit

Newer units have the battery gauge, and on them GPIO6 switches the card's power: the card has power while the pin is low.
Older units have no gauge.
On them GPIO6 must be high for the battery's voltage to reach an analog pin (GPIO10), and the card has power whatever the pin's level.

The firmware uses both probes of the gauge from [board detection](#detecting-the-board) to set GPIO6.
If the gauge answers either time, the firmware drives GPIO6 low.
It drives GPIO6 high only if both probes get a negative acknowledgement.
If a bus error leaves the result uncertain, GPIO6 stays low to power a newer unit's card.
On an older unit that leaves the battery's divider off, and the firmware does not read the battery.
No older unit has run the firmware.

## Detecting the board

Before the firmware drives anything, it checks that it is running in an A4 or an A4 Lite (`kEegoreadA4Board.Found()`, `hw/eegoreada4/board.h`).
It looks twice, 2 ms apart, on GPIO 1 and 2 for the clock, whose seconds must be a valid BCD number, and for the gauge or the touch controller.
Either of the two will do, because an older unit has no gauge, and the touch controller may not answer while the maker's firmware holds it in reset, as it does while the device sleeps.
After a look that fails, it frees the bus and [looks again](building.md#other-boards), up to three times.

When it finds the board, the firmware drives GPIO4 high, which keeps the board's power on, and GPIO6 to the level its kind of unit needs.
It then releases any hold on the two pins.
The maker's firmware holds pins as it sleeps, and a hold outlasts a restart of the processor.
Detection leaves the panel's pins alone.

## The keys

A timer reads the three keys every 5 ms (`hw/eegoreada4/input.cpp`): Up shows the previous page and Down the next, and Power held puts the device to sleep.
The firmware turns on the chip's pull-ups for Up and Down, and its pull-down for Power, whose pin the board drives high while the key is down.

## Touch

Every A4 and A4 Lite build includes Biblionaut’s independent touch controller program.
The build assembles the program with `llvm-mc` and `llvm-objcopy`, from an LLVM with the SPARC target.
On macOS, `brew install llvm` is enough at either standard Homebrew location.
On Ubuntu, `tools/setup-ubuntu.sh` installs them, and the build finds them where LLVM's packages put the version that `tools/llvm-version` names.
Anywhere else, put both on PATH, which the build searches first.
To try touch in the book viewer, build from the root of the checkout.

```sh
tools/idf --board eegoreada4 -DBN_BOOK_VIEWER=ON build
```

The [usual setup for fonts and books](book-viewer.md) still applies.

The build downloads `gslx680-a4-v0.2.1.tar.gz` from [gslx680-lab v0.2.1](https://github.com/chromanaut/gslx680-lab/releases/tag/v0.2.1) through the shared download cache.
It verifies the archive, assembles `combined.s`, and packs the instructions into 22 pages (`app/firmware/pack_gslx680.py`).
The build checks the SHA-256 hash of the 2,838 packed bytes against the hash published with the release (`app/firmware/gslx680.cmake`).
The program goes in the application image.
No manufacturer backup or separate flash partition is needed.

Keep the screen clear for the first two seconds after startup.
A separate task resets the GSLX680 on GPIO3 and loads 22 pages into its RAM over the board's I2C bus at 100 kHz.
It pauses between half pages so the battery gauge can use the bus.
The controller program selects [register window zero](https://github.com/chromanaut/gslx680-lab/blob/v0.2.1/REVERSE_ENGINEERING.md#startup-register-window) before scanning so a previous window selection cannot corrupt the scan pointers.
The controller collects 32 baseline samples per buffer.
If a finger was already down, the controller looks for a stable drop over five scans when it lifts and allows other channels to settle one scan later.

GPIO9 signals contact and release: the program raises it for about 1 ms at each scan that finds something on the glass, and at the first scan that finds nothing.
The driver checks the program signature and waits for the scan counter to advance at startup.
Each interrupt wakes the task to read one 24-byte report from register `0x80`.
Matching headers and scan numbers guard against the controller updating the report during the read.
If those checks fail, the task tries up to four reads in all.
It rechecks an active contact after about 30 ms of silence in case it missed a release.
While the chip [sleeps lightly](#light-sleep-while-reading), GPIO9 wakes it.
The three keys keep working while touch starts and if it fails.
The task drops what it reads until the first page is shown ([Touches as the device starts](panel-and-buttons.md#touches-as-the-device-starts)).
A stopped program or three consecutive failed readings end any active contact and disable touch until restart.
The `touch_failed` counter records a failed task or controller.
On sleep the task holds the controller in reset.

While reading, tap the left third of the page to go back and the rest of the page to go forward.
Swipe down from the top or tap and release the center of the bottom bezel to open the menu.
Aim halfway between the visible display and the bottom of the case, where the A4 has its Home mark.
On the A4, [hold Home for 0.6 s](panel-and-buttons.md#front-light-shortcuts) to toggle the light once, even while the menu is open.
Lifting after a hold leaves the menu alone.
The Lite senses the same spot without a mark and opens the menu on release even after a long press.

The program reports up to two screen contacts and Home independently.
The reader follows one finger and maps the upright 640 by 896 sensor grid to thousandths of the page.
This mapping is provisional, especially near the edges.
If a second finger joins, the ID changes, the controller cancels tracking, or a finger slides between the screen and bezel, the reader cancels any pending tap or hold and waits for all contacts to clear.
Page turns that already started when the first finger landed still finish.

## Power

The power port reads the battery's voltage from the CW2015 (`hw/eegoreada4/power.cpp`, `hw/eegoreada4/cw2015.h`).
Unless both probes found the gauge absent, the port tries to start it and retries once if that fails.
A later call to `Start()` can try again after a failure.
The gauge also works out how much of the battery's charge is left, from the voltage and a profile of the battery that the maker's firmware gave it; the startup report shows the percentage.
It measures no current, so the port reports none.
The battery's level is the gauge's percentage ([How much charge is left](power.md#the-gauges-percentage)).
Nobody has compared that percentage with a whole discharge yet ([Calibrating the battery gauges](battery-calibration.md#the-eegoread)).

On an older unit, which has no gauge, the port measures the battery's voltage on GPIO10, as the mean of 64 readings, and takes the battery's voltage to be 1.559 times the pin's (`THIRD_PARTY.md`).
The level then comes from that voltage, by an estimated table.

No pin is known that shows whether USB power is present.
The port counts USB power as present while the battery charges (GPIO11), or while a computer is at the other end of the cable, which the chip's own USB unit can tell.
So with a full battery on a wall charger, it reports none.
The port takes the charge to be done once a computer is connected, the battery has not charged for 10 s, and it reads at least 4,050 mV.

GPIO4 keeps the board's power on while it is high.
The port switches the device off by pulling the pin low, as the maker's firmware does when the battery is empty, and the Power key then starts it again.
The device also sleeps that way, as the X4 does ([Power](power.md#the-battery-and-switching-off)).
On USB power, the port instead keeps the chip awake, so that a computer can still reach it, and looks at the Power key every 20 ms; the key held for 0.6 s restarts the chip (`hw/esp32/usb_wait.h`).
If USB power goes meanwhile, the port switches the device off.
After a start from power-off on the battery, the Power key must [stay down for 0.6 s](power.md#holding-power-to-start), or the firmware switches the device off again.

On an A4 Lite, Power held on the battery switched the device off, and Power held again started it.
It kept running when its cable was pulled out, and a computer found it again once the cable was back in.

## The panel

The panel is 768 by 552, and its controller is a UC8279C, a relative of the X3's UC8253.
The UC8279C drives the refresh and [signals completion on BUSY](architecture.md#panel-interrupts-and-other-shared-state).
The [optional job worker](architecture.md#the-job-executor) can use core 1 independently of the panel.
One driver drives both (`hw/parts/uc82xx.h`), and `hw/eegoreada4/display.cpp` supplies what this panel needs.
It goes under `hw::PlanePanel`, as the X4's and the X3's panels do ([The panel and the buttons](panel-and-buttons.md)).
The controller has an SPI bus of its own, which the driver runs at 20 MHz.

The A4 and A4 Lite have rounded corners.
The driver estimates the visible corner radius at 64 pixels on both models.
In the 552 by 768 reading orientation, this leaves 34 pixels clear on either side of the book viewer's title and footer at the default eight-pixel margin.
The driver still accepts pictures across the entire panel.

The driver works as the X3's does ([The X3's panel](panel-and-buttons.md#the-x3s-panel)) in four ways:

- **The controller has no waveform of its own.**
  Immediately before each refresh, the driver loads a bank of five tables: one for the common electrode (VCOM), and one for each of the four ways the two planes can mark a pixel (`hw/eegoreada4/waveforms.h`).
- **Every refresh copies the new image into the old,** so the controller keeps its planes by copying ([The panel's two planes](panel-and-buttons.md#the-panels-two-planes)).
- **Separate commands switch the drive voltages on and off,** so a refresh is a chain of BUSY periods, and the trace shows each: `hw/panel_power_on`, the refresh, and `hw/panel_power_off`.
- **Its rows run the opposite way across the panel from the X4's,** so the driver sends them in reverse, row y to the controller's row 551 − y, and the panel turns for reading as the X4's does.
  Whole rows and windows alike go through the controller's partial window, last row first.

It differs in these:

- **The controller's memory has 600 rows,** of which the glass shows the first 552.
  When it starts the panel, the driver fills all 600 rows of both planes with white; it writes only the first 552 after that.
- **A fast refresh** lasts 18 frames.
  For 16 frames it drives changed pixels toward their new color, reinforces black, and leaves white alone.
  The final two frames let the panel rest.
- **A half refresh** lasts 62 frames, which drive every pixel away from its new color and then back toward it.
  Its tables are the maker's for a pixel that keeps its color, applied to every pixel, so it depends on the new image alone, as `PlanePanel` requires of a half refresh.
  The maker's bank drives a pixel that changes toward its new color only, which is correct only while the old image holds what the panel shows.
  Where a page of text was before, a large black area drawn by a half refresh shows the text faintly.
- **A full refresh** lasts 118 frames: before the half refresh's frames, it drives every pixel to the other color and back, 24 frames each way.
  On an A4 Lite, it left no trace of a page of text in a large black area.
- **The gray pass** follows a fast, half, or full refresh that needs grays, and lasts six frames.
  The refresh before it draws both grays as black.
  The pass drives light gray toward white for all six frames and dark gray for the first three ([The grays](#the-grays)), and leaves other pixels alone.
- **The edge around the picture** is driven by a half or a full refresh as a pixel that goes from black to white, and left alone by a fast refresh and the gray pass.
  On an A4 Lite, it stays white.
- **The interrupt for the end of a BUSY period fires as a refresh begins.**
  On an A4 Lite it fired about 25 µs after each refresh's command, although BUSY, sampled every 0.23 µs, fell once about 20 µs after the command and stayed low.
  So after each command that begins a BUSY period, the driver waits for BUSY to have been low for 0.2 ms, for at most 2 ms, before it expects the period's end.
  The driver then samples BUSY again in case the period ended while another task ran.
  If BUSY never settled low and is high again in less than 20 ms, the driver reports a failure.
  The shortest period measured on an A4 Lite lasted 40 ms.
- **Stopping the controller** (`PlaneController::Stop()`) first switches the drive voltages off, as FreeInk's driver does before every reset, because nothing has shown what a reset does to them.
  The driver takes them to be on from the moment it sends the command that switches them on, whether or not it then sees BUSY fall, until the controller has finished switching them off.
  A controller at work accepts no command, so the driver first waits for it to finish, for up to 2.5 s; the longest refresh takes about 1.5 s.
  It then tells the controller to switch the voltages off, up to three times.
  A controller that never finishes is reset with its voltages on, because only a reset can still stop it.
  The driver then holds the reset line low for 10 ms: FreeInk's notes say that the 2 ms that reset the X3's controller are too short for this one.
- **Starting the panel after a crash** switches the voltages off in the same way before the first reset, because the controller does not restart with the processor, and the run that crashed may have ended in the middle of a refresh.
  So the first page after a crash can take up to about 3 s longer.
  After any other start, the driver resets the controller at once.
  Desktop tests run the driver against a model of the controller, and check that it is never reset with its voltages on unless it never finishes (`tests/unit/hw/eegoreada4_display_test.cpp`).

The driver sets the common electrode's voltage to the value that the maker's firmware sets on every unit, although the best value differs a little from one panel to another.
It does not read its planes back, so the plane check cannot compare them with what `PlanePanel` believes they hold ([The panel's two planes](panel-and-buttons.md#the-panels-two-planes)).

### The grays

The driver sets each gray by how long it drives a black pixel toward white: 3 frames for dark gray and 6 for light gray.

The counts come from photographs of an A4 and an A4 Lite that showed patches driven for different numbers of frames.
Each patch was drawn as a page turn draws it, with a fast refresh to black and the gray pass 72 ms later.
Beside them were patches of black and white pixels, a quarter, half, and three quarters of them white, which show how much the camera and the layers over the panel change the brightness.
Compared with those, on a scale from the reader's own black (0%) to its white (100%):

| Gray | Frames | A4 | A4 Lite |
|---|---:|---:|---:|
| Dark | 3 | 29% | 29% |
| Light | 6 | 77% | 79% |

- **Both models use the same counts.**
  To the eye the A4 is lighter overall, its black included, because light also reflects from the layer over its panel that spreads the front light.
- **The pass must follow the fast refresh at once.**
  The same count makes a lighter gray if the pass begins a second or two after the black was drawn.
- **A gray depends a little on what the pixel showed before.**
  In the photograph, light gray where the page before was black was darker than where it was white, by 15% of the paper's brightness on the A4 and 20% on the A4 Lite.
- **The gray pass keeps the maker's frame rate.**
  At that rate a frame lasts 12 or 13 ms, and one frame more or less changes a gray by up to a quarter of the scale.
  Frames of 8 ms set a gray more finely, but they draw lines along the panel's rows where a large part of each row is gray, as on a cover.
  Faint lines remain on a cover at the maker's rate too, more on the A4 than on the A4 Lite.
  Small patches do not show those lines, so a trial of another rate must fill most of the panel's width.

### Page turn timing

In the book viewer on an A4 Lite, a page turn with grays takes about 610 ms, from the moment the driver switches the voltages on until they are off.
The page is there in black and white after about 330 ms, and its grays about 240 ms later.
The two totals are calculated: they were measured with another gray pass, and corrected by the measured difference between the two passes.
An A4 takes about 9% longer for each step: 163 ms for the gray pass, for example, and 51 ms to switch the voltages off.

The times below were measured on an A4 Lite with this driver, in the book viewer, each from its own span in the trace.
A test program timed the two writes with the same code.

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
| Writing a whole plane in 96 windows one byte wide | 46.7 ms |

## The front light

On the A4, [Light](book-menu.md#the-light) in the book menu sets brightness and warmth.
The toggle restores the last nonzero level in this session, or the saved brightness after a start with the light switched off.
The reader starts with the light as it was left, on or off.
The A4 Lite has no light and shows neither control.
Both readers run the same firmware.
At startup the firmware raises GPIO12, checks the revision and reset values of the LM3630A with the LEDs off, then lowers GPIO12.
Only a successful check makes the controls available.

Bank A drives the warm LEDs and bank B drives the cool ones.
The firmware sets the requested mix before enabling both banks together for a 261 ms ramp.
As a slider moves, only the two brightness registers change.
The warm share of the current ranges from 10% to 90% so that both banks stay lit even at the ends of the warmth slider.
The driver splits the requested current between the two colors before converting each share to a code on the [LM3630A's exponential curve](https://www.ti.com/lit/ds/symlink/lm3630a.pdf) (section 7.3.1.13).
Each bank uses the 5 mA range, and full brightness targets 1.5 mA in total.
Each lit bank needs at least code 4, so the lowest slider positions can give the same light.

The LM3630A keeps its normal voltage and current limits, including the 24 V ceiling.
Its extra shutdown latch is for manufacturing tests and stays off.
The [interrupt status register](https://www.ti.com/lit/ds/symlink/lm3630a.pdf#page=35) records events until the firmware reads it.
On the A4 it can report overvoltage on waking with both outputs off, then overvoltage or overcurrent when both banks start.
The firmware checks the first event before enabling the banks and waits 35 ms to check the second because the dimmest setting can take longer to start.
Each flag must clear on the next read, and a further check 15 ms later must still be clear.
A repeated flag, any other fault, a failed transfer, or an unexpected readback cuts power to the light.
Turning the light off or putting the reader to sleep lowers GPIO12 even when USB power keeps the board awake.

## Light sleep while reading

On its battery, the chip sleeps lightly between turns of the loop while the book viewer waits for a press or a touch ([Light sleep while reading](power.md#light-sleep-while-reading)).
Its clock stays at 240 MHz while it is awake, and the port refuses a lowered clock, which nobody has tried on this board.
This has been built, and its power port and its input tested on the desktop; no A4 or A4 Lite has slept this way yet, and nobody has measured what it saves.

The chip wakes every 30 ms, and the keys' timer then reads the three keys once.
So a press can wait up to 30 ms longer than on a device that is awake.

A finger on the glass wakes the chip by itself (`hw/eegoreada4/touch.cpp`).
The touch controller keeps no report that a finger has come and gone, so the firmware must notice one of its pulses on GPIO9 while the finger is there.
The pulses are about 1 ms long and 18.5 ms apart, and a chip that looked at the pin only every 30 ms would miss most of them.
Only a level can wake the chip from light sleep, and an interrupt for a level would repeat for the whole of a pulse.
So the firmware lets the pin's high level wake the chip just before each sleep, and sets the pin back to interrupt at its rising edge just after.
The keys' timer, which is due as soon as the chip wakes, then has the touch task read the controller.
It does so too where a pulse began as the chip woke, whose edge the chip did not see.
The authors of the controller's program [woke an A4 Lite from light sleep](https://github.com/chromanaut/gslx680-lab/blob/v0.2.1/REVERSE_ENGINEERING.md#light-sleep-and-gpio9) with this pin, in a firmware that did nothing else.

A finger on the glass, a key that is down or changing, and the loading of the controller's program keep the chip awake, so the readings of a swipe, a drag, or a hold come as often as before.

While the chip sleeps, ESP-IDF switches its pins off, apart from those that the firmware keeps as they are:

- GPIO4, which keeps the board's power on.
  Without it, the device would switch itself off at its first light sleep.
- GPIO6, which gives a newer unit's card its power, and connects an older unit's battery to its divider.
- GPIO1 and GPIO2, the I2C bus.
- GPIO3, the touch controller's reset, which would lose the program.
- GPIO9, which wakes the chip.
- GPIO12, the front light's enable.
  The LM3630A keeps the light as it was set for as long as the line stays high, so the light stays on through light sleep and needs nothing else from the chip.
- The card's select, data-out, and clock lines.
- The panel's select, data-out, clock, data-or-command, and reset lines.

An input left on can restart the chip as it wakes, so the firmware switches the keys and GPIO11 off like the other pins, but keeps their pull-ups and pull-downs on.

The panel's controller makes the panel's voltages, and the application does not count as idle while the panel is busy, so the chip never sleeps during a refresh.

The loop asks at every turn whether USB power is present, and the port reads GPIO11 and asks the chip's USB unit.
The device then stays awake for as long as either shows USB power.
The USB unit has no clock while the chip sleeps, so a computer that is connected to a device with a full battery may go unnoticed; this has not been tried.
Switch the device off and on in that case: it stays awake for the first minute after each start, and for as long as it finds the computer.

## What the firmware does not drive

- A lowered clock when idle ([Light sleep while reading](#light-sleep-while-reading)).

## The startup report

After the line that names the firmware, it prints on the console what it found on the board (`SayEegoreadA4Board()`, `hw/eegoreada4/board.h`).
The lines that every board's report has (the addresses that answer, the clock, and the PSRAM) come from `hw/esp32/bring_up.h` and `hw/esp32/board_clock.h`.
It prints:

- which addresses answer on I2C;
- the clock's first sixteen registers as the firmware found them, and the time it keeps, or `not set`;
- the battery's voltage and charge, the gauge's version, and whether the battery is charging; on an older unit, only the voltage on GPIO10 and whether it is charging;
- whether the light's driver answers, for which the firmware raises the driver's enable pin for a moment; the light stays off;
- which keys are down;
- the levels of the two power pins;
- and the PSRAM, of which it writes and reads back a quarter of a megabyte.

The report distinguishes an older unit from a gauge that answered but failed to start, and says when a bus error left the gauge's presence uncertain.
If a read fails, the report marks just that reading as unavailable.
A charge of 0 percent is a reading.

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

In this report the clock has never been set: the top bit of its seconds register (0x89) reports that its voltage dropped, and its month is 0.

`bn-trace` shows the report among the console lines.
