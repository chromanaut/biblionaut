# The panel and the buttons

This document explains how the firmware drives an e-ink panel, how it reads the buttons and the touch panel, and how the desktop application simulates them.
To try a book, start with the [desktop walkthrough](../README.md#try-it-on-your-desktop).

## How a picture reaches the panel

In this document, a *picture* is an image of the whole screen, not an image in a book.
An e-ink panel keeps its picture without power.
To change the picture, the firmware starts a *refresh*, which takes from a fraction of a second to a few seconds (`core::RefreshMode`):

- **A full refresh** drives every pixel through black and white.
  It is slow and it flashes, but it leaves no trace of earlier pictures.
- **A half refresh** is a shorter form of the full refresh, and leaves almost no trace.
- **A fast refresh** drives the pixels that change, and on some panels briefly others.
  It does not flash, but it leaves faint traces of earlier pictures, *ghosts*, which the next half or full refresh clears.

Drawing code gives `core::Display` (`core/display.h`) a picture one strip at a time, so the device needs no full-screen buffer.
Every strip and panel is a multiple of eight pixels wide (`core::PanelPicture`).
The code must keep the picture unchanged until `Display::Holding()` returns false.

Two classes implement `core::Display`:

| Panel | Class | Driver |
|---|---|---|
| X4, Metalio E-Ink 4 | `hw::PlanePanel` | `hw/parts/ssd1677.h` |
| X3, Eegoread A4, and A4 Lite | `hw::PlanePanel` | `hw/parts/uc82xx.h` |
| T5, PaperS3, Metalio E-Ink 4 Plus | `hw::LevelPanel` | `hw/s3panel/panel_controller.h` |

`PlanePanel` is for a panel with a controller chip, which keeps two images of one bit per pixel ([The panel's two planes](#the-panels-two-planes)).
`LevelPanel` is for a panel without one, for which the processor keeps two images of four levels in PSRAM ([Panels driven by the processor](#panels-driven-by-the-processor)).
Each board supplies the wiring, the set-up values, and the *waveforms*: the sequences of voltages with which a refresh drives each pixel.

## The buttons

Six of the seven buttons of the X4 and the X3 share two analog pins and cannot raise an interrupt.
So a timer reads the buttons every few milliseconds (`PolledInput::kReadPeriodUs`), debounces the readings, and queues events: pressed, released, and held (`core/input.h`).
An event carries the time of the first reading that showed the change.
Every board's input uses this timer and queue (`hw/esp32/polled_input.h`), and adds the code that reads its own keys and touch panel.

The input ignores a button that is already down at the start until the reader releases it.
Otherwise the press of Power that wakes the device could put it back to sleep.

## The test pattern

Without a build switch, the application shows a test pattern of four pictures (`trials/pattern_viewer.h`).
Down and Right show the next picture with a fast refresh, and Up and Left the previous one.
Confirm shows the same picture again with a half refresh, and Back with a full refresh.

On a touch screen, tap the left third for the previous picture and anywhere else for the next.
Swipe down from the top edge for a menu with the half and full refreshes.

The pattern appears in the panel's own orientation, which on the X4 is a quarter-turn from the reading position (`Display::ReadingTurn()`).

## Desktop simulation

The desktop application computes what a real panel would show after each refresh, including the stale pixels that a fast refresh leaves if the controller's old image is wrong.

This example scripts three presses and saves one PNG per refresh:

```
BN_DISPLAY_OUT=panel BN_INPUT=4000:down,5000:down,6000:confirm \
  ./build/host/app/desktop/biblionaut-desktop --run-ms 9000
```

Without `--window` or `--run-ms`, the application starts and exits immediately.

- `BN_DEVICE` selects the device: `x4` (the default), `x3`, `t5`, `a4`, `a4lite`, or `metalio4`.
- `BN_DISPLAY_OUT=prefix` saves the panel's picture at every refresh, as `prefix-001.png` and so on.
- `BN_DISPLAY_GHOSTS=1` adds [ghosts](#ghosts) to those pictures, and saves them at 8 bits per pixel.
- `BN_DISPLAY_SPEED=20` makes the simulated panel twenty times faster than a real one.
- `BN_INPUT` scripts presses and touches, separated by commas.
  Each entry begins with its time in milliseconds after the start:

| Entry | Action |
|---|---|
| `5000:down` | Presses a button for 80 ms |
| `5000:power:1500` | Holds a button for 1,500 ms |
| `4000:touch/800/500` | Touches the page, and lifts 80 ms later |
| `1000:drag/500/200/1000/200:300` | Slides a finger from one place to another in 300 ms (400 ms by default) |

The buttons are `back`, `confirm`, `left`, `right`, `up`, `down`, and `power`.
A place is two numbers, in thousandths of the page in reading orientation: across from the left, and down from the top.
Touches work only on a device with a touch panel, and do nothing before the first page appears ([Touches as the device starts](#touches-as-the-device-starts)).

A profile (`hw/desktop/device_profile.h`) describes each simulated device.

### Ghosts

The simulated panel computes the [ghosts](#how-a-picture-reaches-the-panel) of fast refreshes separately from the exact levels (`hw/desktop/panel_ghosts.h`).
The window and `BN_DISPLAY_GHOSTS` show them, and the tests compare exact levels without them.
A [gray pass](#grays) also leaves a gray darker over a pixel that was black on the previous page, so black text shows through a book's picture on the next page.

Most strengths are guesses (`GhostStrengths`), so the simulation shows where ghosts fall, not how strong they are.
Do not use it to decide how often a page needs a half refresh.

## A window on the desktop

A build configured with `BN_DESKTOP_WINDOW` can show the simulated device in a window.
The build downloads SDL for it (`third_party/sdl`).
These commands build the application alone and show the test pattern:

```
cmake --preset window
cmake --build --preset window
./build/window/app/desktop/biblionaut-desktop --window
```

On Linux, SDL also needs the headers of X11 and Wayland.
On Ubuntu 26.04, install the packages that CI installs:

```
sudo apt install -y pkg-config libx11-dev libxext-dev libxrandr-dev libxcursor-dev \
  libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev wayland-protocols libegl-dev
```

If you install a package after you configure, run `cmake --fresh --preset window`.

Click a button to press it, or keep the mouse button down to hold it.
On a device with a touch panel, the mouse is a finger on the page: press to touch, drag to slide, and release to lift.
The keyboard presses the buttons that the device has:

| Key | Button |
|---|---|
| Left, Right, Up, Down | The buttons of those names |
| Page Up, Page Down | Up and Down, the two on the side |
| Return | Confirm |
| Escape, Backspace | Back |
| P | Power |

R rotates the device between reading orientation and the panel's own orientation, and G hides or shows the [ghosts](#ghosts).

A refresh takes as long as on a device, and the window's title names the kind of refresh.
The flashes that it shows are not a panel's real sequence.

The environment variables above work with the window too.
The desktop is many times faster than an X4, so measure response times on a device.

`e2e.Window` (`ctest --preset window`) checks that the panel receives the same pictures with and without the window.

## Front light shortcuts

The [T5's face button](t5.md#the-buttons-and-touch), the [Metalio E-Ink 4 Plus's Menu button](metalio4plus.md#the-keys-and-the-touch-panel), and the [A4's Home sensor](eegoreada4.md#touch) work in the same way (`hw/menu_light_key.h`).
A short press opens the book menu when the reader releases the button.
A hold of 0.6 s [toggles the front light](book-menu.md#the-light) once, even with the menu open, and releasing the button then does nothing.
On a device without a light, a hold also opens the menu on release.

## Touches as the device starts

The hand that wakes a device often rests on its glass, and the input starts before the panel shows a page.
So the input ignores the glass until the application calls `core::Input::TakeTouches()`.
The application calls it once, when the reader can see what they touch (`Screen::ReadyForTouch()`).
The note that a chapter is being prepared does not count as a page.
If the panel failed, the application also calls it, because a touch then starts the panel again.

Until then, a touch on the page or on a drawn key turns no page and causes no buzz.
The input also ignores a finger that is already down at the call, until it lifts.
The keys on the case work from the start, but the viewer ignores [early page turns](screen-input.md#early-presses).
Each port, and the desktop, passes what it reads from the glass through an `hw::TouchGate` (`hw/touch_gate.h`).

A light contact can disappear from a reading or two and return, and each return would otherwise turn another page.
So `hw::TouchContact` (`hw/touch_contact.h`) reports a lift only after the readings have shown no finger for `kLiftUs`, or nothing new for `kLostUs`.
It reports a landing immediately, so the wait delays only the actions that need the lift.
On the Eegoread A4, a program in the touch controller makes this decision ([Touch](eegoreada4.md#touch)).

## Sleep

The reader holds Power for 0.6 s (`core::kHoldUs`) to put the device to sleep.
A shorter press does nothing, because the button is easy to bump in a bag.
The firmware of the T5 and the PaperS3 cannot read the power key, so their menus offer [Sleep](settings.md#the-devices-settings-in-a-menu), which works only on battery.
The application also [puts an unused device to sleep](power.md#sleep-when-nobody-uses-the-device).
The X3 cannot sleep (`Power::CanSleep()`).
In a firmware with any device check but the power check, a press of Power starts the check again instead ([Firmwares that check one thing](building.md#firmwares-that-check-one-thing)).

Before the device sleeps, the application waits for the refresh in progress, and the book viewer shows the [screen chosen for sleep](book-viewer.md#going-to-sleep).
`Display::Sleep()` then switches the panel's drive voltages off and puts its controller to sleep, and the panel keeps its picture.
Last, the application sends the rest of the trace and calls `Power::Sleep()` ([Power](power.md)).

The first refresh after a start is a full refresh.
On the X4, the book viewer and the library use a half refresh instead, because the X4's full refresh can take more than twice as long.
The X4 also begins with a full refresh if the previous run may have ended in the middle of a refresh, such as after a crash (`core::EndedInOrder()`).

On the desktop, sleep ends one run of the application, and the device's wake gesture on Power starts another.
The other buttons do nothing during sleep.
`e2e.PowerSleep` scripts a sleep and a wake.

## Panels driven by the processor

The [T5](t5.md#the-panel), the [PaperS3](papers3.md#the-panel), and the [Metalio E-Ink 4 Plus](metalio4plus.md#the-panel) have no panel controller chip.
[S3PanelController](../hw/s3panel/panel_controller.h) implements `hw::LevelController` for them, under [LevelPanel](../hw/include/hw/level_panel.h).
Each board supplies its pins, its power sequence, and its panel's settings (`S3PanelShape`).
Read the board's guide for its build switches and precautions before you flash a device.

`S3PanelController` keeps two images at two bits per pixel: the image shown, and the next image.
`LevelPanel` requests each strip of a picture once, and writes it into the next image at the nearest of four levels.

### Refreshing the panel

A refresh is a number of *frames*.
In each frame, the processor sends a two-bit code for every pixel: toward black, toward white, or neither ([drive_codes.h](../hw/include/hw/drive_codes.h)).
[LevelPhasesFor](../hw/include/hw/level_frames.h) chooses the codes from each pixel's old and new level, so one refresh also shows the grays.

- **A fast refresh** drives only the pixels whose level changes, so it needs an accurate image of what the panel shows.
- **A half or a full refresh** first drives every pixel to black and then to white, and then draws the new image.

To make a gray, a refresh drives the pixel to black, and then toward white for one or two frames.
Each panel has its own frame counts (`LevelFrameCounts`), measured on the [T5](t5.md#the-grays) and the [E-Ink 4 Plus](metalio4plus.md#the-grays).
The PaperS3 uses the T5's counts, which nobody has checked on a PaperS3.

After `Start()`, and after a refresh in which the bus sent some rows late, `LevelPanel` replaces a fast refresh with a half refresh.

A task on core 1 makes the refresh ([Sharing work between tasks](architecture.md#sharing-work-between-tasks)).
The loop gives it both images, and does not touch them until the task returns them (`Busy()`).
The task switches the panel's power on, sends the frames, and switches the panel's drivers off.

### Row timing and bus failures

The time for which the panel drives a row determines how far its pixels move toward black or white, so each row must end on time.
While the panel drives one row, the task sends the next row and makes the codes for the row after that ([ClockFrame](../hw/include/hw/frame_clock.h)).

Two trace counters report faults:

- **`hw/panel_late_rows`** counts the rows that the panel drove for too long, because the task was still sending or making a row.
  Their pixels can be too dark or too light.
- **`hw/panel_rows_lost`** counts the rows that the bus refused, and the waits of 1 ms that ended before the bus had sent a row.
  The panel may have shown the previous row's codes in their place.

After up to eight such waits (`S3PanelBus::kMostLateShifts`), the controller reports the refresh as sent but not exact (`LastExact()`).
A ninth wait, or a refused row, stops the refresh, because every further row could drive pixels with the wrong codes.
`LevelPanel` then reports `Display::Failed()` and shows nothing more until `Start()`.

If the bus stalls, the panel's drivers switch off within 9.5 ms: nine waits of 1 ms, and the time between them.
The gate clock is low during each wait, so the panel drives no row.

ESP-IDF's bus driver can wait without a limit for a row that never finishes, which would leave the voltages on.
[S3PanelBus](../hw/s3panel/panel_bus.h) therefore never calls the driver when the driver would wait.
If a row is still outstanding a further 2 ms after the end of a refresh, `S3PanelBus` does not free the bus.
It also makes the panel's pins inputs, so that they cannot drive a panel without power.
Code that drives such a panel must go through [DrivePanel](../hw/s3panel/drive_panel.h), which calls `S3PanelBus::Reclaim()` before it raises any voltage.
Until the outstanding row finishes, `Reclaim()` fails and the voltages stay off.

### Panel power and completion

Each board's [PanelSupply](../hw/s3panel/panel_supply.h) raises and lowers the panel's voltages, in the order that its circuit needs relative to the bus lines:

- The PaperS3 switches off its high voltages and its logic supply while the lines are still driven.
- The T5 and the Metalio E-Ink 4 Plus release the lines first, and then switch off the TPS65185, the power chip that supplies the logic.
  The task returns the images before the voltages have fallen, so the loop can already write the next image.
  The next refresh waits until the voltages are down.
- If the T5's expander refuses to [switch the panel's drivers off](t5.md#the-panels-voltages), the firmware holds the lines low, and releases them only after the power is down.

The high voltages must not stay on, so the [TPS65185's driver](../hw/parts/tps65185.cpp) lowers them even if only part of the start succeeded.
It tries each line of the expander several times (`kLowerTries`).
If it still fails:

- The refresh task logs `hw/panel_power_stuck`, keeps the processor awake, and tries again every second and before each request.
  It starts no refresh until the power is down.
- Before sleep, the controller makes the task try up to five times.
  If the power is still on, `LevelPanel` reports a failure.

### Crashes during a refresh

The T5 and the Metalio E-Ink 4 Plus switch the panel's power through an I2C expander, which keeps its outputs when the processor restarts.
So if the panel may have power, the crash handler tries to lower those outputs before it saves the [crash report](diagnostics.md#crash-reports).
It [drives the I2C pins directly](../hw/esp32/bare_i2c_pins.h), because ESP-IDF's driver takes locks and waits for interrupts.

The crash handler does not run after the reset button, a USB reset, a brownout, or a hardware watchdog reset.
The voltages can then stay on until the firmware detects the board again.

The PaperS3 switches its panel's power with pins of the processor.
A reset of the whole chip releases them, but a crash restarts only the processor, so the [PaperS3's crash handler](papers3.md#crashes-during-a-refresh) lowers them.

The tests are `level_panel_test.cpp`, `level_frames_test.cpp`, `panel_refresh_test.cpp`, `panel_power_order_test.cpp`, and `bare_i2c_test.cpp` in `tests/unit/hw/`.

## The panel's two planes

A panel's controller chip keeps two images, called *planes*: the new image, and the old image.
A fast refresh drives the pixels that differ between them, so it is correct only if the old-image plane holds what the panel shows.

Controllers differ in what a refresh leaves in the planes (`hw::PlaneController::PlanesKept()`):

- **Swapping** (the X4 and the Metalio E-Ink 4).
  After a fast refresh, the two planes swap roles.
  When the drive voltages switch off, the planes return to the roles that they had when the voltages came on.
  After a half refresh, a full refresh, or a gray pass, the planes of an X4 do not follow this rule, and nobody knows the rule that they follow.
- **Copying** (the X3 and the Eegoread A4 and A4 Lite).
  Every refresh copies the new image into the old-image plane, and switching the voltages off changes neither plane.

`hw::PlanePanel` tracks what each plane holds, so the drawing code does not need to know about planes:

- **A fast refresh becomes a half refresh** if the old-image plane may not hold what the panel shows.
- **A refresh needs the picture in the new-image plane only.**
  The exception is a half or full refresh on a panel that swaps, after which the voltages stay on.
  A fast refresh may follow it, so `PlanePanel` writes both planes.
- **After the voltages switch off, `PlanePanel` writes the picture into the old-image plane again** if that plane may not hold it.
  The plane may not hold the picture on a panel that swaps, or after a gray pass on any panel.
  Until `PlanePanel` has written it, the drawing code must keep the picture, or release it with `Display::Abandon()`.
- **Releasing a picture causes no errors, but can lower its quality.**
  `PlanePanel` skips the picture's grays and does not write the old-image plane again, so the next picture may need a half refresh.
- **`PlanePanel` can write a picture ahead** into the new-image plane (`Display::Prepare()`).
  On a panel that swaps, switching the voltages off loses that picture, and the pattern viewer prepares it again.
- **On the X4, a queued page turn keeps the voltages on** for a moment after a fast refresh (`Display::HurryForTurn()`, `RefreshPolicy::turnWaitUs`), so that the next page can also use a fast refresh.

### When a controller fails

A controller can reject a write, never begin a refresh, or never end one.

- **Beginning.**
  A controller that has no power, or is asleep, does not change its BUSY line when it receives a command.
  If BUSY does not change within 20 ms, the driver reports that the operation did not start.
  The Eegoread A4's driver [checks in another way](eegoreada4.md#the-panel).
- **Ending.**
  `PlanePanel` waits one second longer for the end of a refresh than any driver does (`hw::kLongestBusyUs`).

After a failure, `PlanePanel` logs `hw/panel_failed` with the step that failed, and calls `PlaneController::Stop()`.
`Stop()` pulses the controller's reset line, because a stuck controller accepts no command.
Without the reset, the drive voltages would stay on while the device has power.

The X3's datasheet states that a reset releases the controller's outputs, but nobody has tried it in the middle of a refresh.
The X4's datasheet does not state what a reset does to the drive voltages, and nobody has measured them.
A reset during an X4's full refresh did end the refresh.

The display accepts no picture until the book viewer or the library calls `Display::Start()` at the next press ([Panel recovery](panel-recovery.md)).
The next picture then needs a half or full refresh.

`tests/unit/hw/plane_panel_test.cpp` tests `PlanePanel`, and the drivers' tests beside it use simulated controllers.

### The plane check

A firmware built with `-DBN_PLANE_CHECK=ON` compares the planes with what `PlanePanel` expects.
On the desktop, set `BN_PLANE_CHECK` for the same check.

```
tools/idf --device x4 -DBN_PLANE_CHECK=ON build flash
./build/host/tools/trace/bn-trace | tee planes.log
tools/idf --device x4 -DBN_PLANE_CHECK=OFF build flash     # back to the normal firmware
```

Whenever the panel is at rest after something has changed the planes, the check reads both back and logs `hw/new_plane_held` and `hw/old_plane_held`.
`held` is 1 if the plane held what it should, 0 if it did not, and 2 if `PlanePanel` did not know what it should hold.
For 0 and 2, `hw/new_plane_found` or `hw/old_plane_found` identifies the other known picture that the plane held (`hw/trace_ids.h` lists the numbers).
The metric `planes_unexpected` counts the planes whose `held` was 0.

A reading takes about a second on the X4, and a new picture postpones it.
The driver of the X3 and the A4 cannot read the planes, so for them the check logs `hw/planes_unreadable` once and stops.

## Windows of a plane

`hw::PlaneController::WriteWindow()` writes a rectangle of a plane, in whole bytes across, and leaves the rest of the plane unchanged.
On a panel mounted a quarter-turn from the reading position, such as the X4's, eight rows of a page make a window one byte wide and as tall as the panel.
So `PlanePanel` can write such a page as the viewer draws it, without a copy of the whole screen.

A firmware built with `-DBN_WINDOW_CHECK=ON` checks at startup that the controller accepts such windows, and times them.
Build and flash it like [the plane check](#the-plane-check), and look for `window check` in the stream.
The check fills each plane in several ways, reads it back, and logs a line for each.
The X3's driver cannot read the planes, so the check reports only the time of each accepted write.

## Grays

A controller with two planes shows two grays between black and white with a second refresh, the *gray pass* (`hw::PlaneController::StartGrayRefresh()`).

1. `PlanePanel` shows the picture with every gray as black.
2. It requests the picture again and marks the grays in the planes: every gray in the old-image plane, and the dark grays in the new-image plane.
3. The gray pass drives the marked pixels from black toward white, a little for a dark gray and more for a light gray.

The driver loads a waveform for the pass: on the X4, the OpenX4 SDK's gray table (`THIRD_PARTY.md`).
The [Metalio E-Ink 4](metalio4.md#the-grays) has its own table.

A firmware built with `-DBN_GRAY_CHECK=ON` shows a test picture at startup, for a person to inspect.
Build and flash it like [the plane check](#the-plane-check).
The check holds each stage on the panel, and logs what to look for in lines that begin with `gray check`.
It shows the picture twice, with the drive voltages off and on before the gray pass, and both should look the same.

## The X3's panel

The X3's panel is 792 by 528 pixels, and its controller is a UC8253.
Its values and waveforms are in `hw/x3`.
The controller differs from the X4's in these ways:

- **It has no built-in waveform.**
  Before each refresh, the driver sends one from the OpenX4 SDK's tables (`hw/x3/waveforms.h`, `THIRD_PARTY.md`).
- **It switches the drive voltages on and off by separate commands.**
  So a refresh has up to three BUSY periods: voltages on, refresh, voltages off.
  `Busy()` sends each command after the previous one has finished.
- **A full refresh is two refreshes.**
  The full waveform is correct only if the old-image plane holds what the panel shows, which is not certain before a full refresh.
  So the driver begins with the half waveform (`hw/refresh_full_first`), which depends on the new-image plane alone.
  After that refresh, both planes hold what the panel shows.
- **Its rows run in the opposite direction to the X4's.**
  The driver sends row y to the controller's row 527 − y, so that both panels have the same `ReadingTurn()`.
- **The driver assigns the SDK's gray tables to different pixels than the SDK does.**
  `PlanePanel` can therefore mark the grays as it does for the X4 (`kGrayBank` in `hw/x3/display.cpp`).
- **It does not work at the X4's SPI clock of 40 MHz**, so its clock is slower.
