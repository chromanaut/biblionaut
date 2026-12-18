# Building

## Host build

The host build needs CMake 3.25 or later, Ninja, a C++23 compiler and a C compiler.
When CMake configures, it downloads five things and checks each one against a hash:

- expat, the XML parser, which is written in C and is the reason the build needs a C compiler;
- TeX's American English hyphenation patterns, which the build turns into a table ([Hyphenation](hyphenation.md));
- FreeType, which draws the glyphs for `bn-font` ([Fonts](fonts.md));
- GoogleTest;
- for the `bn-font` tests, the Courier Prime font files.

A build with tests downloads two more font files when it builds, not when it configures, for the kerning tests.
A build downloads the fonts of a fonts image only when it makes that image (see [The presets](fonts.md#the-presets)).
The tests also link zlib: they check the inflater against it and make their ZIP files with it.
`bn-font` links it too, to report how much space a fonts image would take compressed.
On macOS zlib is part of the system, and on Linux it comes from the `zlib1g-dev` package; Windows has none, so the build downloads it with the rest (`third_party/zlib`).
Most of the end-to-end tests run only if CMake finds Python 3, and one of them makes more of its test files if a `zip` command is present.
A build of the desktop application with its window also downloads SDL (see [A window on the desktop](panel-and-buttons.md#a-window-on-the-desktop)).

The build keeps everything it downloads in `.downloads/` at the top of the checkout, which git ignores, in a folder named for each file's SHA-256 (`cmake/BnDownload.cmake`).
Every build in the checkout, including the firmware build, uses its files from there, so the build downloads each file once, and a new build folder downloads nothing that another build already has.
The Linux check's builds in Docker use the folder too: it is the only part of the checkout they write to.
`BN_DOWNLOADS`, set on CMake's command line or in the environment, names a different folder, which several checkouts can share.
The build checks a file against its hash every time it uses the file from there, and downloads the file again if it does not match.
If a download fails, the build tries it up to five times in all, waiting 30 seconds in total between the attempts, before it gives up and reports why: now and then a server answers with an error, or a transfer is cut short.
CI keeps the folder from one run to the next ([CI's downloads](checks.md#cis-downloads)).

```
cmake --preset host
cmake --build --preset host
ctest --preset host
./build/host/app/desktop/biblionaut-desktop
```

The `host` preset is a debug build with AddressSanitizer and UndefinedBehaviorSanitizer.
`host-release` is optimized, has no sanitizers, and has the same tests (`cmake --preset host-release`, and so on); of the two, it is closer to how the firmware is compiled.

`BN_TRACE_LEVEL` sets how much timing trace the build compiles in: `0` for none, `1` for top-level spans only, `2` (the default) for everything.
Pass it at configure time, for example `cmake --preset host -DBN_TRACE_LEVEL=0` or `tools/idf -DBN_TRACE_LEVEL=1 build`.

### On Windows

On Windows, the host build runs on Windows itself and uses Visual Studio's compiler, MSVC.
It needs:

- Visual Studio (Community is enough) or its Build Tools, with the workload "Desktop development with C++", which provides the compiler, the Windows SDK, and the CMake and Ninja that the presets use;
- Python 3, for the end-to-end tests;
- Git, which Git for Windows provides, as do some programs that work with Git.

The commands are the same.
Type them in the prompt that provides the compiler for the computer's own processor: the "x64 Native Tools Command Prompt for VS", or, on a computer with an ARM processor, the "ARM64 Native Tools Command Prompt for VS".
Both are among Visual Studio's shortcuts.
A Developer PowerShell or Developer Command Prompt provides the compiler for 32-bit Windows by default, and the build rejects that compiler.
An x64 build on an ARM computer runs, but under Windows' emulation, where AddressSanitizer does not work: every program built with it stops as soon as it starts.

```
cmake --preset host
cmake --build --preset host
ctest --preset host
.\build\host\app\desktop\biblionaut-desktop.exe
```

MSVC has AddressSanitizer but no undefined-behavior sanitizer, so the `host` and `window` presets check less on Windows than elsewhere.
`cmake --preset window -DBN_SANITIZE=OFF` configures the window's build without AddressSanitizer.
On Windows, the build sets each program's code page to UTF-8 and makes its standard output and error binary (`cmake/BnWindows.cmake`), so that it reads names and writes lines as it does on the other systems.
Programs reach the computer's files through `hw/desktop/host_files.h`, which has a file for each kind of system.
`bn-trace` reads a device from its COM port (`bn-trace COM5`), and when the command names no port, it finds the device as it does elsewhere.
Windows cannot hold any of the file names that a card cannot hold, and it creates links only for an administrator or in its developer mode, so the card's tests cover less there.

Everything for the device runs only on macOS and Linux: the firmware build (`tools/idf`) and flashing, `tools/device-port`, `tools/measure-size.py`, `bn-symbolize`, and the heavy checks with `tools/queued`, which are scripts for those systems' shells.
Their tests run only there too.
On Windows, run them in WSL 2, the Linux that Windows runs alongside itself, where you can also make the host build.
[Checks](checks.md#on-windows) lists which check runs where.

#### In WSL

Install Ubuntu 24.04, the release CI runs on, from a PowerShell run as administrator, then restart Windows:

```
wsl --install -d Ubuntu-24.04
```

Clone the repository again inside Ubuntu's own file system, for example in `~/src/biblionaut`.
Do not build from the Windows checkout through `/mnt/c`: Ubuntu reaches the Windows drive through a share, which is far slower for the thousands of small files a build reads and writes.
In that clone, one script installs everything the repository needs, and asks once for the password that `sudo` needs:

```
tools/setup-ubuntu.sh
tools/setup-idf.sh          # once, for the firmware: a few gigabytes, into .esp/
```

`tools/setup-ubuntu.sh` installs from Ubuntu's packages everything listed above, what SDL needs for the window ([A window on the desktop](panel-and-buttons.md#a-window-on-the-desktop)), and what ESP-IDF needs before `tools/setup-idf.sh` runs.
From LLVM's own packages, it installs the clang, clang-format and clang-tidy of the version in `tools/llvm-version`, which Ubuntu's packages do not have, along with the fuzzing engine.
It also sets `CC=gcc-14 CXX=g++-14` in `~/.bashrc`, for terminals opened afterwards, so that CMake finds the compiler CI uses.
Ubuntu's own compiler is GCC 13, and Ubuntu has no `g++` or `c++` command until a package provides one.
The script does the same on a computer that runs Ubuntu 24.04 itself.
The window opens on the Windows desktop like any other window, because Windows itself shows the windows of Linux programs.

A build in WSL is the build CI's Linux jobs make, GCC 14 on Ubuntu 24.04.
So in WSL it stands in for `tools/linux-check.sh`, which needs Docker, and its tests stand in for `tools/linux-check.sh --tests`.

The two clones are separate checkouts, and work moves between them as commits.
Push from one and pull into the other, or fetch across directly, since Ubuntu can reach the Windows clone (`git fetch /mnt/c/src/biblionaut BRANCH`).

WSL does not see USB devices by itself, so pass a device to it with usbipd-win, installed on Windows (`winget install usbipd`).
Once, in a PowerShell run as administrator, run `usbipd list` to find the device's bus (an X4 or an X3 appears as a "USB JTAG/serial debug unit", `303a:1001`), and `usbipd bind --busid BUS` to share it.
Then, each time you use the device, run this in any PowerShell and leave it running:

```
usbipd attach --wsl --busid BUS --auto-attach
```

The device leaves the bus and comes back at every reset, and both flashing and `bn-trace` reset it.
Without `--auto-attach`, the device returns to Windows at the first reset, and whatever runs after that reset, in the same command or the next, finds nothing.
With it, `tools/idf --device x4 flash`, its `fonts-flash` and the Linux build's `bn-trace` work in WSL as they do on Linux.
`tools/device-port` finds the device in `/dev/serial/by-id`, which udev fills in, because Ubuntu 24.04 in WSL runs systemd.
A serial port is open to the `dialout` group.
`tools/setup-ubuntu.sh` adds the user who runs it to that group, which takes effect at the next login: after `wsl --shutdown` from Windows.
The MAC address that the list of devices records for a device is the device's USB serial number, which Windows also shows.
In PowerShell, run `Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'USB\VID_303A*'`; the serial number is the end of an InstanceId, after its last backslash.
While WSL holds the device, Windows has no COM port for it; `usbipd detach --busid BUS` returns it to Windows.
The Windows build's `bn-trace` reads a device that Windows holds from its COM port.
When Windows goes to sleep, as a laptop left alone does after some minutes, the link stops, and a capture then waits on a device that it no longer hears from.
A capture that someone stops while it waits can hang in the kernel, on a USB request that never finishes, until WSL shuts down (`wsl --shutdown`).
So keep the computer awake during a long capture (PowerToys' Awake does this).
The device keeps running meanwhile.
`--auto-attach` makes usbipd attach the device again whenever it sees the device detach, and `bn-trace --no-reset` resumes a capture without restarting the device.

In WSL, make a fonts image with the `host-release` preset's `bn-font` (`cmake --build --preset host-release --target fonts`), which takes under a minute.
The `host` preset's `bn-font`, which GCC builds with both sanitizers, runs for more than half an hour.

## Device build

The firmware builds with ESP-IDF.
A setup script installs the pinned version and its compiler into `.esp/` inside this repository (a download of a few gigabytes, which git ignores); it installs nothing anywhere else.

```
tools/setup-idf.sh          # once
tools/idf build
tools/idf --device x4 flash monitor
```

`tools/idf` runs `idf.py` on `app/firmware` with that local install, and passes its arguments through, except `--device` ([Which device](#which-device)) and `--board` ([Other boards](#other-boards)), which it turns into options for `idf.py`.

The build also needs the computer's own C and C++ compilers, the ones the host build uses.
The firmware build makes the table of American English hyphenation patterns with `bn-hyphen`, a program that runs on the computer, not on the device.
The firmware build compiles `bn-hyphen` from the host build's CMake files, in a separate build under `app/firmware/build/host-tools` that makes nothing else.
That build uses the files that the firmware build downloaded, and downloads nothing itself.

The firmware is compiled for speed (`-O2`), with ESP-IDF's assertions left on; `app/firmware/sdkconfig.defaults` sets both.
Every figure in these documents that was measured on a device comes from such a build, and the optimization level matters.
On an X4 that read the same books with each firmware, a firmware built at ESP-IDF's own default (`-Og`, for debugging) inflated at two thirds of the speed and parsed XML an eighth slower.
A firmware compiled for size (`-Os`) was hardly faster than the `-Og` one, and was the slowest of the three to draw a test pattern: 126 ms, against 71 ms at `-Og` and 36 ms at `-O2`.
The `-O2` firmware is 22 KB larger than the `-Og` one and 74 KB larger than the `-Os` one, out of the nearly 2 MB in its partition.

Three more settings in that file keep some of ESP-IDF's own code in flash, where ESP-IDF would otherwise copy it into RAM.
On this chip, RAM that holds code is not available to the heap.
The chip's flash driver comes from the chip's ROM, and the ring buffer's functions for interrupt handlers and the C library's locks stay in flash.
ESP-IDF keeps such code in RAM so that the code can run while the chip writes its flash, and this firmware never writes its flash.
On an X4, these settings add 13 KB to the heap (298 KB free with the test pattern showing, against 285 KB), and make the largest block that the heap can allocate 16 KB larger.
Reading the same books took as long with them as without (108.5 s and 108.6 s), and so did the storage check and writing to the panel.
Reading a picture from the cache and preparing it for display took 2% longer (207 ms against 204 ms).
A fourth setting, which moves the heap's own functions to flash, would free another 17 KB.
But ESP-IDF then moves the SPI driver's interrupt handler out of RAM with them, and the card's driver uses that handler for every block of data.
With that setting, the card read 6% slower and reading the books took 4% longer, so the firmware leaves it at its default.

`app/firmware/sdkconfig.defaults` holds the settings that every chip has.
A file beside it, `sdkconfig.defaults.esp32c3` or `sdkconfig.defaults.esp32s3`, holds one chip's own settings, and ESP-IDF reads that file after the shared one.
ESP-IDF writes `app/firmware/sdkconfig` itself, with the settings a build was first made with, and keeps them.
After a change to `sdkconfig.defaults` or to the pinned ESP-IDF, delete that file and build again; otherwise the build does not pick up the change.
The build stops if you have not done so.
`tools/check-sdkconfig.py` runs once ESP-IDF has generated the settings, and fails if a setting that the defaults name differs from the defaults, or if another version of ESP-IDF generated the settings; it reports which.
A build with stale settings makes a firmware without the settings that the defaults have gained since ESP-IDF wrote them: a build with settings older than the fonts partition makes a firmware with no fonts partition and 13 KB less heap.
A firmware that needs settings other than the defaults, as two kinds of the power check do ([Power](power.md#keeping-a-record-of-the-battery)), needs its own build directory, with its own `sdkconfig`.
The build stops in a directory whose settings are not the ones it needs.

Flashing replaces whatever firmware is on the device, including its bootloader and partition table.
The partition table (`app/firmware/partitions.csv`) reserves nearly 2 MB for the firmware, and the 14 MB after it for the fonts image.
Flashing a firmware does not write the fonts image; `tools/idf --device x4 -DBN_FONTS_IMAGE=/a/fonts/image fonts-flash` does ([Fonts on a device](fonts.md#fonts-on-a-device)).
Limits kept in the repository cap how much of the partition's nearly 2 MB the firmware uses, and how much of the RAM, and CI checks them ([The firmware's size](checks.md#the-firmwares-size)).

### Which device

An X4 and an X3 can be attached to the same computer at once.
They have the same chip and appear as the same kind of USB serial device, and the port each one is at can change from one day to the next.
One firmware runs on both, but their panels' controllers are of different kinds: a command meant for one means something else to the other.
So two safeguards keep each panel from receiving what is meant for the other.

**Flashing goes to a named device.**
`tools/device-port` finds a device's port by the device's name, from a list kept outside the repository, because the list names the builder's own hardware: `~/.config/biblionaut/devices`, or the file that `$BN_DEVICES` names.
Each line holds a name and the MAC address that the chip's USB serial unit reports as its serial number (esptool's `chip-id` prints it).
Here and below, made-up addresses stand in for real ones:

```
x4 02:00:00:00:00:04
x3 02:00:00:00:00:03
```

`tools/idf --device x4 flash` then flashes the X4, whichever port it is at.
While more than one device is attached, `tools/idf` rejects any command that reaches a device (flashing, the monitor, erasing) unless `--device` or a port (`-p`, or `ESPPORT`) selects the device:

```
$ tools/idf flash
error: 2 devices are attached; select one with --device NAME (or -p PORT):
  x4 02:00:00:00:00:04 /dev/cu.usbmodem101
  x3 02:00:00:00:00:03 /dev/cu.usbmodem1101
```

`tools/idf` passes a port, whether `--device` named it or `-p` specified it, to `idf.py` in `ESPPORT` as well as in `-p`.
ESP-IDF's serial targets read only `ESPPORT`, and `idf.py` sets `ESPPORT` from `-p` for its own actions (`flash`, `monitor`) but not for the project's own targets.
With `-p` alone, `fonts-flash` would let esptool search for a port, and esptool can pick the other device.
`tools/idf` rejects a `-p` and an `ESPPORT` that disagree.

`tools/device-port --list` prints what is attached, and `tools/device-port x3` prints the X3's port, for a script to pass to `bn-trace` or esptool.
It finds the devices without opening any port: on macOS it reads them from the I/O registry, and on Linux from `/dev/serial/by-id`.
CTest's `e2e.DevicePort` tests both forms, and the rejections.

**The firmware drives the panel of the device it is in.**
At start, before anything can drive the panel, the firmware looks on the X3's I2C wires (GPIO 20 and 0) for the three chips that the X3 has and the X4 does not: its fuel gauge, its clock and its motion sensor (`hw/xteink/board.h`).
It looks twice, 2 ms apart, and each chip must return a value that makes sense, not just answer.
If two or more chips do so both times, the device is an X3.
Otherwise it is an X4, where those pins carry the line that signals USB is attached and the battery's voltage.
The first line the firmware prints names what it found, `(x4)` or `(x3)` after its version.
The firmware then drives that device's panel (`hw/xteink/display.cpp`), with the X4's driver in `hw/x4` or the X3's in `hw/x3`.

Each driver checks again when its panel starts.
On the other device, its `Start()` fails without sending the controller anything, and holds the panel's select line high so that the panel ignores what the firmware sends to the card.
The trace records a `hw/wrong_device` instant (1 for an X3, 0 for an X4).

### Other boards

Each firmware build targets one board, which `BN_BOARD` names.
The board is `xteink` by default, for the X4 and the X3 (an ESP32-C3), `t5`, for LilyGo's T5 S3 Pro Lite (an ESP32-S3, [The T5](t5.md)), `papers3`, for M5Stack's PaperS3 (an ESP32-S3, [The PaperS3](papers3.md)), `metalio4plus`, for Metalio's E-Ink 4 Plus (an ESP32-S31, [The Metalio E-Ink 4 Plus](metalio4plus.md)), or `eegoreada4`, for Eegoread's A4 and A4 Lite (an ESP32-S3, [The Eegoread A4 and A4 Lite](eegoreada4.md)).
The board selects the chip, and which of the hardware layer's directories the firmware includes (`app/firmware/components/bn_hw`).
`tools/idf --board t5` builds the T5 firmware in its own directory, `app/firmware/build-t5`, and keeps its settings there, because ESP-IDF keeps one chip's settings in a build directory and rejects another chip's:

```
tools/idf --board t5 build
tools/idf --board t5 --device t5 flash
tools/check-firmware-size.py app/firmware/build-t5
```

The board selects the build, and the device selects the port.
Pass the build's directory to the checks that read a build (`tools/check-firmware-symbols.sh`, `tools/check-firmware-tidy.py`, `tools/check-firmware-size.py`), and to `tools/measure-size.py` with `--build`.
Build switches go after `--board`, as they go after `tools/idf` without it.
The Eegoread A4 and A4 Lite build also needs [LLVM with the SPARC target](eegoreada4.md#touch) to assemble the touch controller program.
`tools/setup-idf.sh` installs the compilers and tools for every chip.
On the ESP32-S31 the bootloader goes at 0x2000 in flash, not at 0x0, and `tools/idf flash` puts it there.
A T5 firmware built with `-DBN_T5_FIRST_LIGHT=ON` drives its panel at start, a step at a time; flash it only while its owner watches ([First light](t5.md#first-light)).
A T5 firmware built with `-DBN_T5_PANEL=ON` drives its panel as the display; flash it, too, only while its owner watches ([The panel](t5.md#the-panel)).
`-DBN_T5_LIGHT=PERCENT` starts the T5's front light at that percentage of its full current ([The light](t5.md#the-light)).
A PaperS3 firmware built with `-DBN_PAPERS3_PANEL=ON` drives its panel as the display; flash it only while its owner watches ([The panel](papers3.md#the-panel)).
A Metalio E-Ink 4 Plus firmware built with `-DBN_METALIO4PLUS_PANEL=ON` drives its panel as the display; flash it only while its owner watches ([The panel](metalio4plus.md#the-panel)).

Someone can put an ESP32-S3 into its download mode by hand, by holding its BOOT button while pressing its reset button.
The chip can then keep starting in that mode after every restart over USB, including the restart that flashing makes, whatever mode the restart requests.
The ROM's first line then ends `boot:0x21 (DOWNLOAD(USB/UART0))`, and nothing else follows.
The chip keeps the level that its BOOT pin had at that reset by hand, and a restart over USB does not read the pin again.
A restart by the chip's watchdog does read it, and esptool can trigger one:

```
.esp/tools/python_env/*/bin/python -m esptool --chip esp32s3 -p PORT --after watchdog-reset read-mac
```

After that, restarts over USB start the firmware, both the ones `bn-trace` makes and the ones flashing makes (`boot:0x9 (SPI_FAST_FLASH_BOOT)`).

### Firmwares that check one thing

A build option can make a firmware that checks one thing on a device, or that does one thing in place of the test pattern.

| Option | What the firmware does | Described in |
|---|---|---|
| `-DBN_BOOK_CHECK=ON`, plus `-DBN_BOOK_CHECK_BRIEF=ON` for a brief run | Reads every book on the card, and reports what it found and what that cost | [Reading the books on a card](book-check.md) |
| `-DBN_STORAGE_CHECK=ON` | Exercises the card | [Storage](storage.md#the-storage-check) |
| `-DBN_LAYOUT_CHECK=ON` | Times the layout code, and lays out the text of real books | [Timing layout on a device](layout-check.md) |
| `-DBN_PAGES_CHECK=ON` | Lays out the chapters of the bundles on the card in pages, in each way a reader can reach one, and times them | [Timing pages on a device](pages-check.md) |
| `-DBN_IMPORT_CHECK=ON`, plus `-DBN_IMPORT_CHECK_FOLDER=/.biblionaut/bundles` to make the bundles in a folder other than `/imported` | Makes a bundle of every book on the card, imports its chapters, writes each bundle to the card, and reports what that cost | [Importing books on a device](import-check.md) |
| `-DBN_POWER_CHECK=awake`, `light` or `clock`, each in its own build directory | Keeps a record on the card of what happens to the battery, and spends idle time in the way the mode names | [Power](power.md#keeping-a-record-of-the-battery) |
| `-DBN_PLANE_CHECK=ON` | Reads back the panel's two planes whenever the panel comes to rest | [The panel's two planes](panel-and-buttons.md#the-panels-two-planes) |
| `-DBN_WINDOW_CHECK=ON` | Writes windows of a plane, reads them back and times them | [Windows of a plane](panel-and-buttons.md#windows-of-a-plane) |
| `-DBN_GRAY_CHECK=ON` | Shows a picture in the panel's four gray levels, for a person to inspect | [Grays](panel-and-buttons.md#grays) |
| `-DBN_PARTITION_CHECK=ON` | Makes flashing fill the fonts partition with a pattern, which the firmware checks at start | [The partition check](fonts.md#the-partition-check) |
| `-DBN_DRAWING_VIEWER=ON`, plus `-DBN_DRAWING_TOUR=ON` to step through them automatically | Shows the drawings and pictures on the card | [Drawings and pictures on the panel](drawing-viewer.md) |
| `-DBN_TEXT_VIEWER=ON`, plus `-DBN_TEXT_TOUR=ON` to step through it automatically | Shows the text on the card in the faces of the fonts image in the fonts partition | [The text viewer](text-viewer.md) |
| `-DBN_CONTROLS_VIEWER=ON` | Shows a page of sliders that set nothing, in the faces of the fonts image in the fonts partition | [Controls](controls.md) |
| `-DBN_BOOK_VIEWER=ON`, plus `-DBN_BOOK_TOUR=ON` to step through them automatically | Shows the books in the bundles on the card, a page at a time, in the faces of the fonts image in the fonts partition | [The book viewer](book-viewer.md) |
| `-DBN_CRASH_TEST=fault`, `abort`, `oom`, `stack` or `hang` | Crashes on purpose, to produce a crash report | [Diagnostics](diagnostics.md#crash-reports) |

The book, storage, layout, pages and import checks are each a `reader::DeviceCheck` (`reader/device_check.h`), in a part of their own (`checks/`).
No two of them can be combined, and the build rejects a pair, because each would interfere with the other on the card or in its timings.
The power check is a `reader::DeviceCheck` too, and can be combined with any of them.
None of them is in a normal firmware.
The viewers are each a `reader::Screen` (`reader/screen.h`), which the firmware shows in place of the test pattern; the book viewer runs in a shell, which is a screen itself ([Screens](screens.md)).
An entry point sets up a check with its function in `checks/setup.h`, and a viewer with its function in `reader/viewers.h`.
The function allocates the check or the viewer and gives it to the application (`App::Add()`, `App::Show()`), which owns it from then on and calls it only through its interface.
So the application names no check and no viewer, and a firmware built without a switch contains none of that switch's code.

The desktop application runs a check or a viewer when an environment variable is set, and the check's or viewer's document names that variable; for a check, it has the same name as the option.
The window, gray and partition checks have no such variable, and run only on a device.
