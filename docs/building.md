# Building

Run build commands from the repository root, the folder that contains `CMakePresets.json`.

| Goal | Start here |
|---|---|
| Read a sample EPUB without hardware | [Desktop walkthrough](../README.md#try-it-on-your-desktop) or [Windows instructions](#on-windows) |
| Run tests or build the tools | [Host build](#host-build) |
| Read books on a device | [Install the reader on an X4 or X3](#install-the-reader-on-an-x4-or-x3) or [other boards](#other-boards) |
| Test hardware or measure performance | [Device build](#device-build) and [firmware options](#firmwares-that-check-one-thing) |

## Host build

Install CMake 3.25 or newer, Ninja, a C++23 compiler, a C compiler, and zlib's development files.
Ubuntu packages zlib as `zlib1g-dev`, macOS provides it, and the Windows build downloads it.
To include the end-to-end tests, install Python 3 before you configure the build.
On Windows, first open the [Native Tools Command Prompt for your processor](#on-windows).

```sh
cmake --preset host
cmake --build --preset host
ctest --preset host
```

The `host` preset makes a debug build with AddressSanitizer and, except with MSVC, UndefinedBehaviorSanitizer and [the standard library's own checks](checks.md#the-standard-librarys-checks).
For an interactive display, use [the window preset](panel-and-buttons.md#a-window-on-the-desktop).
For a run without a display, [script the buttons and save the panel's images](panel-and-buttons.md#desktop-simulation).

The `host-release` preset runs the same tests in an optimized build without sanitizers, which is closer to the firmware.

`BN_TRACE_LEVEL` selects how much timing data the build records: `0` for none, `1` for top-level spans, `2` for detailed spans (the default), or `3` for [profiling individual turns of the application's loop](turn-timing.md).
Set it when you configure, for example with `cmake --preset host -DBN_TRACE_LEVEL=0` or `tools/idf -DBN_TRACE_LEVEL=1 build`.

### Reusing compiled files

To reuse compiled files, install `ccache` with `brew install ccache` on macOS or `sudo apt install ccache` on Ubuntu, or put `ccache.exe` from the [Windows release](https://ccache.dev/download.html) on `PATH`.
Then configure the build again.

On macOS and Linux, worktrees share compiled files, so the debug information has paths relative to the build directory.
Start a debugger from that directory.
Firmware builds keep the original paths.
If several worktrees fill the cache, raise its limit, for example with `ccache --max-size=20G`.

To turn `ccache` off, configure a host build with `-DBN_CCACHE=OFF`, and build firmware with `tools/idf --no-ccache build`.

### Dependencies and downloads

CMake downloads the dependencies of each build, such as Expat, FreeType, and GoogleTest, and compares each with a pinned hash ([`THIRD_PARTY.md`](../THIRD_PARTY.md)).
The build downloads the fonts of a fonts image only when you build that image ([The presets](fonts.md#the-presets)).
All builds of a checkout, including the firmware's, share the downloads in `.downloads/`, which Git ignores (`cmake/BnDownload.cmake`).
To share another folder among checkouts, set `BN_DOWNLOADS` on CMake's command line or in the environment.

### On Windows

The desktop application runs directly on Windows, without Python, WSL, or a device.

#### Install the tools

1. Install [Git for Windows](https://git-scm.com/install/windows).
2. Install [Visual Studio Community or Build Tools for Visual Studio](https://visualstudio.microsoft.com/downloads/).
   In Visual Studio Installer, select **Desktop development with C++** and include MSVC, a Windows SDK, and **C++ CMake tools for Windows** (includes Ninja).
   If Visual Studio is already installed, choose **Modify** to add missing components.
3. On an Intel or AMD PC, search the Start menu for **x64 Native Tools Command Prompt for VS** and open it.
   If **Settings → System → About → System type** says **ARM-based processor**, use **ARM64 Native Tools Command Prompt for VS** instead.

#### Get the source and build the application

Run these commands in the Native Tools Command Prompt (`cmd.exe`).
If you already have a checkout, change to its root and skip the clone step.

```bat
cd /d "%USERPROFILE%"
git clone https://github.com/chromanaut/biblionaut.git
cd biblionaut
```

Build the desktop application and its fonts, then copy the sample book to the folder that acts as the SD card.

```bat
cmake --preset host-release -B build/demo -DBN_DESKTOP_WINDOW=ON -DBN_BUILD_TESTS=OFF
cmake --build build/demo --target biblionaut-desktop raster-fonts
if not exist build\demo-card\books mkdir build\demo-card\books
copy corpus\gutenberg\pg28885-images-3.epub build\demo-card\books\Alice.epub
```

#### Open the reader

Run these three commands from the repository root.
To read again later, repeat only these commands.

```bat
set "BN_STORAGE=build\demo-card"
set "BN_BOOK=build\demo\fonts\fonts.bnfn"
.\build\demo\app\desktop\biblionaut-desktop.exe --window
```

On the first run, the **Books** screen lists **Alice**.
Press **Enter** to open it, then **Right** twice to reach the first chapter.
Use **Down** and **Up** to turn pages, **Enter** to open the [menu](book-menu.md), and **Esc** to go back.

To add your own EPUBs, copy them directly into `build\demo-card\books` and restart the application.
The folder `build\demo-card` also holds your reading positions and settings, so keep it when you delete other files in `build`.

#### If something goes wrong

| Symptom | What to do |
|---|---|
| `cmake`, `cl`, or `ninja` is missing | Check the [installed components](#install-the-tools), then open a new Native Tools prompt. |
| CMake reports a 32-bit compiler | Open the matching x64 or ARM64 prompt and repeat the configure command with `--fresh` after `cmake`. |
| The window shows a test pattern or no books | Repeat all three [launch commands](#open-the-reader) in the same Command Prompt. |

See [book viewer troubleshooting](book-viewer.md#troubleshooting) for problems with a particular book.

#### Developing on Windows

Use a new Native Tools prompt for the [host build](#host-build), so that the demo's environment variables do not affect the tests.
On ARM PCs, use a native ARM64 build, because AddressSanitizer fails under x64 emulation.
The build gives every program UTF-8 strings and binary output streams (`cmake/BnWindows.cmake`).
`bn-trace` reads a device from its COM port (`bn-trace COM5`).

Use WSL 2 to build and flash firmware with `tools/idf`, and to run `tools/device-port`, `tools/measure-size.py`, `bn-symbolize`, and `tools/queued`.
[Checks](checks.md#on-windows) lists where each check runs.

#### In WSL

Install Ubuntu 26.04, the release that CI's Linux host builds use.
Run this command in PowerShell as administrator, and restart Windows if prompted.

```powershell
wsl --install -d Ubuntu-26.04
```

Open Ubuntu 26.04 from Start and finish creating your Linux user account.
Then clone the repository into Ubuntu's own file system, which is much faster than the Windows checkout through `/mnt/c`.

```sh
sudo apt update
sudo apt install -y git
mkdir -p ~/src
cd ~/src
git clone https://github.com/chromanaut/biblionaut.git
cd biblionaut
tools/setup-ubuntu.sh
source ~/.bashrc
```

`tools/setup-ubuntu.sh` installs everything that the builds and the checks need except ESP-IDF, and sets `CC=gcc-15` and `CXX=g++-15` in `~/.bashrc`.

For firmware, continue with the [X4 and X3 installation guide](#install-the-reader-on-an-x4-or-x3) or [other boards](#other-boards) in this checkout.
For desktop use, follow the [Linux walkthrough](../README.md#try-it-on-your-desktop) from its CMake command.

To bring a branch over from the Windows checkout, run `git fetch /mnt/c/Users/NAME/biblionaut BRANCH`.

#### USB access in WSL

`tools/setup-ubuntu.sh` adds your Linux account to the `dialout` group.
If the script reports that it added you, save your work in all WSL sessions, run `wsl --shutdown` in PowerShell, and open Ubuntu again.

Connect the device, open PowerShell as administrator, and install [usbipd-win](https://learn.microsoft.com/en-us/windows/wsl/connect-usb).

```powershell
winget install --interactive --exact dorssel.usbipd-win
usbipd list
```

An X4 or X3 appears as a USB JTAG/serial debug unit (`303a:1001`).
Run `usbipd bind --busid BUS` once in the administrator prompt to share the device, and replace `BUS` with the device's bus ID.
Each time you use the device, run this command in an ordinary PowerShell window, and leave it running.

```powershell
usbipd attach --wsl --busid BUS --auto-attach
```

Keep `--auto-attach`, because the device leaves the bus at every reset, and both flashing and `bn-trace` reset it.
In Ubuntu, run `tools/device-port --list` to verify that the device is visible before you flash it.
To return the device to Windows, run `usbipd detach --busid BUS`.

Keep the computer awake during a long capture, because the USB link stops when Windows sleeps.
If you interrupt the capture after the link stops, the capture can hang until you run `wsl --shutdown`.
To continue the capture without restarting the device, use `bn-trace --no-reset`.

## Install the reader on an X4 or X3

These instructions are for the original Xteink X4 and the X3 with a UC8253 controller.
Check [device compatibility](devices.md) first, especially for the X4 Classic, X4 Pro, and later X3 panels.

**Flashing replaces the existing firmware, bootloader, and partition table.**

### Prepare the card and build

Create a folder called `books` at the root of a writable [FAT card](storage.md#prepare-an-sd-card), and copy EPUBs directly into it.
Leave the EPUBs there, because the viewer reads pictures from them and rebuilds its own files from them.

On macOS or Linux, install the [host prerequisites](#host-build) and the `patch` utility, then run these commands.
On Windows, build in [WSL](#in-wsl) and [attach the device over USB](#usb-access-in-wsl) before you flash it.
The first command downloads a few gigabytes into `.esp/`.

```sh
tools/setup-idf.sh
cmake --preset host-release
cmake --build --preset host-release --target fonts
tools/idf -DBN_BOOK_VIEWER=ON build
```

The `fonts` target builds the [fonts partition](fonts.md#built-in-font-partition).
To use your own serif or sans, see [Choose reading fonts for a device](fonts.md#choose-reading-fonts-for-a-device).

The firmware draws text with FreeType.
Portions of this software are copyright The FreeType Project (https://freetype.org).
All rights reserved.

### Flash the firmware and fonts

Connect the device over USB and run `tools/device-port --list`.
Replace `PORT` in both commands with the serial port from the third column, or use a [device name](#which-device).

```sh
tools/idf -p PORT -DBN_BOOK_VIEWER=ON flash
tools/idf -p PORT -DBN_FONTS_IMAGE="$PWD/build/host-release/builtin/fonts.bin" fonts-flash
```

Start the device with the card inserted.
Press **Confirm** to open a book, **Down** to turn a page, and **Confirm** again to open the [menu](book-viewer.md#the-menu).
If you see a test pattern or an empty library, check [troubleshooting](book-viewer.md#troubleshooting).

To update only the firmware, run `flash`.
To update only the fonts, flash `builtin/fonts-update.bin`, which keeps the glyphs that the device has stored ([Fonts on a device](fonts.md#fonts-on-a-device)).
At startup, the firmware checks the fonts partition and reports an incompatible one over USB.

### Give someone a firmware

Most of the licenses require that their notices go with every copy ([`THIRD_PARTY.md`](../THIRD_PARTY.md#notices-that-go-with-a-firmware)).
The builds write those notices.
Give all four files together:

| File | Contents |
|---|---|
| `app/firmware/build/biblionaut.bin` | The firmware (also `bootloader/bootloader.bin` and `partition_table/partition-table.bin` for a first installation) |
| `app/firmware/build/biblionaut-notices.txt` | The notices for the firmware and its bootloader |
| `build/host-release/builtin/fonts.bin` | The fonts image |
| `build/host-release/builtin/fonts-notices.txt` | The notices for the fonts image |

Take each notices file from the build that made its binary, because another board or preset has other contents.
Before you distribute an image made from the `plex` or `source` preset, rename its families ([Fonts in a firmware](../THIRD_PARTY.md#fonts-in-a-firmware)).

## Device build

Install ESP-IDF once with `tools/setup-idf.sh`.
The script installs the pinned release, and the compilers for every chip, under `.esp/`, which Git ignores.

```sh
tools/idf build
```

Without a [build option](#firmwares-that-check-one-thing), the firmware shows a test pattern.
CMake keeps the options for viewers and checks in the build directory, so turn an option off explicitly: `tools/idf -DBN_BOOK_VIEWER=OFF build`.

To flash this build and open the monitor, first [give the device a name](#which-device):

```sh
tools/idf --device x4 flash monitor
```

`tools/idf` runs `idf.py` on `app/firmware` and passes its arguments through, except `--device` ([Which device](#which-device)) and `--board` ([Other boards](#other-boards)).

The firmware build also needs the computer's own C and C++ compilers, for a tool that makes the hyphenation table.
It applies `app/firmware/fatfs.patch` to a private copy of FatFS for [faster directory writes](storage.md#creating-and-growing-directories).
`app/firmware/fatfs.cmake` first compares the SHA-256 of ESP-IDF's `ff.c` with the expected one.
If an update of ESP-IDF changes that file, review its changes and the patch before you update the hash.

### Settings

ESP-IDF writes `app/firmware/sdkconfig` in the first build and keeps it.
**After a change to a defaults file or to the pinned ESP-IDF, delete `sdkconfig` and build again.**
Until then, `tools/check-sdkconfig.py` stops the build and lists the settings that differ from the defaults.

`sdkconfig.defaults` has the settings that all chips share, and `sdkconfig.defaults.CHIP` has the settings of a single chip.
Every firmware also reads `sdkconfig.power` for its power management.
The picture job check and the import job check also read `sdkconfig.jobs`, so each needs its own build directory with its own `sdkconfig`.

The comments in those files explain each setting.
These affect performance most:

- **The firmware is compiled at `-O2`, with ESP-IDF's assertions on.**
  Measure times only in such a build: at ESP-IDF's default, `-Og`, the inflater runs a third slower.
- **Some of ESP-IDF's code stays in flash, or comes from the chip's ROM**, to leave more RAM for the heap.
  The heap's own functions stay in RAM, because the setting that moves them to flash also moves the SPI driver's interrupt handler, which slows reads from the card.
- **The ESP32-S3's two caches have their largest sizes.**
  An import runs more code than the default instruction cache holds, and the larger caches cut the time of imports by about a quarter on an Eegoread A4.
- **The ESP32-S3 does not run its code from PSRAM** (`CONFIG_SPIRAM_XIP_FROM_PSRAM`).
  The copy into PSRAM would lengthen every start, and a device with this chip switches off to sleep and starts again when it wakes.
- **The bootloader does not verify the firmware after a power-on, and ESP-IDF does not test the PSRAM**, so that a device wakes sooner ([How a start is kept short](power.md#how-a-start-is-kept-short)).

### The notices

A firmware build writes `biblionaut-notices.txt` in the build directory: the copyright notices and license texts of everything in the firmware and its bootloader.
The table `PARTS` in `tools/firmware-notices.py` lists each project's files, copyright holders, and licenses.
The build fails if a linked file names a copyright holder that the table lacks, or if a linked library belongs to no project:

```
error: the firmware links files whose license no part of PARTS in tools/firmware-notices.py accounts for:
  idf:components/log/new.c is copyright 2026 A. N. Other
```

Read that file's license, then add its project to the table, to `THIRD_PARTY.md`, and to the About list (`settings/src/about.cpp`).
The script finds a holder only in the notice at the start of a file, so if you copy values from another project, add the file to the table yourself.

Each firmware build also compares the license texts that the [About list](book-menu.md#license-texts) shows, in `third_party/licenses/about`, with its own license files.
If one differs, the build fails.
Then run `tools/firmware-notices.py --shown BUILD`, read what changed, and commit it.

### What flashing writes

`flash` replaces the bootloader, the partition table, and the firmware.
The partition table (`app/firmware/partitions.csv`) reserves nearly 2 MB for the firmware and the next 14 MB for the fonts partition.
CI limits the flash and the RAM that the firmware uses ([The firmware's size](checks.md#the-firmwares-size)).

`fonts-flash` writes the fonts partition ([Fonts on a device](fonts.md#fonts-on-a-device)).
`flash` also overwrites that partition in a build of the [partition check](fonts.md#the-partition-check) or the [render check](render-check.md), so flash the fonts image again after either check.

### When to reset or flash

**Reset or flash a device only while its firmware is idle**: the panel has stopped changing, and no tour or check is running.
Flashing resets the chip immediately.
`bn-trace` also does, unless you pass `--no-reset`.

A reset during a refresh can leave the panel's high voltages on.
On the T5 and the Metalio E-Ink 4 Plus, the crash handler lowers the voltages after a crash, but a reset over USB bypasses it.
An expander then keeps the voltages on until a firmware runs and finds the board again ([Crashes during a refresh](t5.md#crashes-during-a-refresh)).
No firmware runs while you flash the chip, so the voltages stay on for the whole flash.
On the Eegoread A4 and A4 Lite, the panel's controller does not restart with the processor, and leaves its voltages on after it finishes the refresh.

### Which device

One firmware runs on both the X4 and the X3, but their panel controllers interpret commands differently.

**Each device has a name.**
`tools/device-port` finds a device's port by its name in `~/.config/biblionaut/devices`, or in the file that `BN_DEVICES` names.
The list describes your own hardware, so it stays outside the repository:

```
x4 02:00:00:00:00:04 xteink
x3 02:00:00:00:00:03 xteink
t5 02:00:00:00:00:05 t5
```

Each line has a unique name, the device's MAC address (`tools/device-port --list` shows it), and its board as `--board` names it.
If you leave out the board, `tools/idf` cannot check it.

If more than one device is attached, `tools/idf` rejects every command that reaches a device unless you select one with `--device`, `-p`, or `ESPPORT`:

```
$ tools/idf flash
error: 2 devices are attached; select one with --device NAME (or -p PORT):
  x4 02:00:00:00:00:04 /dev/cu.usbmodem101 xteink
  x3 02:00:00:00:00:03 /dev/cu.usbmodem1101 xteink
```

`tools/idf` also rejects a command for one board if the list gives the device a different board.
ESP-IDF detects such a mismatch only if the chips differ.
`tools/idf` rejects the debuggers (`openocd` and the `gdb` commands) while more than one device is attached, because OpenOCD ignores the port.

**Do not move cables while one command builds and flashes.**
`tools/idf` finds the port before it builds, and on macOS the port's name depends on the USB connection.
If you attach another device to that connection during the build, `tools/idf` flashes that device.

`tools/device-port NAME` prints a port to pass to `bn-trace` or esptool.
If `tools/device-port` cannot list the devices, as in a container without udev, pass the port to `tools/idf` with `-p`.

**The firmware detects the device it runs on.**
Before it drives the panel, the firmware looks for three chips of the X3 on GPIO 20 and 0: the fuel gauge, the clock, and the motion sensor (`hw/xteink/board.h`).
If at least two of them return plausible values, twice in a row, the device is an X3.
Otherwise, it is an X4, which uses those pins for USB detection and the battery voltage.
The firmware's first line of output ends in `(x4)` or `(x3)`.

Each panel driver checks the device again when it starts.
On the wrong device, `Start()` sends no command, keeps the panel deselected, records a `hw/wrong_device` event in the trace, and fails.

### Other boards

[Prepare the card and the host tools](#prepare-the-card-and-build) as for the X4.
To read books, add `-DBN_BOOK_VIEWER=ON` and the board's panel option to the build command.
Use the same `--board` in every `tools/idf` command, including `flash` and [`fonts-flash`](fonts.md#fonts-on-a-device).

| Board | `--board` | Panel option for reading |
|---|---|---|
| Xteink X4 and X3 (ESP32-C3) | `xteink` (default) | None needed |
| [LilyGo T5 S3 Pro Lite](t5.md) (ESP32-S3) | `t5` | `-DBN_T5_PANEL=ON` |
| [M5Stack PaperS3](papers3.md) (ESP32-S3) | `papers3` | `-DBN_PAPERS3_PANEL=ON` |
| [Metalio E-Ink 4 Plus](metalio4plus.md) (ESP32-S31) | `metalio4plus` | `-DBN_METALIO4PLUS_PANEL=ON` |
| [Eegoread A4 and A4 Lite](eegoreada4.md) (ESP32-S3) | `eegoreada4` | None needed |
| [Metalio E-Ink 4](metalio4.md) (ESP32-S3) | `metalio4` | None needed |

**Flash a firmware that drives the panel of a T5, PaperS3, or Metalio E-Ink 4 Plus only while the device's owner watches the panel.**
That includes every build with one of the panel options above, with `-DBN_T5_FIRST_LIGHT=ON` ([First light](t5.md#first-light)), or with `-DBN_METALIO4PLUS_MEASURE_VCOM=ON` ([Measuring VCOM](metalio4plus.md#measuring-vcom)).

The Eegoread build needs [LLVM with the SPARC target](eegoreada4.md#touch), to assemble the touch controller's program.
An E-Ink 4 Plus without a front light needs `-DBN_METALIO4PLUS_LIGHT=OFF` ([The front light](metalio4plus.md#the-front-light)).

Each board has its own build directory and settings, because ESP-IDF keeps the settings of only one chip in a directory:

```
tools/idf --board t5 build
tools/idf --board t5 --device t5 flash
tools/check-firmware-size.py app/firmware/build-t5
```

Pass that directory to every check that reads a build, and to `tools/measure-size.py` with `--build`.
Put build options after `--board`.

**Each of these firmwares drives only its own board.**
At start, the firmware probes its I2C pins for the board's parts, and drives no other pin until it finds them (`hw/esp32/i2c_board.h`).
A probe looks for the parts twice, 2 ms apart, and fails if any transfer fails.
A transfer can fail because a part is still starting, or because a part holds the data line low after an interrupted transfer.
After a failed probe, the firmware closes the bus, clocks the data line free, waits 5 ms, and probes again, up to three times.
If every probe fails, the firmware uses none of the board's pins until it restarts.

Do not free the bus with ESP-IDF's `i2c_master_bus_reset()`, because its extra clocks can make an expander switch on a panel's voltages (`hw/esp32/bare_i2c_pins.h`).

#### An ESP32-S3 that stays in download mode

After you put an ESP32-S3 in download mode with its BOOT and reset buttons, it can return to that mode at every restart over USB.
The ROM then prints only `boot:0x21 (DOWNLOAD(USB/UART0))`, because a restart over USB does not read the BOOT pin again.
A watchdog reset makes the ROM read the pin again:

```
.esp/tools/python_env/*/bin/python -m esptool --chip esp32s3 -p PORT --after watchdog-reset read-mac
```

### Firmwares that check one thing

A build option makes a firmware that checks one thing on a device, or that shows something other than the test pattern.

| Option | What the firmware does | Described in |
|---|---|---|
| `-DBN_BOOK_CHECK=ON`, plus `-DBN_BOOK_CHECK_BRIEF=ON` for a brief run | Reads every book on the card, and reports the results and their cost | [Book check](book-check.md) |
| `-DBN_STORAGE_CHECK=ON` | Reads and writes files on the card | [Storage](storage.md#the-storage-check) |
| `-DBN_LAYOUT_CHECK=ON` | Times the layout code, and lays out the text of real books | [Layout check](layout-check.md) |
| `-DBN_PAGES_CHECK=ON` | Lays out the chapters of the card's bundles in pages, and times them | [Pages check](pages-check.md) |
| `-DBN_IMPORT_CHECK=ON`, plus `-DBN_IMPORT_CHECK_FOLDER=FOLDER` for a folder other than `/imported` | Imports every book on the card, and reports the cost | [Import check](import-check.md) |
| `-DBN_POWER_CHECK=awake`, `light`, or `clock`, each in its own build directory | Records the battery's state on the card | [Power](power.md#keeping-a-record-of-the-battery) |
| `-DBN_PLANE_CHECK=ON` | Reads back the panel's two planes whenever the panel becomes idle | [Planes](panel-and-buttons.md#the-panels-two-planes) |
| `-DBN_WINDOW_CHECK=ON` | Writes windows of a plane, reads them back, and times them | [Windows](panel-and-buttons.md#windows-of-a-plane) |
| `-DBN_GRAY_CHECK=ON` | Shows a picture in the panel's four gray levels, to inspect | [Grays](panel-and-buttons.md#grays) |
| `-DBN_CLOCK_CHECK=ON` | Lets a computer read and set the device's clock over USB at start | [Clock check](wall-clock.md#the-clock-check) |
| `-DBN_PARTITION_CHECK=ON` | Checks at start the pattern that flashing wrote to the fonts partition | [Partition check](fonts.md#the-partition-check) |
| `-DBN_RENDER_CHECK=ON`, with `-DBN_RENDER_CHECK_FONTS` naming font files | Draws glyphs from the font files that flashing wrote to the fonts partition, and times them | [Render check](render-check.md) |
| `-DBN_SHAPING_CHECK=ON` | Shapes and draws samples of several scripts, and compares them with stored results | [Shaping check](fonts.md#multilingual-shaping-check) |
| `-DBN_PARAGRAPH_CHECK=/path/to/paragraph.bin` | Times paragraph layout and drawing on an X4 | [Paragraph check](render-check.md#the-x4-paragraph-check) |
| `-DBN_PICTURE_JOB_CHECK=ON` | Times the decoding and dithering of two covers with and without the second core | [Dithering](pictures.md#dithering-on-the-second-core) |
| `-DBN_IMPORT_JOB_CHECK=ON` | Times chapter imports with and without the second core | [Parsing](book-importer.md#parsing-chapter-text-on-the-second-core) |
| `-DBN_DRAWING_VIEWER=ON`, and `-DBN_DRAWING_TOUR=ON` to step automatically | Shows the drawings and pictures on the card | [Drawing viewer](drawing-viewer.md) |
| `-DBN_CONTROLS_VIEWER=ON`, with the `raster-fonts` image in the fonts partition | Shows a page of sliders that set nothing | [Controls](controls.md#the-controls-viewer) |
| `-DBN_BOOK_VIEWER=ON`, and `-DBN_BOOK_TOUR=ON` to turn pages automatically | Shows the library and the books in `/books` | [Book viewer](book-viewer.md) |
| `-DBN_BOOK_RESPONSIVENESS=ON` with the book viewer and `-DBN_TRACE_LEVEL=3` | Times scripted presses in two test books | [Responsiveness](x4-responsiveness.md) |
| `-DBN_GLYPH_TRIAL=ON` with the book viewer, the tour, and `-DBN_RUNTIME_BOOK=path` | Compares the reader's fonts and glyph caches on an embedded sample EPUB | [Built-in fonts](render-check.md#built-in-fonts-on-x4) |
| `-DBN_LIVE_FONTS=ON` with the book viewer | Reads `/books` with the built-in font files, and keeps its reading data separate | [Interactive reader](render-check.md#interactive-reader-on-x4) |
| `-DBN_CRASH_TEST=fault`, `abort`, `oom`, `stack`, or `hang` | Crashes on purpose, to produce a crash report | [Crash reports](diagnostics.md#crash-reports) |

The controls viewer needs a serif or a sans face, which the book viewer's image lacks.
Build the target `raster-fonts` with the `host-release` preset, and flash `build/host-release/fonts/fonts.bnfn` with `fonts-flash`.
Flash the book viewer's fonts again afterward.

The build accepts only one of the book, storage, layout, pages, and import checks, because two checks would disturb each other's card or timings.
The power check combines with any of them.
Build each of the shaping, picture job, and import job checks in a separate directory.
The two job checks need an ESP32-S3 or an ESP32-S31.

The desktop application also runs the plane check, the power check, and those five checks (`checks/setup.h`).
To run a check there, set the environment variable that has the option's name.
For a viewer (`app/viewers.h`), set `BN_BOOK`, `BN_CONTROLS`, or `BN_DRAWINGS`.
The desktop application does not run the other checks.
