# The panel and the buttons

To try a book, start with the [desktop walkthrough](../README.md#try-it-on-your-desktop).
For display testing, choose [scripted input and PNG output](#desktop-simulation) or [an interactive window](#a-window-on-the-desktop).
See [reader controls](book-viewer.md#controls) for page turns and menus.

## Hardware and the test pattern

Drawing code supplies one strip at a time through `core::Display` and keeps the data it needs to draw each strip (`core/display.h`).
The drawing code names the kind of refresh it wants, and keeps the picture unchanged until the panel reports that it has finished with it.
A picture that is produced as it is read or drawn, over many turns of the loop, makes its strips ready one at a time (`PanelPicture::StripReady()`), and the panel waits for each one.
On the X4, X3, Metalio E-Ink 4, and both Eegoread A4 models, the panel controller stores two full images in its own RAM.
`hw::PlanePanel` (`hw/plane_panel.h`, in `hw/panel`) writes each picture into them, as whole rows or as windows narrower than a row ("Windows of a plane", below), and starts the refreshes, through the controller's own interface (`hw/plane_controller.h`).
`hw/parts/ssd1677.h` drives the controller of the X4's panel and of the Metalio E-Ink 4's, an SSD1677.
Each of the two boards states its panel's wiring, the values that set it up, and its waveforms (`hw/x4/display.cpp`, `hw/metalio4/display.cpp`, [The Metalio E-Ink 4's panel](metalio4.md#the-panel)).
`hw/parts/uc82xx.h` drives the controllers of the X3's panel and of the Eegoread A4's, a UC8253 and a UC8279C, which are relatives.
Each of these two boards supplies its panel's wiring, the values that set it up, its waveforms, and the steps that its controller needs done differently (`hw/x3/display.cpp`, "The X3's panel", below; `hw/eegoreada4/display.cpp`, [The panel](eegoreada4.md#the-panel)).
The drivers of both kinds of controller send through one SPI link (`hw/parts/spi_panel_link.h`), which has the bus, the controller's pins, the buffer for data that DMA cannot read in place, and the interrupt of BUSY.
The [T5, PaperS3, and Metalio E-Ink 4 Plus](#panels-driven-by-the-processor) use `hw::LevelPanel` and keep both images in PSRAM.
One firmware runs on both the X4 and the X3: at startup it detects which of the two it is running on ([Which device](building.md#which-device)), and `hw/xteink` provides that device's panel.

Both panels use read-only tables built at compile time to convert a packed byte of pixels to the panel's levels.
A `PlanePanel` copies two-level pixels directly and looks up four- and sixteen-level pixels.
A `LevelPanel` copies four-level pixels directly and looks up two- and sixteen-level pixels.
Each panel saves 768 bytes of writable memory previously used for its tables.

The X4 and the X3 have seven buttons, wired the same way on both.
Six of them share two analog pins and cannot raise an interrupt, so `hw/xteink` reads them every 5 ms, debounces the readings, and turns them into events: pressed, released, held (`core/input.h`).
An event carries the time at which the hardware layer first saw the change.
Every board's input shares the timer, the queue of events, and the counts that the metrics report (`hw/esp32/polled_input.h`), and adds only what it reads.
A button that is already down when the first readings settle produces no event, not even its release, until it has been released: the Power button that starts or wakes the device is usually still down then, and its hold would otherwise put the device straight back to sleep.

The default application shows a test pattern with four pictures (`trials/pattern_viewer.h`).
The buttons control the pattern as follows.

| Button | What it does |
|---|---|
| Down, Right | Shows the next picture with a fast refresh |
| Up, Left | Shows the previous picture with a fast refresh |
| Confirm | Shows the same picture again with a half refresh |
| Back | Shows the same picture again with a full refresh |
| Power | Hold for 0.6 s to sleep on devices that support it ([Sleep](#sleep)) |

On a touch screen, tap the left third for the previous picture and anywhere else for the next.
Swipe down from the top edge and tap **Half refresh** or **Full refresh** to redraw the same picture.
The menu uses built-in lettering so it works even without a fonts image.
Tap **Back** at the top right or swipe right from the left edge to return to the picture.

The pattern viewer draws the pattern in the panel's own orientation, which on the X4 is the device turned a quarter-turn counterclockwise from its reading position.
The panel reports that orientation (`Display::ReadingTurn()`) to the code that draws a page in reading orientation and has to turn it into the panel's rows.

In place of the pattern, the application can show the drawings and pictures on the card ([Drawings and pictures on the panel](drawing-viewer.md)), a page of controls ([Controls](controls.md#the-controls-viewer)), or the books on the card ([The book viewer](book-viewer.md)).

The trace of a press follows it from the button to the panel:

```
task 1  hw/button_press button=5          the button going down, first reading to settled
task 0  reader/press_to_refresh button=5  from the button going down to the refresh being started
interrupts  hw/refresh_fast               the panel's own time
task 0  hw/picture_pass pass=3            the picture after, written ahead of the next press
```

The picture that a press requests is usually already in the controller's RAM, written there after the last refresh, so the press only has to start the refresh.

## Desktop simulation

The desktop simulates the panel even when you run without a window.
It works out what a real panel would show after each refresh, including the stale pixels that a fast refresh leaves if the two images are allowed to fall out of step.
A script presses the buttons.
The following example saves one PNG per refresh.
Without `--window` or `--run-ms`, the application starts and exits immediately.

```
BN_DISPLAY_OUT=panel BN_INPUT=4000:down,5000:down,6000:confirm \
  ./build/host/app/desktop/biblionaut-desktop --run-ms 9000
```

Open `panel-001.png` in an image viewer to inspect the first refresh.

- `BN_DISPLAY_OUT=prefix` saves what the panel shows at every refresh, as `prefix-001.png`, `prefix-002.png`, and so on.
- `BN_DISPLAY_GHOSTS=1` adds to those pictures the traces that earlier pictures leave ([Ghosts](#ghosts)), and saves them at 8 bits per pixel.
- `BN_INPUT` presses buttons: each entry is `milliseconds:button`, with an optional third field for how long the button is held (`5000:power:1500`).
  The buttons are `back`, `confirm`, `left`, `right`, `up`, `down`, and `power`.
  On a device with a touch panel, `touch/ACROSS/DOWN` in place of a button is a finger that lands on the page in reading orientation, ACROSS thousandths of the way across the page and DOWN thousandths of the way down it.
  It is a touch event there, as on the device (`4000:touch/800/500` is the next page in the book viewer, and Down in the test pattern), and a lift event there 80 ms later, or as many milliseconds later as a third field gives.
  A finger that lands before the first page is shown does nothing, as on a device ([Touches as the device starts](#touches-as-the-device-starts)).
  `drag/ACROSS/DOWN/ACROSS/DOWN` is a finger that lands at the first place and slides in a straight line to the second, where it lifts: a move event every 20 ms, the last of them at the second place when the finger lifts, 400 ms after it landed or as many milliseconds as a third field gives (`1000:drag/500/200/1000/200:300`).
- `BN_DISPLAY_SPEED=20` makes the simulated panel twenty times faster than a real one.
  A real panel's full refresh takes 3.6 s on an X4, 1.4 s on an X3, 0.9 s on a T5, 1.6 s on an A4, 1.5 s on an A4 Lite, and 0.9 s on a Metalio E-Ink 4.
- Set `BN_DEVICE` to `x4` (the default), `x3`, `t5`, `a4`, `a4lite`, or `metalio4`.
  The import check uses the memory budget of that device: the X4 and the X3 have no PSRAM, and the T5, both A4 models and the Metalio E-Ink 4 have 8 MB ([Import memory budgets](memory-budgets.md)).

The desktop profile (`hw/desktop/device_profile.h`) and the firmware select the same [device configuration](architecture.md) (`hw/devices.h`), with physical traits, refresh defaults, and workload settings.
The desktop profile also records which parts the simulator drives and how they behave.

- the panel's size and corner radius for layout;
- how long each kind of refresh takes, including any time spent switching the panel on and off;
- which way the panel is turned for reading;
- how many levels the panel shows;
- how strongly earlier pictures show through ([Ghosts](#ghosts));
- which buttons the device has, on which edges, and where along them, and whether four of them stand in a row below the page, which the reader's menu labels (`hw::HasButtonRow()`);
- whether a touch panel lies over the panel;
- whether the device has a front light, which on the desktop has one color, keeps the level it is set to, and lights nothing (`hw::SystemLight()`);
- whether the device has a vibration motor, which on the desktop keeps whether its buzz is on and buzzes nothing (`hw::SystemHaptics()`);
- whether the device has a [clock that keeps the date](wall-clock.md#on-the-desktop) (`hw::SystemWallClock()`);
- how much of a fonts image the device can map at once;
- how much PSRAM its heap provides.

The profile lists a button that is at more than one spot once for each spot.
Up and Down are at two spots each on the [Metalio E-Ink 4](metalio4.md#the-keys-and-the-touch-panel): the volume keys on its case, and the Previous and Next keys drawn on the glass below its page, where the profile also places Home, which is Back.
It is the same button whichever spot is pressed, and the window lights it at all of its spots.
The simulated panel and the window read everything they need from the profile.
The profile also specifies the kind of controller the panel has.
One kind holds two planes, under a `PlanePanel`, and the profile specifies how it keeps them, by swapping or by copying ("The panel's two planes", below).
The other kind holds levels, as the T5's does, under a `LevelPanel`.
There, a fast refresh drives only the pixels whose level in the new image differs from their level in the image shown, so a fast refresh made while the controller's image of what is shown differs from what the panel actually shows leaves the same stale pixels that it would leave on a T5.
The X4's times were measured on an X4, except the gray pass's, which is derived: the measured time of the pass and the switch-off after it, minus the switch-off's time.
The X3's times were measured on an X3 with this project's driver, except the gray pass's, which was timed separately from the driver, with the same LUTs.
The T5's times were measured on a T5 in the book viewer.
The [A4 and A4 Lite](eegoreada4.md#the-panel) use their own measured times with 18 frames for a fast refresh and 6 for the gray pass.
The two passes share one power-up.
The A4's half refresh time is an estimate from the Lite's, scaled by the ratio of their full refresh times.
The [Metalio E-Ink 4](metalio4.md#the-panel)'s times were measured on an E-Ink 4, each from a start with the voltages off.
Its gray pass was also measured with the voltages already on, and took 80 ms less, so the profile counts 80 ms for switching the voltages on and the rest of each measured time for the refresh.
The buttons' positions along the edges are approximate.
The number of grays is a property of each panel: the drawing code draws in 256 levels and dithers to as many levels as the panel shows.
All six simulated devices show four levels.
The X4, the X3, both A4 models and the Metalio E-Ink 4 reach them with a gray pass, and the T5 within a single refresh.
The simulated panel keeps a level for each pixel and shows the levels in the window.
It saves its picture at one bit per pixel while it shows only black and white, and at two bits per pixel once it shows grays.

### Ghosts

A fast refresh leaves a faint trace of the page before, and the traces grow from page to page until a half or a full refresh clears them.
The simulated panel works out these traces, its ghosts, beside the exact levels (`hw/desktop/panel_ghosts.h`).
The window shows them, and `BN_DISPLAY_GHOSTS` saves them.
Without either, the panel does not compute them, and every test compares exact levels.

| After | A pixel that | Its ghost |
|---|---|---|
| A fast refresh | became lighter | grows, by less each time, up to a limit |
| A fast refresh | stayed white | stays; on an X3, fades a little |
| A fast refresh | is black | stays, and shows when the pixel is white again |
| A gray pass | became gray, and was black on the page before | makes the gray darker |
| A half or a full refresh | is any color | goes |

The fourth row is why black text shows through a picture that is drawn over it.
The gray pass follows a fast refresh that draws every gray as black, and a pixel that was black already ends darker than one that has only just become black.
The T5 has no gray pass, so there a gray keeps only the first kind of trace.

The profile of each device states how strong its ghosts are, as parts of the pixel's gray (`GhostStrengths`):

- **After fast refreshes**, 3% for the first and at most 10%.
  Both are guesses, and the same for every device, because nobody has measured them.
- **On an X3**, each fast refresh removes 11% of a white pixel's trace, because its fast refresh also drives the pixels that stay white, for 2 frames where a changing pixel gets 18.
  The frames are the X3's, and that the trace fades in proportion is a guess.
- **A gray over black**, 13% on an A4 and 11% on an A4 Lite, from a photograph of patches on each ([The grays](eegoreada4.md#the-grays)), and their mean on the devices that nobody has measured.

So the simulated panel shows where ghosts fall, and not yet how strong they are on a given device: it cannot tell how many fast refreshes a page can stand before a half refresh.
It leaves out light marks inside black, streaks along the panel's lines, and the effect of temperature.

## A window on the desktop

A build configured with `BN_DESKTOP_WINDOW` adds a window to the desktop application.
With `--window`, the application draws the simulated device in that window, an X4 unless `BN_DEVICE` names another device.
The window shows the simulated panel as it would look at each moment, and the device's buttons around it.
The window uses SDL, which CMake fetches and builds for such a build (`third_party/sdl`); no other build includes SDL.
Install the Linux packages below before configuring on Linux.
The following commands build the application alone and show the test pattern.
To open an EPUB, follow the [desktop walkthrough](../README.md#try-it-on-your-desktop), which builds the reader and fonts together in `build/demo`.

```
cmake --preset window
cmake --build --preset window
./build/window/app/desktop/biblionaut-desktop --window
```

On macOS and Windows, SDL needs nothing more.
On Linux, SDL builds its drivers for X11 and Wayland, the two display systems a Linux desktop uses, from headers that come in separate packages.
If something is missing, SDL's configure step names what is missing and stops.
On Ubuntu 26.04, as in CI:

```
sudo apt install -y pkg-config libx11-dev libxext-dev libxrandr-dev libxcursor-dev \
  libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev wayland-protocols libegl-dev
```

If you install a package after configuring the build without it, configure again from scratch so that CMake finds it: `cmake --fresh --preset window`.

The window places the buttons where the device's profile puts them.
On an X4 held for reading, Back, Confirm, Left, and Right are in a row under the panel, and Power, Up, and Down run down the right edge (`hw/desktop/device_layout.h`).
An X3 has the same four buttons under its panel, Power on the top edge at the right, and one button on each side near the top: Up on the left edge, Down on the right.
A T5 has the two buttons that its firmware reads on its left edge near the bottom: BOOT, which acts as Right, above the user key, which acts as Left.
On both A4 models, Up and Down are near the top of the right edge, with Up above Down, and Power is near the right end of the top edge.
Clicking a button presses it, and holding the mouse button down holds it.
On the T5, A4, and A4 Lite, pressing the mouse button on the page is a finger that lands there, dragging the mouse slides it, and releasing the button lifts it, with the move events a device's finger has ([The buttons and touch](t5.md#the-buttons-and-touch)).
Dragged off the panel, the finger stays at the nearest place on it.
The keyboard presses the buttons too, for the buttons the device has:

| Key | Button |
|---|---|
| Left, Right, Up, Down | The buttons of those names |
| Page Up, Page Down | Up and Down, the two on the side |
| Return | Confirm |
| Escape, Backspace | Back |
| P | Power |

The window draws a button lit while the application treats it as down, whether a key, a click, or the `BN_INPUT` script pressed it.
R rotates the device between reading orientation, in which the window opens, and the panel's own orientation, a quarter-turn counterclockwise, in which `BN_DISPLAY_OUT` saves the picture.
G hides the [ghosts](#ghosts), and shows them again.
You can resize the window to any size, and the device keeps its aspect ratio.

A refresh takes as long as it would on a device, and the window animates it.
A full refresh shows the old picture inverted, then all black, then all white, each for a third of the refresh's time, and then the new picture.
A half refresh shows black, then white.
A fast refresh leaves the old picture on the window until the refresh ends.
This is not the panel's real sequence; it only shows which kind of refresh ran and how long it occupied the panel.
While a refresh runs, the window's title names it.
A page with grays takes two on most devices, a fast refresh and then the gray pass.
Once the refresh ends, the window shows what the simulation worked out, stale pixels and ghosts included.

Everything else works as it does without the window.
`BN_INPUT` presses buttons alongside the keyboard, `BN_DISPLAY_OUT` saves the pictures, `BN_DISPLAY_SPEED` speeds up the panel, and the checks run as usual.
Without `--run-ms`, the application runs until the window is closed.
The desktop timestamps a press from the moment SDL saw the key go down, so the trace times the press from there, as it times a press on a device from the button.
The application responds at the desktop's speed, many times faster than on an X4, so measuring its response time on a device needs that device and its trace.

The window build has one more test, `e2e.Window` (`ctest --preset window`).
The test runs the application twice with the same scripted presses, once with its window and once without.
The window runs on SDL's stand-in for a screen (the `dummy` video driver, which needs no screen).
The test checks that the panel received the same pictures both times.

## Front light shortcuts

The [T5 face button](t5.md#the-buttons-and-touch), [Metalio Menu button](metalio4plus.md#the-keys-and-the-touch-panel), and [A4 Home sensor](eegoreada4.md#touch) work the same way.
A short press opens the book menu as soon as you release the button.
Hold it for 0.6 s to [toggle the front light](book-menu.md#the-light) once, even with the menu open.
Releasing the button after a hold leaves the menu alone.

## Touches as the device starts

The hand that wakes a device often rests on its glass, and the input starts before the panel shows a page.
So the input ignores the glass until the application asks for touches (`core::Input::TakeTouches()`), which it does once, when the screen has shown something for a touch to act on (`Screen::ReadyForTouch()`):

- the first page of a book, or a note in place of one, but not the note that a chapter is being prepared;
- the library, or the warning about the memory card;
- nothing, because the panel failed: a touch then starts it again.

Until then a touch turns no page and buzzes nothing, whether it lands on the page or on a key drawn on the glass.
A finger already down as the application asks stays ignored until it lifts.
The keys on the case count from the start, so a page turned with one while the book opens still counts.
Each port passes what it reads from the glass through one `hw::TouchGate` (`hw/touch_gate.h`), and so does the desktop.

A light contact at the edge of the glass can disappear from a scan or two and come back.
So a finger has lifted only once the readings have shown none for 30 ms, or once nothing new has come for 100 ms (`hw::TouchContact`, `hw/touch_contact.h`).
Without that wait, each return would be another landing, with another page and another buzz.
A page turns as the finger lands, so the wait delays only what happens at the lift, such as a tap on the top edge.
The Eegoread A4's touch controller has a program of its own that decides when a finger has lifted ([Touch](eegoreada4.md#touch)).

`tests/unit/hw/touch_contact_test.cpp` follows a finger that flickers, and a hand on the glass through a start.
`tests/unit/hw/touch_gate_test.cpp` opens the gate from one thread while another follows a finger.
`tests/unit/reader/screen_switcher_test.cpp` checks when the screen is ready, and `e2e.BookViewer` that touches before the first page leave the book where it was.

## Sleep

On a device that can sleep and read its power key, Power held for 0.6 s puts the device to sleep (`core/power.h`), unless the storage check, the book check, the layout check, the pages check, the import check, or the power check is built in.
The application waits for the hold (`core::kHoldUs`, the same as for any button's hold), so that a bump of the button, in a bag or as the device is held, does not put the device to sleep.
The first five of these checks run again at each press of Power instead (see [Storage](storage.md), [Reading the books on a card](book-check.md), [Timing layout on a device](layout-check.md), [Timing pages on a device](pages-check.md), and [Importing books on a device](import-check.md)), and the power check keeps its record ([Power](power.md)).
The T5 and PaperS3 firmware cannot read the power key, so the [book menu](book-menu.md#its-lists) offers Sleep on battery.
While the device shows a book or the library, the application also puts the device to sleep by itself ten minutes after the last press or touch, unless USB power is present ([Power](power.md#sleep-when-nobody-uses-the-device)).
When the application begins putting the device to sleep, it turns off vibration for the rest of the run without changing the saved setting.
It waits for the refresh in progress to finish and puts the panel to sleep (`Display::Sleep()`).
The book viewer first shows the screen chosen for sleep, the book's cover, a band over the page, or a plain page, each with a line that says how to wake the device ([The book viewer](book-viewer.md#going-to-sleep)).
The panel switches off its drive voltages, puts its controller to sleep, and leaves the picture on the panel.
The application then sends the trace and puts the device to sleep.
Waking starts the application again.
The first message in the diagnostic stream reports how the device started.

The desktop's simulated devices, the X4, the T5, the PaperS3, the Metalio E-Ink 4 Plus, the Eegoread A4, and the Metalio E-Ink 4 can sleep ([The Metalio E-Ink 4 Plus](metalio4plus.md#power), [The Eegoread A4 and A4 Lite](eegoreada4.md#power), [The Metalio E-Ink 4](metalio4.md#power)).
On the X3, `Power::CanSleep()` returns false.
The X4, the T5, the PaperS3, the Eegoread A4, and the Metalio E-Ink 4 sleep by switching off ([Power](power.md)), so the stream reports a power-on start when they wake.
Press Power briefly on the PaperS3 and hold it on the others.
The Metalio E-Ink 4 Plus wakes by restarting its chip, so the stream reports a software restart.

The desktop simulates sleep.
While awake, the simulator ignores Power on a device whose power controller alone reads the key, such as the T5.
Choose Sleep in the book menu on that device.
Sleep ends the run, and the selected wake gesture on Power starts a new run from deep sleep.
The window, keyboard, and `BN_INPUT` all use that gesture, a hold of 0.6 s or a press as shown in the console.
The new run ignores the rest of the waking press, even if a script keeps the key down.
In between, the desktop ignores every other button, and the window's title shows that the device is asleep.
The desktop keeps what a device would lose while asleep: the panel's simulation, the presses still to come in the script, and the counters in the metrics, which continue from where they were.

```
BN_SERIAL_OUT=capture.bin BN_DISPLAY_SPEED=20 BN_INPUT=400:down,1000:power,2000:power,2600:down \
  ./build/host/app/desktop/biblionaut-desktop --run-ms 3200
./build/host/tools/trace/bn-trace capture.bin
```

Its output includes:

```
=== boot 1: 0.1.0-dev+4f85335 (stream protocol 3), started by power on ===
[     1.009856] task 0  hw/panel_power_off  12.631 ms
[     1.001023] task 0  reader/press_to_sleep  21.469 ms
=== boot 2: 0.1.0-dev+4f85335 (stream protocol 3), started by waking from deep sleep ===
[     2.006892] task 0  hw/refresh_full power_off_after=0  187.639 ms
```

`reader/press_to_sleep` spans the time from the press of Power to the moment the application puts the device to sleep.
Where the application put the device to sleep by itself, the span begins when the application decided to.
The second run shows its first picture with a full refresh, as the test pattern does at every start.
The X4 shows the first page of a book or of the library with a half refresh when it wakes, because its full refresh takes 3.6 to 4.7 s and its half refresh 1.6 s (measured on the device).
A full refresh loads the waveform for the temperature that the panel's sensor reads, and its time varies from one start to another; a half refresh always loads the waveform for the same temperature.
A run after a crash, a watchdog's reset, or a computer's reset still begins with a full refresh, because the run before may have ended in the middle of one (`core::EndedInOrder()`).
The other devices keep the full refresh at every start: theirs take 1.6 s or less.
The end-to-end test `e2e.PowerSleep` makes this run and checks the two runs in the trace.
It also checks that the panel received four pictures in order: the first picture, the next picture (which the Down press steps to), the first picture again on waking, and the next picture again.

## Panels driven by the processor

The [T5](t5.md#the-panel), [PaperS3](papers3.md#the-panel), and [Metalio E-Ink 4 Plus](metalio4plus.md#the-panel) have no panel controller chip.
Their firmware uses [S3PanelController](../hw/s3panel/panel_controller.h), an implementation of `hw::LevelController`, under [LevelPanel](../hw/include/hw/level_panel.h).
Each board supplies its pins, orientation, power sequence, and panel settings (`S3PanelShape`).
See the board guides for the build switches and precautions before flashing a device.

The controller keeps the current and next images in PSRAM at two bits per pixel, enough for four gray levels.
`LevelPanel` requests each strip once and writes each pixel to the next image at the nearest of four levels.
When it knows what the panel shows, it can prepare the next image before the reader asks to show it (`Display::Prepare()`).
Once preparation finishes, `Show()` can start the refresh immediately.
If `Show()` arrives earlier, `LevelPanel` continues from the strip it reached, for any refresh mode.
If the caller uses `Display::Abandon()`, the panel stops preparing the image and rewrites it in full if requested again.

### Refreshing the panel

The loop [hands both images to the refresh task](architecture.md#sharing-work-between-tasks) on core 1.
The loop leaves the images untouched until the task returns them.
This task runs independently of the optional [job executor](architecture.md#the-job-executor).
The task powers the panel, sends the frames, disables the drivers, and releases the panel lines.
On success it copies the next image over the current one.
It returns both images with the result and wakes the loop.
`Busy()` stays true until the task returns the images.

[LevelPhasesFor](../hw/panel/level_frames.cpp) selects a sequence of tables that map each pixel's old and new levels to a drive toward black, toward white, or neither.
To draw the new image, all three panels use four frames to drive pixels destined for black or gray toward black and pixels destined for white toward white.
They then drive the grays toward white for the number of frames in the table.
The light gray count includes the frames that both grays receive.

| Panel | Pixels | Time per row | Dark gray | Light gray | White, fast | Total frames for fast / half / full |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| ED047TC1 on the T5 and PaperS3 | 960 × 540 | 50 us | 1 | 2 | 8 | 8 / 14 / 26 |
| E0470A14-AF on the Metalio E-Ink 4 Plus | 1216 × 684 | 40 us | 1 | 2 | 6 | 6 / 14 / 26 |

The grays were measured on the [T5](t5.md#the-grays) and the [E-Ink 4 Plus](metalio4plus.md#the-grays), and not on the PaperS3.
A fast refresh drives only changed pixels, and drives those becoming white for the frames in the White column, which include the first four.
It needs an accurate current image because it leaves unchanged pixels alone.
A half refresh first drives every pixel toward black for four frames and then toward white for four.
A full refresh uses ten frames in each direction.
Both then draw the new image across the whole panel.
After `Start()` or an inexact refresh, `LevelPanel` upgrades a fast request to a half refresh until an exact half or full refresh establishes the current image.
[Frame tests](../tests/unit/hw/level_frames_test.cpp) check the three modes against a model of pixel transitions.

### Row timing and bus failures

During a refresh the LCD bus interrupt runs on core 0 so it cannot interrupt the task timing the gate clock on core 1.
While the panel drives one row, the controller starts sending the next row and prepares the codes for the row after that ([ClockFrame](../hw/include/hw/frame_clock.h)).
Two lookups in 256-byte tables give the codes for four pixels, using pairs of pixels from both images.

Two trace counters distinguish a missed drive deadline from a transfer problem.

- `hw/panel_late_rows` counts rows that stayed driven past their deadline while the controller started a transfer or prepared codes.
  A longer drive can move those pixels further toward black or white.
  At trace level 3 the controller samples the clock before waiting for the deadline, updates the totals after lowering the gate clock, and reports [timing details](x4-responsiveness.md#layout-during-refresh) once per refresh.
- `hw/panel_rows_lost` reports refused transfers and waits that expired before the bus confirmed a row had shifted in.
  The driver counts one timeout per millisecond of waiting, even when the same transfer holds up the bus.
  The source driver may reuse the preceding row's codes.
  The trace omits this counter when it is zero.

With one to eight timeouts and no other failure, the controller reports the refresh as sent but inexact (`LastSent()` and `LastExact()`).
A refused transfer or a ninth timeout stops the refresh immediately.
Sending the remaining frames could drive more rows with the wrong codes.
If power or bus startup fails, the transfer fails, or the controller refuses or never finishes a refresh, `LevelPanel` reports `Display::Failed()` and stops showing pictures until `Start()`.
It never marks a failed picture as shown.

If the bus stalls, the drivers switch off within a calculated 9.5 ms, allowing nine 1 ms waits and up to 52 us between waits.
The gate clock stays low during each wait, so no row is driven then.
The firmware allows another 2 ms for outstanding transfers before releasing the lines.
On boards with a TPS65185 it then starts power-down.
[Refresh tests](../tests/unit/hw/panel_refresh_test.cpp) check the timing bounds with a simulated bus.

ESP-IDF can wait indefinitely when accepting a third row or freeing the bus.
To avoid blocking with the voltages up, [S3PanelBus](../hw/s3panel/panel_bus.cpp) limits outstanding rows to two and retains the bus if a transfer is still pending at shutdown.
It makes the lines inputs so the LCD unit cannot drive unpowered logic.
The chip has only one LCD unit.
[DrivePanel](../hw/s3panel/drive_panel.h) calls `S3PanelBus::Reclaim()` before applying power for a refresh, [T5 first light](t5.md#first-light), or [VCOM measurement](metalio4plus.md#measuring-vcom).
If the outstanding transfer has finished, the firmware frees the bus.
Otherwise it leaves the voltages off until the transfer completes or the device restarts.

### Panel power and completion

The [board supply](../hw/s3panel/panel_supply.h) determines when power can fall relative to the bus lines.
The PaperS3 switches off its high voltages and logic while the lines are still driven.
The T5 and Metalio E-Ink 4 Plus release the lines before switching off the TPS65185 that powers the logic.
The refresh task can return the images to the loop before the rails fall on these two boards.
The loop can then write the next image, but the next refresh waits for power-down before bringing the rails up again.
If a T5's expander does not accept the change that [switches the panel's drivers off](t5.md#first-light), the firmware drives the lines low instead and releases them after power-down succeeds.
`hw/panel_power_on` and `hw/panel_power_off` time these steps on the refresh task.

The [TPS65185 driver](../hw/parts/tps65185.cpp) attempts power-down even if startup failed partway.
It tries up to five times per line, 1 ms apart, then continues to the next line.
It waits up to 400 ms for the rails to fall only if the expander accepted the command to lower them.
If the expander fails to put the chip to sleep, the refresh task keeps the processor awake and logs `hw/panel_power_stuck`.
The task retries every second and before handling a new request.
It cannot start a refresh until power-down succeeds.
On a retry, the driver lowers all three lines in one write.
The falling edge of WAKEUP makes the chip lower the rails in its own order before it sleeps (TPS65185 datasheet, 8.4.4.6).
Before sleep, the controller asks the task to try up to five more times, 100 ms apart.
If power remains on, `LevelPanel` reports failure.
[Power sequence tests](../tests/unit/hw/panel_power_order_test.cpp) check the order of writes and pin changes on each board.
The refresh tests also exercise power-down retries.

### Crashes during a refresh

The T5 and Metalio E-Ink 4 Plus use I2C expanders whose outputs survive a processor reset.
If the panel may be powered, the crash handler tries to lower the outputs before it saves the [crash report](diagnostics.md#crash-reports).
It [drives the I2C pins directly](../hw/esp32/bare_i2c_pins.h) because the normal driver takes locks and waits for interrupts.
The write takes about 1 ms when the expander answers and at most about 20 ms even if the lines are stuck.
A [desktop test](../tests/unit/hw/bare_i2c_test.cpp) interrupts a transfer after each line change and checks that the handler's write still reaches the expander without raising any output.

Resets that bypass the crash handler can leave the rails up until the firmware detects the board again.
These include the reset button, a USB reset, a brownout, and a hardware watchdog reset.
The PaperS3 uses processor pins for power, and a reset of the whole chip releases them.
A crash restarts only the processor and leaves those pins at their levels, so the [PaperS3's crash handler](papers3.md#the-panel) lowers them before it saves the report.

## The panel's two planes

The panel's controller keeps two images, and a fast refresh works from both: the new image, and the old image that the refresh changes from.
What a refresh leaves in the two depends on the controller, and each port reports which of two ways its panel keeps them (`hw::PlaneController::PlanesKept()`):

- **Swapping**, as the X4's controller does.
  The two planes swap roles by themselves after every fast refresh, and go back to their original roles when the panel's drive voltages are switched off.
  Planes read back from an X4 show that this rule holds for fast refreshes alone.
  When a half or full refresh is among the refreshes before the switch-off, or a gray pass follows a fast refresh, the planes read back from the X4 after the switch-off do not match this rule.
  What the controller does in that case is not known.
  The Metalio E-Ink 4's controller, of the same kind, swaps its planes once the driver sends it the option that the X4's panel has stored ([The panel](metalio4.md#the-panel)).
- **Copying**, as the X3's and the Eegoread A4's controllers do.
  Every refresh copies the new image into the old, so both planes hold what the panel shows, and switching the voltages off changes neither.
  On the X3, a fast refresh after the driver writes only the new image clears the previous picture completely, and a fast refresh does that only when the old image holds that picture.
  The A4 Lite's panel showed the same.

`hw/plane_controller.h` describes both ways, and what each requires of the code that drives the planes.
`hw::PlanePanel` follows them, so that no drawing code needs to know them.
It tracks which of the controller's two memories is the new-image plane, what each memory holds, and what the panel shows.
A fast refresh is correct only if the old-image plane holds what the panel shows; where it does not, `PlanePanel` turns a requested fast refresh into a half refresh.
Once a picture is shown and the voltages are off, `PlanePanel` requests the picture again and writes it into the old-image plane if that plane may not hold it.
It does this in two cases:

- on a panel that swaps, after every switch-off, because `PlanePanel` then treats what either plane holds as unknown, and it also rewrites any picture written ahead;
- on any panel, after a gray pass.

Until then, the code that drew the picture keeps it (`Display::Holding()`), or releases it sooner (`Display::Abandon()`), as the viewers do when a press requests something else.
After such a release, the panel lets a refresh in progress finish, but skips the picture's grays and the rewrite of the old-image plane, and shows the next picture with a half refresh where a fast refresh would not be correct.
On a panel that copies, a picture whose grays are skipped before the panel has written any of them is still in both planes, so the panel does not write it again, and a fast refresh of the next picture is correct.
The drawing code can have a picture written ahead of time (`Display::Prepare()`), as the pattern viewer does with the next picture, so that a refresh of it starts immediately; the panel tracks whether that picture is still where it was written.
If the drawing code abandons a picture that is being written ahead (`Display::Abandon()`), the panel stops writing it and accepts the next picture immediately.
If the panel had written any of it, the plane then holds unknown contents.
The panel writes the picture again in full if it is shown.
If the drawing code shows the picture while the panel is still writing it ahead, the panel accepts it although it is busy (`Display::Show()`).
The panel continues writing from the strip it had reached, and starts the refresh after the last strip.
A refresh of any kind needs the picture only in the new-image plane: a half or full refresh ignores the old-image plane, and a fast one needs it to hold what the panel shows.
`PlanePanel` writes a picture into both planes in one case: before a half or full refresh, on a panel that swaps, when the caller asks for the voltages to stay up after the picture is shown.
Such a refresh leaves the old-image plane as it was, and a fast refresh may follow before a switch-off has `PlanePanel` write that plane again.
In that case the panel also writes in full a picture that it had written ahead.
Only the pattern viewer keeps the voltages up in this way.
The simulated panel keeps its planes the way its device's controller does, so the tests catch a mistake here.

A controller can stop answering: it never begins a refresh, its BUSY line never reports the end of one, or it rejects a write.
`PlanePanel` waits 31 seconds for a refresh or a switch-off, a second longer than any driver waits for a refresh (`hw::kLongestBusyUs`), and then treats the operation as failed (`Display::Failed()`).
Every controller's driver also checks that the controller begins each refresh, each gray pass, and each switch-off.
A controller that works shows that on its BUSY line as it begins the command: an X4 raises the line within 2 ms at each step of its set-up, and an X3 lowers it within microseconds of the command to switch the voltages off.
One that has no power, or is asleep, leaves the line as it was.
If BUSY has not shown the start after 20 ms, the driver of the X4, the Metalio E-Ink 4, or the X3 reports that the operation did not start, and `PlanePanel` fails at once.
The Eegoread A4's driver makes the check in its own way, because its interrupt for the end of a BUSY period fires as a refresh begins ([The Eegoread A4's panel](eegoreada4.md#the-panel)).
Nothing but the start of BUSY counts for this check, so it never rejects a refresh for being slow.
The driver of the X4, the E-Ink 4, or the X3 goes on as soon as the line shows the start, while the controller is already at work, so the check does not lengthen a refresh.
The test of the X4's and the E-Ink 4's driver (`tests/unit/hw/ssd1677_test.cpp`) runs the driver on the desktop against a simulated controller, with stand-ins for the part of ESP-IDF that the driver calls (`tests/support/esp_idf/`).
The test of the X3's driver (`tests/unit/hw/x3_display_test.cpp`) does the same with the stand-ins in `tests/support/panel_idf/`.
The SPI link has a test of its own (`tests/unit/hw/spi_panel_link_test.cpp`), which covers a set-up that fails and is tried again, a transfer that fails, and both levels of BUSY.
On the X3 and the Eegoread A4, the driver sends some commands after the refresh has started.
If it cannot send one of them, or the controller does not begin one, it reports the failure through `PlaneController::Failed()` as soon as `Busy()` returns false.
`PlanePanel` also treats a rejected sleep command as a failure.
Each failure leaves a trace record, `hw/panel_failed`, whose `step` is what the controller was to do (`PlanePanel::Step`): 0 start, 1 accept rows into a plane, 2 make the refresh that shows a picture, 3 make the gray pass, 4 switch the drive voltages off, 5 sleep.
A panel that has failed has stopped its controller (`PlaneController::Stop()`): the driver pulses the controller's reset line, which reaches a controller that accepts no command, and ends the refresh.
Otherwise the drive voltages would stay on for as long as the device has power, because nothing else switches them off.
The X3's controller disables every function on a reset and releases its outputs, as its datasheet states.
The X4's datasheet does not say what a reset does to the drive voltages, and the driver takes them to be off after one, as it does when it starts the panel.
Measured on an X4: a reset a second into a full refresh ends the refresh, the BUSY line falls within a millisecond of the pulse, and the panel then starts and refreshes as it does at any other time.
Nothing has measured the X4's drive voltages after a reset, and nothing has stopped an X3's controller in the middle of a refresh.
The panel then shows nothing more until the code that drives it starts it again (`Display::Start()`), and it shows the first picture after that with a half or full refresh, because the panel may be left showing part of a picture.
The book viewer starts it again at the next press, and shows its page again with a full refresh ([The book viewer](book-viewer.md)).
Starting the X4's panel waits at most a second for each of its three steps, a soft reset and the filling of each plane with white, which together take 66 ms on an X4, as measured on the device.
The start fails if the controller is still busy after one of them, so that a start never keeps a turn of the loop past the watchdog's five seconds, even for a controller that a reset does not bring back.

A firmware built with `-DBN_PLANE_CHECK=ON` checks this on a device (on the desktop, set `BN_PLANE_CHECK`).
Whenever the panel is at rest after something has changed its planes, the check reads both planes back and compares them with what `hw::PlanePanel` believes they hold, and logs the result to the trace:

```
hw/new_plane_held held=1
hw/old_plane_held held=1
```

1 marks a plane that held what it should, 0 one that did not, and 2 one whose contents were unknown, as after a write that was abandoned partway through.
For a plane that did not hold what it should, or whose contents were unknown, a second line reports which of the following the plane did hold (`hw/new_plane_found`, `hw/old_plane_found`):

- 2: what the other plane should hold, as if the two had swapped roles;
- 3: the picture last shown, in black and white;
- 4: the marks of the dark grays of the last gray pass;
- 5: the marks of every gray of the last gray pass;
- 6: white;
- 7: the picture last written ahead;
- 0: none of these.

On the desktop's X4, at the pattern viewer's first switch-off, `PlanePanel` has written the old-image plane again, and the new-image plane has unknown contents.
The check finds that the new-image plane holds the next picture, written ahead, which `PlanePanel` then writes again:

```
hw/new_plane_held held=2
hw/new_plane_found found=7
hw/old_plane_held held=1
```

`PlanePanel` tracks what a plane should hold as a sum over its bytes and their positions, and the check sums a plane that it reads back the same way, so the check works for any picture, not only the pattern's.
The metrics count the readings and how many planes did not hold what they should:

```
plane_checks=11 planes_unexpected=0
```

Reading the planes back takes about a second on the X4, about 20 rows at a time.
Showing or preparing a picture postpones it, and it starts again the next time the panel is at rest.
The first time the check reads anything, it also records the controller's status byte and display options (`hw/panel_status`, `hw/panel_options`).

```
tools/idf --device x4 -DBN_PLANE_CHECK=ON build flash
./build/host/tools/trace/bn-trace | tee planes.log
tools/idf --device x4 -DBN_PLANE_CHECK=OFF build flash     # back to the normal firmware
```

The X3's driver does not read its planes back, so on an X3 the check reports that once, with a `hw/planes_unreadable` instant, and reads nothing more.

## Windows of a plane

Besides whole rows, the driver can write a plane one window at a time (`hw::PlaneController::WriteWindow()`): a range of rows, and in each of them a run of whole bytes, leaving the rest of the plane unchanged.
On a panel that is turned a quarter-turn, as the X4's is, a picture's rows run down the panel's columns, so eight of the picture's rows, in the order they arrive, form a window one byte wide and as tall as the panel.
When the driver writes a picture this way, it needs no copy of the whole panel.

A firmware built with `-DBN_WINDOW_CHECK=ON` checks on a device that the controller accepts such windows, and times them.
At startup, before the application runs, the check fills each plane with a pattern by whole rows, by windows one byte wide and as tall as the panel, and by windows of eight rows, and does each twice.
Then it writes eight windows of odd sizes, at odd places, over a plane that is already filled.
After each fill, and once after the eight odd windows, it reads the plane back and reports whether every byte is correct.
On the X4:

```
window check: a panel of 800 by 480, 100 bytes per row
window check: new plane, whole rows: correct, written in 14230 us
window check: new plane, columns one byte wide: correct, written in 31226 us
window check: new plane, eight rows at a time: correct, written in 23048 us
window check: new plane, odd windows over whole rows: correct, written in 2622 us
window check: old plane, whole rows: correct, written in 14179 us
window check: old plane, columns one byte wide: correct, written in 31180 us
window check: old plane, eight rows at a time: correct, written in 23041 us
window check: old plane, odd windows over whole rows: correct, written in 2613 us
window check: windows outside the panel, or with the wrong number of bytes, rejected
window check: done
```

(The output above leaves out the second round of each.)
A window costs 0.15 to 0.17 ms more than sending its bytes as part of whole rows, for the commands that set up the window: a plane written as 100 columns takes 31 ms, against 14 ms in whole rows.
The times include generating the pattern, which costs the same in each.

```
tools/idf --device x4 -DBN_WINDOW_CHECK=ON build flash
./build/host/tools/trace/bn-trace --seconds 20 | grep 'window check'
tools/idf --device x4 -DBN_WINDOW_CHECK=OFF build flash     # back to the normal firmware
```

The check reads the panel's size, so it runs on the X3 too, but there it does not read the planes back.
On the X3, it reports for each write that the write was accepted and how long it took, and nothing about whether the plane is correct.
It still checks that windows outside the panel, or not filled exactly, are rejected.

## Grays

The X4's panel shows black and white, and two grays between them after a gray pass (`hw::PlaneController::StartGrayRefresh()`).
The drawing code passes a picture in its four levels, and `hw::PlanePanel` requests the picture twice.
First, `PlanePanel` shows the picture with a full or half refresh, with each of its gray pixels black.
Then it writes the two planes to mark the grays: the old-image plane marks every gray pixel, and the new-image plane marks the dark ones.
The gray pass drives the marked pixels from black toward white: a little for a dark gray, more for a light one.
The gray pass leaves pixels that are not marked as they are.
For the pass, the driver loads the controller with a waveform (LUT) in place of the panel's own, together with the drive voltages to run it at: the OpenX4 SDK's own gray table (`THIRD_PARTY.md`).
The next full or half refresh loads the panel's own waveform again, shows black and white, and leaves no trace of the grays.
The Metalio E-Ink 4's panel has the same controller, and its gray pass runs a table of its own at the same voltages ([The grays](metalio4.md#the-grays)).
A panel that shows no grays rejects the gray pass.
The desktop's X4 handles the pass as the X4 does, moving the marked pixels one or two levels toward white.
On [panels driven by the processor](#panels-driven-by-the-processor), one refresh includes the grays.

A firmware built with `-DBN_GRAY_CHECK=ON` shows, at startup, a test picture to inspect by eye, at the panel's size.
The picture holds four patches of the four levels, a ramp from black to white dithered to the four levels, and the same ramp dithered to black and white.
The check shows the picture in black and white, then runs the gray pass and holds the picture for 30 seconds.
Next it shows large squares with a half refresh, in which any gray left behind would be visible.
Last, it shows the picture again, keeping the drive voltages up from the half refresh to the gray pass.
The check logs each step to the console: a write or a refresh once it has finished, with how long it took, and a hold as it begins.
On the X4:

```
gray check: a full refresh to white took 3719 ms
gray check: the picture, with the drive voltages off between the refreshes
gray check: black and white written in 290 ms
gray check: the half refresh took 1709 ms
gray check: in black and white, with every gray shown as black; held 5 s
gray check: the gray planes written in 581 ms
gray check: the gray pass took 288 ms
gray check: LOOK NOW: four patches, black to white; the four-level ramp should look smoother than the two-level one; held 30 s
gray check: the squares written in 300 ms
gray check: the half refresh took 1709 ms
gray check: LOOK NOW: large squares; any trace of the patches or the ramps is grays that the refresh did not clear; held 15 s
gray check: the picture, with the drive voltages on from one refresh to the next
gray check: black and white written in 290 ms
gray check: the half refresh took 1569 ms
gray check: in black and white, with every gray shown as black; held 5 s
gray check: the gray planes written in 581 ms
gray check: the gray pass took 208 ms
gray check: LOOK NOW: four patches, black to white; the four-level ramp should look smoother than the two-level one; held 30 s
gray check: done
```

Seen by eye on the X4's panel, the four patches show four levels, the four-level ramp is the smoother, the squares show no trace of the grays, and the second showing looks the same as the first.
The gray pass, with the switch-off after it, takes 208 ms when the drive voltages are already up, and 288 ms when it has to bring them up.
Most of the writing time is the check generating its picture one pixel at a time.

```
tools/idf --device x4 -DBN_GRAY_CHECK=ON build flash
./build/host/tools/trace/bn-trace --seconds 150 | grep 'gray check'
tools/idf --device x4 -DBN_GRAY_CHECK=OFF build flash     # back to the normal firmware
```

## The X3's panel

The X3's panel is 792 by 528, and its controller is a UC8253, a different kind of controller from the X4's SSD1677.
Its driver is the one that the Eegoread A4 uses (`hw/parts/uc82xx.h`), with the X3's values and waveforms in `hw/x3`.
The firmware drives it through the same interface; the differences lie below that interface.

- **It has no built-in waveform.**
  Immediately before each refresh, the driver loads a waveform: a bank of five LUTs, one for the common electrode (VCOM) and one for each of the four ways the two planes can mark a pixel (`hw/x3/waveforms.h`).
  The LUTs are the OpenX4 SDK's (`THIRD_PARTY.md`).
  The SDK states that it took the full and half refreshes' LUTs from Xteink's own firmware for the X3 and the fast refresh's LUT from papyrix-reader, and that it wrote the gray pass's LUT itself.
- **Every refresh copies the new image into the old,** so the controller keeps its planes by copying ("The panel's two planes", above).
- **Separate commands switch the drive voltages on and off.**
  So a refresh is a sequence of BUSY periods, during each of which the controller holds BUSY low while it works:
  - the voltages switched on, if they are off;
  - the refresh;
  - the voltages switched off, if the caller requested that.

  The driver sends the first command immediately, and each following one when `Busy()` finds the previous one finished.
  The trace shows each: `hw/panel_power_on`, the refresh, and `hw/panel_power_off`.

  If the voltages are already on, the controller answers the command that switches them on with no BUSY period at all.
  So the driver does not report a failure when none begins after that command: it sends the refresh 20 ms later, and that shows whether the controller answers.
- **A full refresh is two refreshes.**
  The full LUT drives a pixel according to both planes, so it is correct only when the old-image plane holds what the panel shows.
  That is not the case after the caller has written the old-image plane, after a gray pass, or after `Start()`.
  The half LUT drives a pixel according to the new-image plane alone.
  So a full refresh begins with the half LUT (`hw/refresh_full_first`), which leaves the panel showing the new image and, through the copy, both planes holding it.
  The refresh with the full LUT follows (`hw/refresh_full`).
- **Its rows run the opposite way across the panel from the X4's.**
  The driver sends them in reverse, row y to the controller's row 527 − y, so that the panel is turned for reading as the X4's is.
  Whole rows and windows alike go through the controller's partial window, last row first.
- **A write ends without "data stop" (11h).**
  If the driver sends it after a window of the new-image plane and then the same window of the old-image plane, the controller holds BUSY low for over a second with the voltages off, and rejects the next write.
  The driver's set-up sends it only after whole planes, where it does no harm.
  Each write still waits, for at most a second, for BUSY to go high before it returns.
- **The gray pass assigns each of the SDK's gray LUTs to the pixels that the interface marks for it.**
  Starting from black, the SDK's LUT for (old 0, new 1) makes a light gray, and its LUT for (1, 1) makes a dark gray.
  The interface marks a light gray as (1, 0) and a dark gray as (1, 1), so the driver assigns the light gray's LUT to (1, 0), and the LUT that drives nothing to the other two.
  `PlanePanel` writes the planes for the X3 as it does for the X4.
- **The SPI bus runs at 26.7 MHz**, the chip's 80 MHz divided by three: the fastest clock below 40 MHz, at which the controller accepts nothing.
- **The driver does not read its planes back.**
  Whether the controller can return them is not known.

The times below were measured on an X3 with this driver, each from its own span in the trace: a BUSY period, or `hw/panel_write` for the band's write.
The gray check runs the gray pass before the trace begins, so the trace does not time it.
Its time was measured separately from the driver, with the same LUTs:

| Step | Time |
|---|---|
| Drive voltages switched on | 126 ms |
| A full refresh, its two parts | 456 and 929 ms |
| A half refresh | 456 ms |
| A fast refresh | 379 ms |
| The gray pass | 226 ms |
| Drive voltages switched off | 51 ms |
| Writing a band of 80 whole rows | 2.7 ms |

A full refresh takes 1.4 s, against the X4's 3.6 s, and a half refresh 0.46 s, against 1.6 s.
The desktop's X3 uses the same times (`hw/desktop/device_profile.cpp`).
