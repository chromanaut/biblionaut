# Building

## Host build

Needs CMake 3.25 or later, Ninja, a C++ compiler that takes C++26 (`-std=c++26`, as GCC 14 and a recent clang do, or MSVC's `/std:c++latest`) and a C compiler.
Five things are downloaded when CMake configures, each checked against a hash: expat, the XML parser, which is C and is why a C compiler is needed; TeX's hyphenation patterns for American English, which the build makes into a table ([Where a word may be broken](hyphenation.md)); FreeType, which draws the glyphs for `bn-font` ([Fonts](fonts.md)); GoogleTest; and, for the tests of `bn-font`, the font files of Courier Prime.
(Two more font files are downloaded when a build with tests is built, for the tests of kerning; and the fonts of a fonts image only when one is built: see [The presets](fonts.md#the-presets).)
The tests also link zlib, to check the inflater against and to make their ZIP files with, and so does `bn-font`, to say what a fonts image would take compressed: macOS has it, on Linux it is the `zlib1g-dev` package, and on Windows, which has none, it is downloaded with the rest (`third_party/zlib`).
Most of the end-to-end tests are run only if Python 3 is found, and one of them makes more of its test files if there is a `zip` command.
A build with the desktop application's window downloads a third thing, SDL (see [A window on the desktop](panel-and-buttons.md#a-window-on-the-desktop)).

Whatever a build downloads is kept in `.downloads/` at the top of the checkout, which git ignores, in a folder named for each file's SHA-256 (`cmake/BnDownload.cmake`).
Every build of the checkout, the firmware's among them, takes its files from there, so a file is downloaded once, and a build folder made afresh downloads nothing another build already has.
The Linux check's builds in Docker do too: the folder is the one part of the checkout they write to.
`BN_DOWNLOADS`, on CMake's command line or in the environment, names another folder, which several checkouts can share.
A file is checked against its hash each time it is taken from there, and one that is not what it should be is downloaded again.
A download that fails is tried again, five times in 30 seconds, before the build gives up and says why: now and then a server answers with an error, or a transfer is cut short.
CI keeps the folder from one run to the next ([CI's downloads](checks.md#cis-downloads)).

```
cmake --preset host
cmake --build --preset host
ctest --preset host
./build/host/app/desktop/biblionaut-desktop
```

The `host` preset is a debug build with AddressSanitizer and UndefinedBehaviorSanitizer.
`host-release` is optimised, without sanitizers, and has the same tests (`cmake --preset host-release`, and so on): it is the nearer of the two to how the firmware is compiled.

How much timing trace is compiled in is set with `BN_TRACE_LEVEL`: `0` for none, `1` for top-level spans only, `2` (the default) for everything.
Pass it when configuring, for example `cmake --preset host -DBN_TRACE_LEVEL=0` or `tools/idf -DBN_TRACE_LEVEL=1 build`.

### On Windows

The host build is made on Windows itself with Visual Studio's compiler, MSVC.
It needs Visual Studio (Community will do), or its Build Tools, with the workload "Desktop development with C++", which brings the compiler, the Windows SDK, and the CMake and Ninja the presets use; Python 3 for the end-to-end tests; and Git, which Git for Windows brings, as some programs for it do.
The commands are the same, typed where the compiler for the computer's own processor is found: the "x64 Native Tools Command Prompt for VS", or on a computer with an ARM processor the "ARM64 Native Tools Command Prompt for VS", both among Visual Studio's shortcuts.
A Developer PowerShell or Command Prompt gives the compiler for 32-bit Windows unless told otherwise, which the build refuses.
A build for x64 on an ARM computer runs, but under Windows' emulation, where AddressSanitizer does not: every program built with it stops as it starts.

```
cmake --preset host
cmake --build --preset host
ctest --preset host
.\build\host\app\desktop\biblionaut-desktop.exe
```

MSVC has AddressSanitizer and no undefined-behaviour sanitizer, so the `host` and `window` presets check less on Windows than elsewhere; `cmake --preset window -DBN_SANITIZE=OFF` makes the window's build without it.
A program on Windows is given UTF-8 as its code page, and its standard output and error are binary (`cmake/BnWindows.cmake`), so that it reads names and writes lines as it does on the other systems.
The computer's files are reached through `hw/desktop/host_files.h`, which has a file for each kind of system, and `bn-trace` reads a device from its COM port (`bn-trace COM5`), finding it as it does elsewhere when it is not named.
Windows holds none of the names a card cannot, and makes links only for an administrator or in its developer mode, so the card's tests try less there.

What is for the device stays with macOS and Linux: the firmware's build (`tools/idf`) and flashing, `tools/device-port`, `bn-symbolize`, and the heavy checks with `tools/queued`, which are scripts for their shells; and so do their tests.
On Windows they are run in WSL 2, the Linux that Windows runs beside itself, where the host build can be made as well.
[Checks](checks.md#on-windows) says which check runs where.

#### In WSL

Ubuntu 24.04, the release CI runs on, is installed from a PowerShell run as administrator, and Windows restarted:

```
wsl --install -d Ubuntu-24.04
```

The repository is cloned again inside Ubuntu's own file system, in `~/src/biblionaut` say, and not built from the Windows checkout through `/mnt/c`: Ubuntu reaches the Windows drive through a share, which is far slower over the thousands of small files a build reads and writes.
In that clone, one script installs everything the repository needs, asking once for the password `sudo` wants:

```
tools/setup-ubuntu.sh
tools/setup-idf.sh          # once, for the firmware: a few gigabytes, into .esp/
```

`tools/setup-ubuntu.sh` installs, from Ubuntu's packages, what is listed above and what SDL needs for the window ([A window on the desktop](panel-and-buttons.md#a-window-on-the-desktop)) and ESP-IDF before `tools/setup-idf.sh`; and from LLVM's own, the clang, clang-format and clang-tidy of the version in `tools/llvm-version`, which Ubuntu's do not have, with the fuzzing engine.
It also sets `CC=gcc-14 CXX=g++-14` in `~/.bashrc`, for terminals opened afterwards, so that CMake finds the compiler CI uses: Ubuntu's own is GCC 13, and has no `g++` or `c++` command until a package gives one.
It does the same on a computer of its own with Ubuntu 24.04.
The window opens on the Windows desktop as any other window does: Windows shows the windows of Linux programs itself.

A build in WSL is what CI's Linux jobs make, GCC 14 on Ubuntu 24.04, so there it stands for `tools/linux-check.sh`, which needs Docker, and its tests for `tools/linux-check.sh --tests`.

The two clones are two checkouts, and work goes from one to the other as commits: pushed from one and pulled into the other, or fetched across, as Ubuntu reaches the Windows clone directly (`git fetch /mnt/c/src/biblionaut BRANCH`).

WSL sees no USB device of its own accord, so a device is passed to it with usbipd-win, installed on Windows (`winget install usbipd`).
Once, in a PowerShell run as administrator, `usbipd list` names the device's bus (an X4's or an X3's is a "USB JTAG/serial debug unit", `303a:1001`), and `usbipd bind --busid BUS` shares it.
Then, each time it is to be used, in any PowerShell, left running:

```
usbipd attach --wsl --busid BUS --auto-attach
```

The device leaves the bus and comes back at every reset, which flashing and `bn-trace` both make: without `--auto-attach` it goes back to Windows at the first, and what comes after finds nothing.
With it, `tools/idf --device x4 flash`, its `fonts-flash` and the Linux build's `bn-trace` work in WSL as they do on Linux, and `tools/device-port` finds the device in `/dev/serial/by-id`, which udev fills in, since Ubuntu 24.04 in WSL runs systemd.
A serial port is open to the group `dialout`, which `tools/setup-ubuntu.sh` adds its user to, from the next login: after `wsl --shutdown` from Windows.
The MAC the list of devices names a device by is its USB serial number, which Windows shows as well: in PowerShell, `Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'USB\VID_303A*'`, the end of an InstanceId after its last backslash.
While the device is WSL's, Windows has no COM port for it, and `usbipd detach --busid BUS` gives it back.
The Windows build's `bn-trace` reads a device that is Windows' from its COM port.
Windows going to sleep, as a laptop left alone does after some minutes, stops the link, and a capture then waits on a device it hears nothing more from: one ended while it waited has hung in the kernel, on a USB request that never finished, until WSL was shut down (`wsl --shutdown`).
So a long capture is made with the computer kept awake (PowerToys' Awake does it).
The device carries on meanwhile; `--auto-attach` attaches it again once it is seen detached, and `bn-trace --no-reset` takes a capture up again without restarting it.

In WSL, a fonts image is made with the `host-release` preset's `bn-font` (`cmake --build --preset host-release --target fonts`), in under a minute: the `host` preset's, which GCC builds with both sanitizers, was still at it after half an hour.

## Device build

The firmware builds with ESP-IDF.
A setup script installs the pinned version and its compiler into `.esp/` inside this repository (a download of a few gigabytes, ignored by git); nothing is installed elsewhere.

```
tools/setup-idf.sh          # once
tools/idf build
tools/idf --device x4 flash monitor
```

`tools/idf` runs `idf.py` on `app/firmware` with that local install, and passes its arguments through, all but `--device` ([Which device](#which-device)).

The build also needs the computer's own C and C++ compilers, the ones the host build uses.
The table of American English's hyphenation patterns is made as the firmware is built, by `bn-hyphen`, which is a program for the computer and not for the device: the firmware build compiles it with the host build's CMake files, in a build of its own under `app/firmware/build/host-tools` that makes nothing else.
It takes the patterns the firmware build downloaded, and downloads nothing itself.

The firmware is compiled for speed (`-O2`), with ESP-IDF's assertions left on: `app/firmware/sdkconfig.defaults` sets both.
Every figure in these documents that was measured on a device is from such a build, and the level matters.
On an X4 reading the same 34 books, a firmware at ESP-IDF's own default (`-Og`, for debugging) inflated at two thirds of the speed and parsed XML an eighth slower; one compiled for size (`-Os`) was hardly faster than that, and took three and a half times as long to draw a test pattern.
The `-O2` firmware is 22 KB larger than the first and 74 KB larger than the second, of the 4 MB it has.

Three more settings there leave some of ESP-IDF's own code in flash that it would otherwise copy into RAM, and on this chip RAM that holds code is RAM the heap does not have.
The driver for the chip's flash is taken from the chip's ROM; the ring buffer's functions for interrupt handlers and the C library's locks stay in flash.
ESP-IDF keeps such code in RAM so that it can run while the chip's flash is being written, which this firmware never does.
On an X4 they leave the heap 13 KB more (298 KB free with the test pattern showing, against 285 KB), and the largest block that can be taken 16 KB larger.
Reading the same 34 books took as long with them as without (108.5 s and 108.6 s), and so did the card's own check and writing to the panel; getting a picture out of the cache and ready to show took 2% longer (207 ms against 204 ms).
A fourth setting, which moves the heap's own functions, would leave 17 KB more again; but ESP-IDF then moves the SPI driver's interrupt handler out of RAM with them, and the card's driver uses that for every block of data.
With it the card read 6% slower and the 34 books took 4% longer, so it is left as it was.

The settings every chip has are in `app/firmware/sdkconfig.defaults`, and those of one chip in a file of its own beside it, `sdkconfig.defaults.esp32c3` or `sdkconfig.defaults.esp32s3`, which ESP-IDF reads after it.
ESP-IDF keeps the settings a build was first made with in `app/firmware/sdkconfig`, which it writes itself.
After a change to `sdkconfig.defaults`, or to the pinned ESP-IDF, delete that file and build again, or the change is not taken up.
The build stops if that has not been done: `tools/check-sdkconfig.py` runs once ESP-IDF has made the settings, and fails if a setting the defaults name is not in them as named, or if they were made by another version of ESP-IDF, and says which.
A firmware built from settings kept from before the fonts partition had no fonts partition, and 13 KB less heap.
A firmware that needs other settings than those, as two kinds of the power check do ([Power](power.md#keeping-a-record-of-the-battery)), is built in a directory of its own, with its own copy of that file, and a build refuses to go on in a directory whose settings are not the ones it needs.

Flashing replaces whatever firmware is on the device, including its bootloader and partition table.
The table (`app/firmware/partitions.csv`) gives the firmware 4 MB and the 12 MB after it to the fonts image, which flashing a firmware does not write: `tools/idf --device x4 -DBN_FONTS_IMAGE=/a/fonts/image fonts-flash` does ([Fonts on a device](fonts.md#fonts-on-a-device)).
How much of its 4 MB the firmware takes, and of the RAM, is held to limits kept in the repository, which CI checks ([The firmware's size](checks.md#the-firmwares-size)).

### Which device

An X4 and an X3 can be attached to the same computer at once.
They have the same chip and appear as the same kind of USB serial device, and the port each is at can change from one day to the next.
One firmware runs on both, but their panels' controllers are of different kinds: what is sent to the one means other things to the other.
So two things keep each panel from what is meant for the other.

**Flashing goes to a device named.**
`tools/device-port` finds the port a device is at by its name, from a list kept outside the repository, since it names the builder's own hardware: `~/.config/biblionaut/devices`, or the file `$BN_DEVICES` names.
A line each, a name and the MAC address the chip's USB serial unit gives as its serial number (esptool's `chip-id` says it).
Here, and below, made-up addresses stand for real ones:

```
x4 02:00:00:00:00:04
x3 02:00:00:00:00:03
```

`tools/idf --device x4 flash` then flashes the X4, wherever it is.
What reaches a device (flashing, the monitor, erasing) is refused while more than one device is attached and neither `--device` nor a port (`-p`, or `ESPPORT`) says which:

```
$ tools/idf flash
error: 2 devices are attached; say which with --device NAME (or -p PORT):
  x4 02:00:00:00:00:04 /dev/cu.usbmodem101
  x3 02:00:00:00:00:03 /dev/cu.usbmodem1101
```

A port, named by `--device` or given with `-p`, goes to `idf.py` in `ESPPORT` as well as `-p`.
ESP-IDF's serial targets read only `ESPPORT`, and `idf.py` sets it from `-p` for its own actions (`flash`, `monitor`) but not for the project's own targets: given `-p` alone, `fonts-flash` would let esptool search for a port, and it can take the other device.
A `-p` and an `ESPPORT` that disagree are refused.

`tools/device-port --list` says what is attached, and `tools/device-port x3` prints the X3's port, for a script to give `bn-trace` or esptool.
Nothing opens a port to find out: on macOS the devices are read from the I/O registry, and on Linux from `/dev/serial/by-id`.
CTest's `e2e.DevicePort` checks both forms, and the refusals.

**The firmware drives the panel of the device it is in.**
At start, before anything can drive the panel, the firmware looks on the X3's I2C wires (GPIO 20 and 0) for the three chips the X3 has and the X4 has not: its fuel gauge, its clock and its motion sensor (`hw/xteink/board.h`).
It looks twice, 2 ms apart, and each chip has to give a value that makes sense, not just answer.
Two or more both times make it an X3; anything else is an X4, where those pins are the line that says USB is attached and the battery's voltage.
The first line the firmware prints names what it found, `(x4)` or `(x3)` after its version, and the panel it drives is that device's (`hw/xteink/display.cpp`): the X4's driver in `hw/x4`, or the X3's in `hw/x3`.

Each driver checks again as its panel starts.
In the other device its `Start()` fails without sending the controller anything, and holds its select line high so that it takes no part in what the card is sent; the trace has a `hw/wrong_device` instant (1 for an X3, 0 for an X4).

### Other boards

The firmware is built for one board at a time, which `BN_BOARD` names: `xteink`, the X4 and the X3 (an ESP32-C3), unless it says otherwise, or `t5`, LilyGo's T5 S3 Pro Lite (an ESP32-S3, [The T5](t5.md)).
The board chooses the chip, and which of the hardware layer's directories the firmware has (`app/firmware/components/bn_hw`).
`tools/idf --board t5` builds it in a directory of its own, `app/firmware/build-t5`, and keeps its settings there, since ESP-IDF keeps one chip's settings in a build and refuses another's:

```
tools/idf --board t5 build
tools/idf --board t5 --device t5 flash
tools/check-firmware-size.py app/firmware/build-t5
```

The board says which build, and the device which port.
The checks that read a build (`tools/check-firmware-symbols.sh`, `tools/check-firmware-tidy.py`, `tools/check-firmware-size.py`) are given its directory, and a build switch goes after `--board` as it would without it.
`tools/setup-idf.sh` installs both chips' compilers.
A T5 firmware built with `-DBN_T5_FIRST_LIGHT=ON` drives its panel at start, a step at a time, and is flashed only with its owner watching ([First light](t5.md#first-light)).
One built with `-DBN_T5_PANEL=ON` drives its panel as the display, and is flashed only with its owner watching too ([The panel](t5.md#the-panel)).
`-DBN_T5_LIGHT=PERCENT` starts its front light at that percentage of its full current ([The light](t5.md#the-light)).

An ESP32-S3 that was put into its download mode by hand, with its BOOT button held while its reset button was pressed, can go on starting in that mode after every restart over USB, flashing's included, whatever the restart asks for: the ROM's first line ends `boot:0x21 (DOWNLOAD(USB/UART0))`, and nothing else comes.
The chip keeps the level its BOOT pin had then, and a restart over USB does not read it again.
A restart by the chip's watchdog does, and esptool can make one:

```
.esp/tools/python_env/*/bin/python -m esptool --chip esp32s3 -p PORT --after watchdog-reset read-mac
```

After that the restarts over USB start the firmware, `bn-trace`'s and flashing's alike (`boot:0x9 (SPI_FAST_FLASH_BOOT)`).

### Firmwares that check one thing

A firmware can be built to check one thing on a device, or to do one thing in place of the test pattern, chosen by an option when it is built.

| Option | What the firmware does | Described in |
|---|---|---|
| `-DBN_BOOK_CHECK=ON`, and `-DBN_BOOK_CHECK_BRIEF=ON` as well for a brief one | Reads every book on the card, and says what it found and what that cost | [Reading the books on a card](book-check.md) |
| `-DBN_STORAGE_CHECK=ON` | Puts the card through its paces | [Storage](storage.md#the-storage-check) |
| `-DBN_LAYOUT_CHECK=ON` | Times the layout code, and sets the text of real books | [Timing layout on a device](layout-check.md) |
| `-DBN_PAGES_CHECK=ON` | Sets the chapters of the bundles on the card in pages, each way a reader comes to one, and times them | [Timing pages on a device](pages-check.md) |
| `-DBN_IMPORT_CHECK=ON`, and `-DBN_IMPORT_CHECK_FOLDER=/pages` as well to have the bundles made in another folder than `/imported` | Makes a bundle of every book on the card and imports its chapters, writing each bundle to the card, and says what that cost | [Importing books on a device](import-check.md) |
| `-DBN_POWER_CHECK=awake`, `light` or `clock`, each in a build directory of its own | Keeps a record on the card of what becomes of the battery, with idle time spent that way | [Power](power.md#keeping-a-record-of-the-battery) |
| `-DBN_PLANE_CHECK=ON` | Reads the panel's two planes back whenever it comes to rest | [The panel's two planes](panel-and-buttons.md#the-panels-two-planes) |
| `-DBN_WINDOW_CHECK=ON` | Writes windows of a plane, reads them back and times them | [Windows of a plane](panel-and-buttons.md#windows-of-a-plane) |
| `-DBN_GRAY_CHECK=ON` | Shows a picture in the panel's four levels, to be looked at | [Grays](panel-and-buttons.md#grays) |
| `-DBN_PARTITION_CHECK=ON` | Fills the partition for fonts with a pattern, and checks it | [The partition check](fonts.md#the-partition-check) |
| `-DBN_DRAWING_VIEWER=ON`, and `-DBN_DRAWING_TOUR=ON` to go round by itself | Shows the drawings and pictures on the card | [Drawings and pictures on the panel](drawing-viewer.md) |
| `-DBN_TEXT_VIEWER=ON`, and `-DBN_TEXT_TOUR=ON` to go through it by itself | Shows the text on the card in the faces of the fonts partition's image | [Trying faces on the panel](text-viewer.md) |
| `-DBN_BOOK_VIEWER=ON`, and `-DBN_BOOK_TOUR=ON` to go through them by itself | Shows the books in the bundles on the card, a page at a time, in the faces of the fonts partition's image | [A book on the panel](book-viewer.md) |
| `-DBN_CRASH_TEST=fault`, `abort`, `oom`, `stack` or `hang` | Crashes on purpose, to show a crash report | [Diagnostics](diagnostics.md#crash-reports) |

The book, storage, layout, pages and import checks are each a `reader::DeviceCheck` (`reader/device_check.h`): no two go together, and the build refuses a pair, since each would get in the other's way on the card or in its timings.
The power check is one too, and goes with any of them.
None of them is in a normal firmware.
The viewers are each a `reader::Screen` (`reader/screen.h`), shown in place of the test pattern.

The desktop application runs a check or a viewer when an environment variable says so, which its document names: of the checks, the same name as the option.
The window, gray and partition checks have none, and are run on a device only.
