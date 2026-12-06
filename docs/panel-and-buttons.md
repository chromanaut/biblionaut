# The panel and the buttons

Whatever draws gives the panel a picture a strip at a time, as the panel asks for it, and keeps nothing of it but what it draws from (`core/display.h`): the firmware keeps no copy of the screen.
It says what kind of refresh it wants, and keeps the picture as it is until the panel says it is done with it.
A picture made as it is read or drawn, over many turns of the loop, has its strips ready one at a time (`PanelPicture::StripReady()`), and the panel waits for each.
The panel's controller keeps two full images in its own memory, and `hw::PlanePanel` (`hw/plane_panel.h`, in `hw/panel`) writes each picture into them, as whole rows or as windows narrower than them ("Windows of a plane", below), and makes the refreshes, through the controller's own interface (`hw/plane_controller.h`).
`hw/x4` drives the X4's controller, and `hw/x3` the X3's ("The X3's panel", below).
The T5's panel has no controller, and the firmware is one for it, in a firmware built for it to be ([The panel](t5.md#the-panel)): the picture shown and the next kept in PSRAM in four levels, every frame of a refresh sent by the processor, each pixel driven from its level in the one to its level in the other.
So the T5's is a panel of another kind, `hw::LevelPanel` (`hw/level_panel.h`, in `hw/panel`), over that controller (`hw/level_controller.h`): it asks for a picture's strips once, writes them into the next image in four levels, and shows the picture, grays and all, by one refresh.
One firmware runs on both: it finds at start which of the two it is in ([Which device](building.md#which-device)), and `hw/xteink` gives the panel of that one.

The devices have seven buttons, wired alike on both.
Six of them share two analogue pins and cannot raise an interrupt, so `hw/xteink` reads them every 5 ms and turns the readings into events: pressed, released, held (`core/input.h`).
An event carries the time the change was first seen.

Until there are pages to show, the application shows a test pattern and the buttons step through its four pictures (`reader/pattern_viewer.h`):

| Button | What it does |
|---|---|
| Down, Right | The next picture, by a fast refresh |
| Up, Left | The previous picture, by a fast refresh |
| Confirm | The same picture again, by a half refresh |
| Back | The same picture again, by a full refresh |
| Power | Puts the device to sleep, where it can sleep (see Sleep, below) |

The pattern is in the panel's own orientation, which on the X4 is with the device turned a quarter-turn anticlockwise from the way a book is read.
The panel says which way that is (`Display::ReadingTurn()`), for whatever draws a page the way it is read and has to turn it into the panel's rows.

In place of the pattern, the application can show the drawings and pictures on the card ([Drawings and pictures on the panel](drawing-viewer.md)), or text set in a fonts image's faces ([Trying faces on the panel](text-viewer.md)).

The trace of a press runs from the button to the panel:

```
task 1  hw/button_press button=5          the button going down, first reading to settled
task 0  reader/press_to_refresh button=5  from the button going down to the refresh being started
interrupts  hw/refresh_fast               the panel's own time
task 0  hw/picture_pass pass=3            the picture after, written ahead of the next press
```

The picture a press asks for is usually in the panel already, written there after the last refresh, so the press has only to start the refresh.

On the desktop a simulation stands in for the panel, working out what a real one would show after each refresh, including the stale pixels a fast refresh leaves if the two images are allowed to fall out of step.
Buttons are scripted.
Four environment variables control them:

```
BN_DISPLAY_OUT=panel BN_INPUT=4000:down,5000:down,6000:confirm \
  ./build/host/app/desktop/biblionaut-desktop --run-ms 9000
open panel-001.png          # one picture per refresh
```

- `BN_DISPLAY_OUT=prefix` saves what the panel shows at every refresh, as `prefix-001.png`, `prefix-002.png` and so on.
- `BN_INPUT` presses buttons: `milliseconds:button`, with an optional third field for how long the button is held (`5000:power:1500`).
  The buttons are `back`, `confirm`, `left`, `right`, `up`, `down` and `power`.
  On a device with a touch panel, `touch/ACROSS/DOWN` in place of a button is a finger on the page as it is read, ACROSS and DOWN thousandths of the way across it and down it, which presses the button it stands for there (`4000:touch/800/500` is Down, the page after).
- `BN_DISPLAY_SPEED=20` makes the simulated panel twenty times quicker than a real one, which takes 3.6 s over a full refresh.
- `BN_DEVICE` names the device simulated: `x4`, which is what is simulated without it, `x3` or `t5`.
  The import check takes the budget of the memory that device has: the X4 and the X3 have no PSRAM, and the T5 8 MB ([What a device gives an import](memory-budgets.md)).

What the desktop simulates of a device is described once, in a profile (`hw/desktop/device_profile.h`): the panel's size, how long it takes over each kind of refresh and over switching off, which way the panel is turned to be read, how many levels the panel shows, which buttons the device has, on which edges and where along them, whether a touch panel lies over the panel, how much of a fonts image it can map at once, and how much PSRAM its heap gives.
A button wired to more than one spot, as Up and Down are where a device has them on both sides, is listed once for each: it is the same button whichever is pressed, and is lit at all of them.
The simulated panel and the window take everything they need from it.
It also says which kind of controller the panel has: one of two planes, under a `PlanePanel`, and how it keeps them, swapping or copying ("The panel's two planes", below); or one of levels, as the T5's, under a `LevelPanel`, where a fast refresh drives only the pixels whose level the image shown does not already have, so that one made while that image is not what the panel shows leaves the same stale pixels it would on a T5.
Each device's times are as measured on one, the X3's with its driver and the T5's in the book viewer, and the buttons' places along the edges are drawn near enough.
A panel's grays are its own business: the drawing code draws in 256 and dithers to as many as a panel shows, which on the X4, the X3 and the T5 is four, by a gray pass on the first two and in the one refresh on the T5.
The simulated panel keeps a level for each pixel and shows them in the window; it saves its picture at one bit a pixel while it shows only black and white, and at two once it shows grays.

## A window on the desktop

A build configured with `BN_DESKTOP_WINDOW` gives the desktop application a window.
Run with `--window`, it draws the device simulated there, an X4 unless `BN_DEVICE` names another: the simulated panel as it would look at each moment, and the device's buttons around it.
The window is made with SDL, which CMake then fetches and builds (`third_party/sdl`); no other build has it.
The `window` preset is such a build, of the application alone:

```
cmake --preset window
cmake --build --preset window
./build/window/app/desktop/biblionaut-desktop --window
```

On macOS and Windows, SDL needs nothing more.
On Linux it makes its drivers for X11 and Wayland, the two ways a Linux desktop shows windows, from headers that come in packages of their own; if one is missing, SDL's configure says which, and stops.
On Ubuntu 24.04, as in CI:

```
sudo apt install -y pkg-config libx11-dev libxext-dev libxrandr-dev libxcursor-dev \
  libxi-dev libxss-dev libxtst-dev libxkbcommon-dev libwayland-dev wayland-protocols libegl-dev
```

A package installed after the build was configured without it is found by configuring again from the start: `cmake --fresh --preset window`.

The buttons are where the device's profile puts them.
On an X4 held for reading, that is Back, Confirm, Left and Right in a row under the panel, and Power, Up and Down down the right edge (`hw/desktop/device_layout.h`).
An X3 has the same four under its panel, Power on the top edge at its right, and one button on each side toward the top: Up on the left edge, Down on the right.
A T5 has the two buttons its firmware reads on its left edge toward the bottom: BOOT, which is Right, above the user key, which is Left.
Clicking one presses it, and holding the mouse down holds it.
On a device with a touch panel, as the T5 has, the mouse held down on the page is a finger there, holding the button it stands for until the mouse is let go ([The buttons and touch](t5.md#the-buttons-and-touch)); the desktop has no light, so one on the band across the top holds nothing.
The keys press them too, those the device has:

| Key | Button |
|---|---|
| Left, Right, Up, Down | The buttons of those names |
| Page Up, Page Down | Up and Down, the two on the side |
| Return | Confirm |
| Escape, Backspace | Back |
| P | Power |

A button is drawn lit while the application has been told that it is down, by a key, a click or `BN_INPUT`'s script.
R turns the device between the way a book is read, which is how the window opens, and the panel's own way, a quarter-turn anticlockwise, which is how `BN_DISPLAY_OUT` saves the picture.
The window can be made any size, and the device keeps its shape.

A refresh takes as long as it would on a device, and the window shows it going.
A full refresh shows the old picture black for white, then all black, then all white, for a third of its time each, and then the new picture.
A half refresh shows black, then white.
A fast refresh leaves the old picture until it is over.
That is not the panel's own sequence, only enough to show which kind of refresh was made and how long it kept the panel.
While it lasts, the window's title names it.
What the window shows once it is over is what the simulation worked out, stale pixels and all.

Everything else is as it is without the window.
`BN_INPUT` presses buttons alongside the keyboard, `BN_DISPLAY_OUT` saves the pictures, `BN_DISPLAY_SPEED` quickens the panel, and the checks run as they do.
Without `--run-ms`, the application runs until the window is closed.
A press is dated from when SDL saw the key go down, so the trace times it from there, as it times a press on a device from the button.
How quickly the application answers is the desktop's, which is many times quicker than an X4's: that takes a device and its trace.

The window build has one more test, `e2e.Window` (`ctest --preset window`).
It runs the application twice with the same scripted presses, with its window and without, the window on SDL's stand-in for a screen (the `dummy` video driver, which needs none), and checks that the panel was given the same pictures both times.

## Sleep

Power puts the device to sleep, where the device can sleep (`core/power.h`), unless the storage check, the book check, the layout check, the pages check, the import check or the power check is built in: the first five run again at each press of Power instead (see [Storage](storage.md), [Timing layout on a device](layout-check.md), [Timing pages on a device](pages-check.md) and [Importing books on a device](import-check.md)), and the power check keeps its record ([Power](power.md)).
The refresh in progress is allowed to finish, the panel's voltages are switched off and its controller put to sleep, with the picture left on it, the trace is sent, and then the device is put to sleep.
Waking is a new start: the application begins again as it does when power comes on, and the stream's hello says it was started by waking from deep sleep.

No device can sleep yet.
On the X4 Power leaves it awake: which of its pins can wake it, and what of it has to be switched off first for it to draw little, have not been found out.

The desktop simulates it.
Once the device has been put to sleep, the run is over, as it would be on a device, and the next press of Power, from the window, the keyboard or `BN_INPUT`, begins a new run, woken from deep sleep.
In between, every other button is passed over, and the window's title says the device is asleep.
What a device would lose in its sleep, the desktop keeps: the panel's simulation, the presses still to come in the script, and the counters in the metrics, which go on from where they were.

```
BN_SERIAL_OUT=capture.bin BN_DISPLAY_SPEED=20 BN_INPUT=400:down,1000:power,2000:power,2600:down \
  ./build/host/app/desktop/biblionaut-desktop --run-ms 3200
./build/host/tools/trace/bn-trace capture.bin
```

Among what it prints:

```
=== boot 1: 0.1.0-dev+4f85335 (stream protocol 3), started by power on ===
[     1.009856] task 0  hw/panel_power_off  12.631 ms
[     1.001023] task 0  reader/press_to_sleep  21.469 ms
=== boot 2: 0.1.0-dev+4f85335 (stream protocol 3), started by waking from deep sleep ===
[     2.006892] task 0  hw/refresh_full power_off_after=0  187.639 ms
```

`reader/press_to_sleep` runs from Power going down to the device being put to sleep.
The second run shows its first picture by a full refresh, as any start does.
The end-to-end test `e2e.PowerSleep` makes this run and checks the two runs in the trace, and that the panel was given the first picture, the step, the first picture again on waking, and the step again.

## The panel's two planes

The panel's controller keeps two images, and a fast refresh works from both: the new image, and the old one it is to change from.
What a refresh leaves in them is the controller's own, and each port says which of two ways its panel has (`hw::PlaneController::PlanesKept()`):

- **Swapping**, as the X4's controller does.
  The two change places by themselves after every fast refresh, and go back to their first places when the panel's drive voltages are switched off.
  This was found by reading the planes back out of a device.
  It holds for fast refreshes alone: with a half or full refresh among them, or a gray pass after one, the X4's planes were read back after the switch-off where this does not put them, and what the controller does then is not known.
- **Copying**, as the X3's controller does.
  Every refresh copies the new image into the old, so both hold what the panel shows, and switching the voltages off changes neither.
  This was found by what its refreshes drew: a fast refresh that was given only a new image cleared the picture before it completely, as it does only when the old image holds that picture.

`hw/plane_controller.h` sets out both, and what each asks of whatever drives the planes.
`hw::PlanePanel` follows them, so that nothing that draws needs to know them: it keeps track of which of the controller's memories is the new-image plane, what each holds, and what the panel shows.
A fast refresh is right only if the old-image plane holds what the panel shows, and where it does not, a fast refresh asked for is made a half one.
Once a picture is shown and the voltages are off, the panel takes the picture again and writes it into the old-image plane if that may not hold it: on a panel that swaps, after every switch-off, what either plane then holds being taken not to be known, and a picture written ahead is written again; on any, after a gray pass.
Until then whoever drew the picture keeps it (`Display::Holding()`), or lets go of it sooner (`Display::Abandon()`), as the viewers do when a press asks for something else: a refresh under way is let finish, its grays and its being written again are left undone, and the next picture is shown by a half refresh where a fast one would not be right.
A picture can be written ahead of time (`Display::Prepare()`), as the pattern viewer writes the next one, so that a fast refresh of it starts at once; the panel knows whether it is still where it was written.
One being written ahead is written no further once it is abandoned (`Display::Abandon()`), and the panel takes the next picture at once; the plane it was being written into then holds nothing known, and the picture is written again in full if it is shown.
The simulated panel keeps its planes the way its device's do, so a mistake here shows in the tests.

A firmware built with `-DBN_PLANE_CHECK=ON` checks this on a device (on the desktop, set `BN_PLANE_CHECK`).
Whenever the panel is at rest after something has changed its planes, both are read back and checked against what `hw::PlanePanel` believes they hold, and the trace says what was found:

```
hw/new_plane_held held=1
hw/old_plane_held held=1
```

1 is a plane that held what it should, 0 one that did not, and 2 one whose contents were not known, as after a picture given up part of the way through.
Of a plane that did not hold what it should, or whose contents were not known, a second line says which of the other things it could hold it held (`hw/new_plane_found`, `hw/old_plane_found`): 2 what the other plane should hold, as if the two had changed places; 3 the picture last shown, in black and white; 4 the marks of the dark grays of the last gray pass, and 5 its marks of every gray; 6 white; 7 the picture last written ahead; 0 none of these.
On the desktop's X4, at the pattern viewer's first switch-off, the old-image plane written again and the new-image plane, not known, found to hold the next picture written ahead, which is then written again:

```
hw/new_plane_held held=2
hw/new_plane_found found=7
hw/old_plane_held held=1
```

What a plane should hold is followed as a sum over its bytes and where each lies, and a plane read back is summed the same way, so the check works for any picture, not only the pattern's.
The metrics count the readings and how many planes were found otherwise:

```
plane_checks=11 planes_unexpected=0
```

Reading back takes about a second on the X4, some rows at a time; a picture shown or prepared puts it off, and it starts again when the panel is next at rest.
The first time anything is read, the controller's status byte and display options are recorded too (`hw/panel_status`, `hw/panel_options`).

```
tools/idf --device x4 -DBN_PLANE_CHECK=ON build flash
./build/host/tools/trace/bn-trace | tee planes.log
tools/idf --device x4 -DBN_PLANE_CHECK=OFF build flash     # back to the normal firmware
```

The X3's planes are not read back, so on an X3 the check says so once, with a `hw/planes_unreadable` instant, and reads nothing more.

## Windows of a plane

Besides whole rows, a plane can be written a window at a time (`hw::PlaneController::WriteWindow()`): some rows, and in each of them a run of whole bytes, the rest of the plane left as it was.
On a panel turned a quarter, as the X4's is, a picture's rows run down the panel's columns, so eight of them, as they come, are a window one byte wide and the panel's height.
Written so, a picture needs no copy of the whole panel.

A firmware built with `-DBN_WINDOW_CHECK=ON` checks on a device that the controller takes such windows, and times them.
At start, before the application, it fills each plane with a pattern by whole rows, by windows one byte wide and the panel's height, and by windows of eight rows, each twice; then it writes eight windows of odd sizes and places over a plane already filled; and it reads the plane back after each, and says whether every byte is what it should be.
On the X4:

```
window check: a panel of 800 by 480, 100 bytes a row
window check: new plane, whole rows: right, written in 14230 us
window check: new plane, columns of a byte: right, written in 31226 us
window check: new plane, eight rows at a time: right, written in 23048 us
window check: new plane, odd windows over whole rows: right, written in 2622 us
window check: old plane, whole rows: right, written in 14179 us
window check: old plane, columns of a byte: right, written in 31180 us
window check: old plane, eight rows at a time: right, written in 23041 us
window check: old plane, odd windows over whole rows: right, written in 2613 us
window check: windows outside the panel, or not filled exactly, refused
window check: done
```

(The second round of each is left out here.)
A window costs 0.15 to 0.17 ms more than its bytes sent as part of whole rows, for the commands that set it: a plane in 100 columns takes 31 ms against 14 ms in whole rows.
The times include making the pattern, which is the same in each.

```
tools/idf --device x4 -DBN_WINDOW_CHECK=ON build flash
./build/host/tools/trace/bn-trace --seconds 20 | grep 'window check'
tools/idf --device x4 -DBN_WINDOW_CHECK=OFF build flash     # back to the normal firmware
```

The check takes the panel's size, so it runs on the X3 too, but there the planes are not read back.
It says of each write that it was taken, and how long it took, and nothing of whether it was right; and it still checks what is refused.

## Grays

The X4's panel shows black and white, and two grays between them after a gray pass (`hw::PlaneController::StartGrayRefresh()`).
Whatever draws gives a picture in its four levels, and `hw::PlanePanel` asks for it twice: it is first shown by a full or half refresh with each of its grays black.
Then the two planes mark the grays, the old-image plane every gray pixel and the new-image plane the dark ones, and the gray pass drives the marked pixels from black towards white: a little for a dark gray, more for a light one.
Pixels not marked are left as they are.
The pass runs a waveform the driver gives the controller in place of the panel's own, with the drive voltages to run it at: the OpenX4 SDK's own gray table (`THIRD_PARTY.md`).
The next full or half refresh loads the panel's waveform again and shows black and white, leaving nothing of the grays.
A panel that shows no grays refuses the pass.
The desktop's X4 takes it as the X4 does, the marked pixels moved one level towards white or two.
The T5 has no gray pass: each of its refreshes drives every pixel to its level from the level it showed, the grays among them ([The panel](t5.md#the-panel)).

A firmware built with `-DBN_GRAY_CHECK=ON` shows, at start, a picture made for looking at, at the panel's size: four patches of the four levels, a ramp from black to white dithered to the four, and the same ramp dithered to black and white.
It shows it in black and white, then gives it the gray pass and holds it for 30 seconds; then shows large squares by a half refresh, in which any gray left behind would show; then the picture again with the drive voltages kept up from the half refresh to the gray pass.
Each step is said on the console as it begins, with what it took.
On the X4:

```
gray check: a full refresh to white took 3719 ms
gray check: the picture, the drive voltages off between the refreshes
gray check: black and white written in 290 ms
gray check: the half refresh took 1709 ms
gray check: in black and white, every gray black; held 5 s
gray check: the gray planes written in 581 ms
gray check: the gray pass took 288 ms
gray check: LOOK NOW: four patches, black to white; the four-level ramp smoother than the two-level one; held 30 s
gray check: the squares written in 300 ms
gray check: the half refresh took 1709 ms
gray check: LOOK NOW: large squares; any trace of the patches or the ramps is grays not cleared; held 15 s
gray check: the picture, the drive voltages kept up from one to the other
gray check: black and white written in 290 ms
gray check: the half refresh took 1569 ms
gray check: in black and white, every gray black; held 5 s
gray check: the gray planes written in 581 ms
gray check: the gray pass took 208 ms
gray check: LOOK NOW: four patches, black to white; the four-level ramp smoother than the two-level one; held 30 s
gray check: done
```

Looked at on the panel, the four patches were four levels, the four-level ramp the smoother, nothing of the grays was left in the squares, and the second showing was as the first.
The gray pass takes 208 ms with the drive voltages up, 288 ms when it has to bring them up.
The writing times are mostly the check making its picture a pixel at a time.

```
tools/idf --device x4 -DBN_GRAY_CHECK=ON build flash
./build/host/tools/trace/bn-trace --seconds 150 | grep 'gray check'
tools/idf --device x4 -DBN_GRAY_CHECK=OFF build flash     # back to the normal firmware
```

## The X3's panel

The X3's panel is 792 by 528, and its controller is a UC8253, of another kind from the X4's SSD1677 (`hw/x3/display.cpp`).
The firmware drives it through the same interface; what sets it apart is under that.

- **It has no waveform of its own.**
  Each refresh is given one just before it: a bank of five tables, one for the common electrode and one for each of the four ways the two planes can mark a pixel (`hw/x3/waveforms.h`).
  The tables are the OpenX4 SDK's (`THIRD_PARTY.md`).
  It says it took the full and half refreshes' from Xteink's own firmware for the X3, the fast refresh's from papyrix-reader, and wrote the gray pass's itself.
- **Every refresh copies the new image into the old,** so the planes are kept by copying ("The panel's two planes", above).
- **The drive voltages are switched on and off by commands of their own.**
  So a refresh is a chain of spells of BUSY, which is low while the controller works:
  - the voltages on, if they are off;
  - the refresh;
  - the voltages off, if asked.

  The first is sent at once, and each next one when `Busy()` finds the last over.
  The trace shows each: `hw/panel_power_on`, the refresh, and `hw/panel_power_off`.
- **A full refresh is two.**
  The full table drives a pixel by both planes, so it is only right when the old-image plane holds what the panel shows.
  That is not so after the caller has written it, after a gray pass, or after `Start()`.
  The half table drives a pixel by the new-image plane alone.
  So a full refresh begins with the half table (`hw/refresh_full_first`), which leaves the panel showing the new image and, by the copy, both planes holding it.
  The full table's refresh follows (`hw/refresh_full`).
- **Its rows land the other way across the panel from the X4's.**
  The driver sends them in reverse, row y to the controller's row 527 − y, so that the panel turns to be read as the X4's does.
  Whole rows and windows alike go through the controller's partial window, the last row first.
- **A write ends without "data stop" (11h).**
  Sent after a window of the old-image plane, written after the same window of the new, it held BUSY low for over a second with the voltages off, and the next write was refused.
  The set-up sends it only after whole planes, where it does no harm.
  Each write still waits, for at most a second, for BUSY to be high before it returns.
- **The gray pass gives each of the SDK's gray tables to the pixels the interface marks for it.**
  From black, the SDK's table for (old 0, new 1) makes a light gray, and its table for (1, 1) a dark gray.
  The interface marks a light gray (1, 0) and a dark gray (1, 1), so the light gray's table goes to (1, 0), and the table that drives nothing to the other two.
  The planes are then written for the X3 as for the X4.
- **The bus runs at 26.7 MHz**, the chip's 80 MHz divided by three: the fastest below 40 MHz, at which the controller takes nothing.
- **Its planes are not read back.**
  Whether the controller can give them is not known.

The times, measured on an X3 with this driver, each from its own spell of BUSY in the trace; the gray pass's, which the gray check makes before the trace begins, was timed with the same tables apart from the driver:

| Step | Time |
|---|---|
| The voltages on | 126 ms |
| A full refresh, its two | 456 and 929 ms |
| A half refresh | 456 ms |
| A fast refresh | 379 ms |
| The gray pass | 226 ms |
| The voltages off | 51 ms |
| A band of 80 whole rows written | 2.7 ms |

A full refresh takes 1.4 s against the X4's 3.6, and a half refresh 0.46 s against 1.6.
The desktop's X3 takes as long (`hw/desktop/device_profile.cpp`).
