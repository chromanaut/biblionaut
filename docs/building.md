# Building

Choose what you want to do.
Run build commands from the repository root, the folder containing `CMakePresets.json`.

| Goal | Start here |
|---|---|
| Read a sample EPUB without hardware | [Desktop walkthrough](../README.md#try-it-on-your-desktop) or [Windows instructions](#on-windows) |
| Run tests or build command-line tools | [Host build](#host-build) |
| Read books on a device | [Install the reader on an X4 or X3](#install-the-reader-on-an-x4-or-x3) or [other boards](#other-boards) |
| Test hardware or measure performance | [Device build](#device-build) and [firmware options](#firmwares-that-check-one-thing) |

## Host build

Install CMake 3.25 or newer, Ninja, a C++23 compiler, and a C compiler.
The build needs zlib and an internet connection for the initial downloads.
On Linux, install the zlib development package (`zlib1g-dev` on Ubuntu).
On macOS, the system provides zlib.
The Windows build downloads it.
Install Python 3 before configuring if you want to run the end-to-end tests.
On Windows, first open the [Native Tools Command Prompt for your processor](#on-windows).

```sh
cmake --preset host
cmake --build --preset host
ctest --preset host
```

The `host` preset builds a debug executable with AddressSanitizer and, outside MSVC, UndefinedBehaviorSanitizer and [the standard library's own checks](checks.md#the-standard-librarys-checks).
Run `./build/host/app/desktop/biblionaut-desktop` for a startup check.
It prints the version and exits.
Use [the window preset](panel-and-buttons.md#a-window-on-the-desktop) for an interactive display or [script buttons and save panel images](panel-and-buttons.md#desktop-simulation) for a headless run.

For an optimized build without sanitizers, substitute `host-release` for `host` in all three commands.
It runs the same tests and more closely matches the firmware build.

`BN_TRACE_LEVEL` sets how much timing data to collect.
Choose `0` for no trace records, `1` for top-level spans, `2` for detailed traces (the default) or `3` for [profiling individual turns](turn-timing.md).
Pass it when configuring, for example `cmake --preset host -DBN_TRACE_LEVEL=0` or `tools/idf -DBN_TRACE_LEVEL=1 build`.

### Reusing compiled files

Install `ccache` before configuring to reuse compiled files across clean builds.
Use `brew install ccache` on macOS or `sudo apt install ccache` on Ubuntu (`tools/setup-ubuntu.sh` already includes it).
On Windows, put `ccache.exe` from the [Windows release](https://ccache.dev/download.html) on `PATH` before configuring.
With MSVC and Ninja, the build embeds debug information in each object (`/Z7`) so it can restore objects independently.
Specifying your own MSVC debug information format or compiler launcher leaves that setup to you.
Reconfigure an existing host build with `cmake --preset host` after installing or removing it.
On macOS and Linux the host presets also reuse objects between worktrees by making source and debug paths relative to the build directory.
Run a debugger from that directory to resolve those paths.
The tidy and fuzz presets skip this setup, and a compiler launcher you supply to CMake takes precedence.

`tools/idf` enables ESP-IDF’s own support for `ccache` when installed.
Each firmware build keeps its original paths for debugging.
Run `ccache --show-stats` to see hits and misses.
If several worktrees or presets fill the cache, `ccache --max-size=20G` raises the limit to 20 GB for all projects using that cache.
To turn caching off, configure with `cmake --preset host -DBN_CCACHE=OFF` or run `tools/idf --no-ccache build` for firmware.
The host setting lasts until you change it back with `-DBN_CCACHE=ON`.
For firmware, set `IDF_CCACHE_ENABLE=0` in the environment to keep it off.

### Dependencies and downloads

CMake verifies each download against a pinned hash.
The default host configuration fetches these dependencies.

- Expat, the XML parser written in C
- Unicode character data for [combining marks](mark-composer.md) and [case conversion](text-caser.md)
- TeX’s American English [hyphenation patterns](hyphenation.md)
- FreeType, which draws glyphs for [`bn-font`](fonts.md)
- GoogleTest, Unicode normalization tests, and Courier Prime fonts for the tests

A build with tests downloads two more font files when it builds, not when it configures, for the kerning tests.
A build downloads the fonts of a fonts image only when it makes that image (see [The presets](fonts.md#the-presets)).
The tests use zlib to check the inflater and create ZIP files.
`bn-font` uses it to estimate the compressed size of a fonts image.
CMake skips most end-to-end tests if it cannot find Python 3.
One test generates extra cases if it finds a `zip` command.
A build of the desktop application with its window also downloads SDL (see [A window on the desktop](panel-and-buttons.md#a-window-on-the-desktop)).

The build keeps everything it downloads in `.downloads/` at the top of the checkout, which git ignores, in a folder named for each file's SHA-256 (`cmake/BnDownload.cmake`).
Every build in the checkout, including the firmware build, uses its files from there, so the build downloads each file once, and a new build folder downloads nothing that another build already has.
The Linux check's builds in Docker use the folder too: it is the only part of the checkout they write to.
`BN_DOWNLOADS`, set on CMake's command line or in the environment, names a different folder, which several checkouts can share.
The build checks a file against its hash every time it uses the file from there, and downloads the file again if it does not match.
If a download fails, the build tries it up to five times in all, waiting 30 seconds in total between the attempts, before it gives up and reports why: now and then a server answers with an error, or a transfer is cut short.
CI keeps the folder from one run to the next ([CI's downloads](checks.md#cis-downloads)).

### On Windows

The desktop reader runs directly on Windows.
You need an internet connection for the first build, but you can try the included copy of *Alice’s Adventures in Wonderland* without Python, WSL, or a device.

#### Install the tools

1. Install [Git for Windows](https://git-scm.com/install/windows).
2. Install [Visual Studio Community or Build Tools for Visual Studio](https://visualstudio.microsoft.com/downloads/).
   In Visual Studio Installer, select **Desktop development with C++** and include MSVC, a Windows SDK, and **C++ CMake tools for Windows** (includes Ninja).
   If Visual Studio is already installed, choose **Modify** to add missing components.
3. On an Intel or AMD PC, search the Start menu for **x64 Native Tools Command Prompt for VS** and open it.
   If **Settings → System → About → System type** says **ARM-based processor**, use **ARM64 Native Tools Command Prompt for VS** instead.

#### Get the source and build the reader

Use the Native Tools Command Prompt (`cmd.exe`) to clone and build.
If you already have a checkout, change to its root and skip the clone step.

```bat
cd /d "%USERPROFILE%"
git clone https://github.com/chromanaut/biblionaut.git
cd biblionaut
```

Build the reader and its fonts, then copy the sample book to the folder that acts as the SD card.
This uses an optimized build in `build\demo` and skips the test suite.
CMake downloads SDL, zlib, and the fonts automatically.

```bat
cmake --preset host-release -B build/demo -DBN_DESKTOP_WINDOW=ON -DBN_BUILD_TESTS=OFF
cmake --build build/demo --target biblionaut-desktop raster-fonts
if not exist build\demo-card\books mkdir build\demo-card\books
copy corpus\gutenberg\pg28885-images-3.epub build\demo-card\books\Alice.epub
```

#### Open the reader

Run these three commands from the repository root.
To read again later, open Command Prompt, run `cd /d "%USERPROFILE%\biblionaut"` if you cloned there, and repeat just these commands.

```bat
set "BN_STORAGE=build\demo-card"
set "BN_BOOK=build\demo\fonts\fonts.bnfn"
.\build\demo\app\desktop\biblionaut-desktop.exe --window
```

The simulated X4 takes a few seconds to refresh.
On the first run the **Books** screen lists **Alice**.
Press **Enter** to open it, then **Right** twice to reach “Down the Rabbit-Hole”.
Use **Down** and **Up** to turn pages, **Enter** to open the [menu](book-menu.md), and **Esc** to go back.
Close the window to quit.

To add your own EPUBs, copy them directly into `build\demo-card\books` and restart the reader.
If it resumes your last book, press **Enter** and choose **Books**.
The simulated card also holds your reading positions and settings, so keep it if you clean out `build`.

<details>
<summary>Launch from PowerShell after building</summary>

From the repository root, use PowerShell’s environment variable syntax.

```powershell
$env:BN_STORAGE = 'build\demo-card'
$env:BN_BOOK = 'build\demo\fonts\fonts.bnfn'
.\build\demo\app\desktop\biblionaut-desktop.exe --window
```

</details>

#### If something goes wrong

| Symptom | What to do |
|---|---|
| `cmake`, `cl`, or `ninja` is missing | Check the [installed components](#install-the-tools), then open a new Native Tools prompt. Run `where cmake`, `where cl`, and `where ninja` to check the paths. |
| CMake reports a 32-bit compiler | Open the matching x64 or ARM64 prompt and repeat the configure command with `--fresh` after `cmake`. |
| CMake cannot find the presets | Run `dir CMakePresets.json` to check that you are in the repository root. |
| The window shows a test pattern or no books | Repeat all three [launch commands](#open-the-reader) in the same Command Prompt. Check that `BN_BOOK` points to the fonts image and `BN_STORAGE` to the folder containing `books`. |

See [book viewer troubleshooting](book-viewer.md#troubleshooting) for problems with a particular book.

#### Developing on Windows

Install Python 3 before configuring the [host build](#host-build) to include the end-to-end tests.
Use a new Native Tools prompt so the demo’s environment variables do not affect the tests.
After building `host`, run `.\build\host\app\desktop\biblionaut-desktop.exe` for the version check.

MSVC has AddressSanitizer but no undefined-behavior sanitizer, so the `host` and `window` presets check less on Windows than elsewhere.
On Arm PCs, AddressSanitizer requires a native ARM64 build because it fails under x64 emulation.
`cmake --preset window -DBN_SANITIZE=OFF` configures the window's build without AddressSanitizer.
On Windows, the build sets each program's code page to UTF-8 and makes its standard output and error binary (`cmake/BnWindows.cmake`), so that it reads names and writes lines as it does on the other systems.
The desktop and the tools use `hw/read_file.h` from the host-only `bn_host_files` library to read whole files.
For card access, `hw/desktop/host_files.h` has a separate implementation for each kind of system.
`bn-trace` reads a device from its COM port (`bn-trace COM5`), and when the command names no port, it finds the device as it does elsewhere.
Windows cannot hold any of the file names that a card cannot hold, and it creates links only for an administrator or in its developer mode, so the card's tests cover less there.

Use WSL 2 to build and flash firmware with `tools/idf`, run `tools/device-port`, `tools/measure-size.py`, and `bn-symbolize`, or schedule heavy checks with `tools/queued`.
[Checks](checks.md#on-windows) lists which check runs where.

#### In WSL

To install Ubuntu 26.04, the release that CI's Linux builds use, run this command in PowerShell as administrator and restart Windows if prompted.

```powershell
wsl --install -d Ubuntu-26.04
```

Open Ubuntu 26.04 from Start and finish creating your Linux user account.
Run the following in Ubuntu to keep the Linux build in its own checkout.
Building under `~/src` is much faster than accessing the Windows checkout through `/mnt/c`.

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

For firmware, continue with the [X4 and X3 installation guide](#install-the-reader-on-an-x4-or-x3) or [other boards](#other-boards) in this checkout and [set up USB access](#usb-access-in-wsl) before flashing.
For desktop use, follow the [Linux walkthrough](../README.md#try-it-on-your-desktop) starting at the CMake command.

`tools/setup-ubuntu.sh` installs the host tools, SDL, and ESP-IDF prerequisites, and the LLVM tools pinned in `tools/llvm-version`.
It also sets `CC=gcc-15 CXX=g++-15` in `~/.bashrc`.
The last command selects these compilers in the current shell.
The same setup script works on Ubuntu 26.04 outside WSL.

With GCC 15 on Ubuntu 26.04, you can run the [Linux checks](checks.md#on-windows) directly in WSL without Docker.
For firmware fonts, use the `host-release` preset as in the installation guide.
Generating the image with a debug build of `bn-font` and both sanitizers can take more than half an hour.

To bring commits from the Windows checkout into Ubuntu, push from one and pull into the other, or fetch directly from the Windows folder.
For example, replace `NAME` and `BRANCH` in `git fetch /mnt/c/Users/NAME/biblionaut BRANCH` with your Windows profile folder name and branch.

#### USB access in WSL

Skip this step if you only want to build the firmware.
For flashing, `tools/setup-ubuntu.sh` adds your Linux account to the `dialout` group.
If the script reports that it added you, save your work in all WSL sessions and run `wsl --shutdown` in PowerShell.
Reopen Ubuntu, run `cd ~/src/biblionaut` and leave Ubuntu running.

Connect the reader and open PowerShell as administrator.
Install [usbipd-win](https://learn.microsoft.com/en-us/windows/wsl/connect-usb) once, then list the devices.

```powershell
winget install --interactive --exact dorssel.usbipd-win
usbipd list
```

Find the reader in the list and replace `BUS` below with its bus ID.
An X4 or X3 appears as a USB JTAG/serial debug unit (`303a:1001`).
Run `usbipd bind --busid BUS` once in the administrator prompt to share the device.
Each time you use the device, run the following in an ordinary PowerShell window and leave it running while you flash from Ubuntu.

```powershell
usbipd attach --wsl --busid BUS --auto-attach
```

The device leaves the bus and comes back at every reset, and both flashing and `bn-trace` reset it.
Without `--auto-attach`, the device returns to Windows at the first reset, and whatever runs after that reset, in the same command or the next, finds nothing.
With it, `tools/idf --device x4 flash`, its `fonts-flash`, and the Linux build's `bn-trace` work in WSL as they do on Linux.
In Ubuntu, run `tools/device-port --list` from the checkout to verify that the reader is visible before flashing.
`tools/device-port` finds the device in `/dev/serial/by-id`, which udev fills in, because Ubuntu 26.04 in WSL runs systemd.
The MAC address that the list of devices records for a device is the device's USB serial number, which Windows also shows.
In PowerShell, run `Get-PnpDevice -PresentOnly | Where-Object InstanceId -like 'USB\VID_303A*'`; the serial number is the end of an InstanceId, after its last backslash.
While WSL holds the device, Windows has no COM port for it; `usbipd detach --busid BUS` returns it to Windows.
The Windows build's `bn-trace` reads a device that Windows holds from its COM port.
When Windows goes to sleep, as a laptop left alone does after some minutes, the link stops, and a capture then waits on a device that it no longer hears from.
A capture that someone stops while it waits can hang in the kernel, on a USB request that never finishes, until WSL shuts down (`wsl --shutdown`).
So keep the computer awake during a long capture (PowerToys' Awake does this).
The device keeps running meanwhile.
`--auto-attach` makes usbipd attach the device again whenever it sees the device detach, and `bn-trace --no-reset` resumes a capture without restarting the device.

## Install the reader on an X4 or X3

These instructions cover the original Xteink X4 and the X3 with a UC8253 controller.
Check [device compatibility](devices.md) first, especially for the X4 Classic, X4 Pro, and later X3 panels.
For a different board, follow [Other boards](#other-boards).

**Flashing replaces the existing firmware, bootloader, and partition table.**
You can build both files and try the [desktop reader](../README.md#try-it-on-your-desktop) without connecting a device.

### Prepare the card and build

Use a writable [FAT card](storage.md#prepare-an-sd-card).
Create a folder called `books` at its root and copy EPUBs directly into it.
Leave the EPUBs there so the viewer can load illustrations and rebuild its cache.

On macOS or Linux, install the [host prerequisites](#host-build) and the `patch` utility, then run the following from the repository root.
On Windows, build in [WSL](#in-wsl) and [attach the reader over USB](#usb-access-in-wsl) before flashing.
The first command installs ESP-IDF and its compilers once under `.esp/` and downloads a few gigabytes.

```sh
tools/setup-idf.sh
cmake --preset host-release
cmake --build --preset host-release --target fonts
tools/idf -DBN_BOOK_VIEWER=ON build
```

To use your own serif or sans on a device, see [Choose reading fonts for a device](fonts.md#choose-reading-fonts-for-a-device).
The `fonts` target builds the [reader partition](fonts.md#built-in-font-partition) with thirteen reading and symbol files, their measurement plans, fifteen script fonts, and Barlow for the interface.
The reader draws book text on demand with FreeType.
Portions of this software are copyright The FreeType Project (https://freetype.org).
All rights reserved.
The same firmware detects the X4 or X3 at startup.

### Flash the firmware and fonts

Connect the reader over USB and run `tools/device-port --list`.
Identify the intended device and replace `PORT` in both commands with its serial port from the third column.
You can also use a [configured device name](#which-device) instead of a port.

```sh
tools/idf -p PORT -DBN_BOOK_VIEWER=ON flash
tools/idf -p PORT -DBN_FONTS_IMAGE="$PWD/build/host-release/builtin/fonts.bin" fonts-flash
```

Start the reader with the card inserted.
The first launch opens the library.
Press **Confirm** to open a book, **Down** to turn a page, and **Confirm** again to open the [menu](book-viewer.md#the-menu).
If you see a test pattern or an empty library, check [troubleshooting](book-viewer.md#troubleshooting).

A normal firmware update leaves the [fonts partition](fonts.md#fonts-on-a-device) intact.
Install the full `builtin/fonts.bin` on first use or when upgrading from a bitmap-only image.
The reader checks for a version 7 pack at startup and reports an incompatible image over USB before opening the library.
Once the matching pack is installed, `flash` alone updates the firmware.
For later font changes, `builtin/fonts-update.bin` preserves the last MiB of cached pictures.
Update the pack alongside the firmware when moving from an earlier reader without script fonts.
The ordinary book viewer includes [text shaping and embedded font selection](fonts.md#embedded-fonts-in-the-book-viewer) on every board.
A new layout can trigger a recount when the reader opens an existing book.

### Give someone a firmware

A firmware and a fonts image hold other people's work, and most of its licenses require that their notices go with every copy ([`THIRD_PARTY.md`](../THIRD_PARTY.md#notices-that-go-with-a-firmware)).
The builds above write those notices beside what they make.
Give all four files together:

| File | What it is |
|---|---|
| `app/firmware/build/biblionaut.bin` | The firmware (with `bootloader/bootloader.bin` and `partition_table/partition-table.bin` for a first installation) |
| `app/firmware/build/biblionaut-notices.txt` | The notices for the firmware and its bootloader |
| `build/host-release/builtin/fonts.bin` | The fonts image |
| `build/host-release/builtin/fonts-notices.txt` | The notices for the fonts image |

Take each notices file from the build that made the file beside it: another board's firmware links other code, and another preset has other typefaces.
Before you distribute an image made from the `plex` or `source` preset, rename its families ([Fonts in a firmware](../THIRD_PARTY.md#fonts-in-a-firmware)).

## Device build

For a firmware development build, install ESP-IDF once with `tools/setup-idf.sh`.
The script installs the pinned version and compilers locally in `.esp/`, which Git ignores.
The pin is a release and a commit: the script fails, and installs nothing, if the release's tag no longer names that commit ([Dependencies](checks.md#dependencies)).
A fresh build shows the test pattern by default.
CMake remembers viewer and check options in the build directory.
To switch back from reading books, run `tools/idf -DBN_BOOK_VIEWER=OFF build`.

```sh
tools/idf build
```

To flash this build and open the monitor, [configure the device name](#which-device) first.
Flashing replaces the current firmware, bootloader, and partition table.

```sh
tools/idf --device x4 flash monitor
```

`tools/idf` runs `idf.py` on `app/firmware` with that local install, and passes its arguments through, except `--device` ([Which device](#which-device)) and `--board` ([Other boards](#other-boards)), which it turns into options for `idf.py`.

The build also needs the computer's own C and C++ compilers, the ones the host build uses.
The firmware build makes the table of American English hyphenation patterns with `bn-hyphen`, a program that runs on the computer, not on the device.
The firmware build compiles `bn-hyphen` from the host build's CMake files, in a separate build under `app/firmware/build/host-tools` that makes nothing else.
That build uses the files that the firmware build downloaded, and downloads nothing itself.

The firmware builds a private copy of FatFS with [faster directory writes](storage.md#creating-and-growing-directories).
`app/firmware/fatfs.cmake` checks the SHA-256 of ESP-IDF's `components/fatfs/src/ff.c` before it applies `fatfs.patch` in the build directory.
The installed SDK stays unchanged.
When updating ESP-IDF, review any change to `dir_clear` and the patch before updating the expected hash.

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

Two settings leave out checks that ESP-IDF makes at every start, so that a device wakes sooner ([How a start is kept short](power.md#how-a-start-is-kept-short)).

The ESP32-S3's settings give the chip's two caches their largest sizes: 32 KB for instructions and 64 KB for data, where ESP-IDF's defaults are 16 KB and 32 KB.
The processor reads code from flash, and data from flash and PSRAM, through these caches.
Importing a chapter runs more code than 16 KB holds, so with the default the processor waits again and again for flash to deliver code that the cache has just dropped.
An Eegoread A4 imported the same 44 books with each of two firmwares that differ in these two settings alone, and that place their code within 8 bytes of each other ([the import check](import-check.md), measured on the device).
With the larger caches the processor's share of the imports fell by two fifths, from 297 s to 180 s, and the imports as a whole, the card's time included, by a quarter, from 506 s to 382 s; the bundles were the same.
The instruction cache does nearly all of it: by itself it took 39% off the processor's share for the first 12 books, and the data cache by itself 2%.
In the book viewer, on a [tour](book-tour.md) of 12 books with nothing prepared, counting a chapter's pages and laying out a page each took a third less time.
Writing a page to the panel took about as long, and a page that the viewer had written ahead began its refresh at once with either firmware.
The caches' memory comes out of the chip's internal RAM, so the heap has 48 KB less of it: the least internal RAM free on that tour was 126 KB, against 179 KB.
The reader's large allocations are in PSRAM ([memory budgets](memory-budgets.md)).
The data cache's lines stay at ESP-IDF's 32 bytes: with lines of 64 bytes the imports took as long.
The ESP32-C3's cache has one size, 16 KB, and ESP-IDF has no setting for the ESP32-S31's.
A further setting, `CONFIG_SPIRAM_XIP_FROM_PSRAM`, copies the firmware into PSRAM at each start and runs it from there, where a read is faster than from flash.
With it the processor's share of those imports fell by another 29%, but the copy made every start of the book viewer's firmware 92 ms longer, and the first page of a book that was already prepared took as long once the application ran.
Every device with this chip sleeps by switching off and starts again at each wake ([How a start is kept short](power.md#how-a-start-is-kept-short)), so the firmware leaves that setting off.

`app/firmware/sdkconfig.defaults` holds the settings that every chip has.
A file beside it, `sdkconfig.defaults.esp32c3` or `sdkconfig.defaults.esp32s3`, holds one chip's own settings, and ESP-IDF reads that file after the shared one.
ESP-IDF writes `app/firmware/sdkconfig` itself, with the settings a build was first made with, and keeps them.
After a change to `sdkconfig.defaults` or to the pinned ESP-IDF, delete that file and build again; otherwise the build does not pick up the change.
The build stops if you have not done so.
`tools/check-sdkconfig.py` runs once ESP-IDF has generated the settings, and fails if a setting that the defaults name differs from the defaults, or if another version of ESP-IDF generated the settings; it reports which.
A build with stale settings makes a firmware without the settings that the defaults have gained since ESP-IDF wrote them: a build with settings older than the fonts partition makes a firmware with no fonts partition and 13 KB less heap.
A firmware that needs settings other than the defaults, as two kinds of the power check do ([Power](power.md#keeping-a-record-of-the-battery)), needs its own build directory, with its own `sdkconfig`.
The build stops in a directory whose settings are not the ones it needs.

### The notices

A firmware build ends by writing `biblionaut-notices.txt` in the build directory: the copyright notices and license texts of everything that the firmware and its bootloader hold.
`tools/firmware-notices.py` works out what they hold from the build itself.
The linker's map names each object file that the program holds something of, `compile_commands.json` names its source, and Ninja's log names the headers that the source includes.
The table `PARTS` in the script gives, for each project, its files, its copyright holders, and where its license text is.

The build fails if a file of ESP-IDF's or of this repository names a copyright holder that the table does not have, or if the firmware links a library that belongs to no project:

```
error: the firmware links files whose license no part of PARTS in tools/firmware-notices.py accounts for:
  idf:components/log/new.c is copyright 2026 A. N. Other
```

Read that file's license, then add its project to the table and to `THIRD_PARTY.md`, and a row to the About list (`settings/src/about.cpp`) that names the project's license texts.
An update of ESP-IDF, a driver that a board did not use before, or a file copied into the repository can bring this about.
Every file that ESP-IDF's component manager downloads into `app/firmware/managed_components` needs a project in the table, whether or not the file names its holder.
The build also fails if the script reads no linked object from the linker's map of the firmware or of the bootloader: every program links some, so the script cannot read that map.

The About list shows the license text of each project that a firmware includes ([License texts](book-menu.md#license-texts)).
The repository keeps those texts in `third_party/licenses/about`, in the form that a device shows, so that the desktop build has them without ESP-IDF.
The table names the license files that each text comes from.
Every build compares each kept text with what its own copies of those files give, and fails while one differs:

```
error: third_party/licenses/about/tlsf.txt is not what licenses:tlsf.txt gives: the license text is new or has changed, or the way that this script writes it has. Run tools/firmware-notices.py --shown build/fw-x4-book, read what changed, and commit the result.
```

`--shown` writes the kept texts from a build's files, and no notices:

```
$ tools/firmware-notices.py --shown build/fw-x4-book
third_party/licenses/about: 21 texts, 1 written: tlsf
```

It joins the lines of each paragraph, because a device breaks them again for its own page, and leaves out the lines that only rule off a part.
A license that changes in a new ESP-IDF therefore shows as a change to a kept text, which a reviewer reads.

The script knows a holder only from the notice at the start of a file.
A file of ESP-IDF's with no notice counts as Espressif's, as ESP-IDF's own license states.
Values from other projects in this repository's own files have no such notice, so the table names those files.

`tools/firmware-notices.py BUILD` writes the file again for a build that exists.

### What flashing writes

Flashing replaces whatever firmware is on the device, including its bootloader and partition table.
The partition table (`app/firmware/partitions.csv`) reserves nearly 2 MB for the firmware, and the 14 MB after it for the fonts image.
Flashing a firmware does not write the fonts image; `tools/idf --device x4 -DBN_FONTS_IMAGE=/a/fonts/image fonts-flash` does ([Fonts on a device](fonts.md#fonts-on-a-device)).
Limits kept in the repository cap how much of the partition's nearly 2 MB the firmware uses, and how much of the RAM, and CI checks them ([The firmware's size](checks.md#the-firmwares-size)).

### When to reset or flash

**Reset or flash a device only while its firmware is idle**: the panel has stopped changing, and no tour or check is running.
Flashing resets the chip at once, whatever the firmware is doing, and so does `bn-trace` unless it is given `--no-reset`.

A reset in the middle of a refresh can leave the panel's high voltages on.
On the T5 and the Metalio E-Ink 4 Plus, the crash handler lowers them after a crash, but a reset over USB does not pass through it, and an expander keeps them up until a firmware runs and finds the board again ([Crashes during a refresh](t5.md#crashes-during-a-refresh)).
No firmware runs while the chip is being flashed, so there they stay up for the whole of the flashing.
On the Eegoread A4 and A4 Lite, the panel's controller does not restart with the processor, and leaves its voltages on when it finishes the refresh.

### Which device

An X4 and an X3 can be attached to the same computer at once.
They have the same chip and appear as the same kind of USB serial device, and the port each one is at can change from one day to the next.
One firmware runs on both, but their panels' controllers are of different kinds: a command meant for one means something else to the other.
So two safeguards keep each panel from receiving what is meant for the other.

**Flashing goes to a named device.**
`tools/device-port` finds a device's port by the device's name, from a list kept outside the repository, because the list names the builder's own hardware: `~/.config/biblionaut/devices`, or the file that `$BN_DEVICES` names.
Each line holds a name, the MAC address that the chip's USB serial unit reports as its serial number (esptool's `chip-id` prints it), and the device's board.
The [About list](book-menu.md#about) in the book viewer's menu shows the same number.
The board is the name that `--board` takes, `xteink` for an X4 or an X3 ([Other boards](#other-boards)), and a line may leave it out.
Here and below, made-up addresses stand in for real ones:

```
x4 02:00:00:00:00:04 xteink
x3 02:00:00:00:00:03 xteink
t5 02:00:00:00:00:05 t5
```

`tools/device-port` rejects a list that gives one name to two devices, or two names to one device.

`tools/idf --device x4 flash` then flashes the X4, whichever port it is at.
While more than one device is attached, `tools/idf` rejects any command that reaches a device (flashing, erasing, the monitor, reading or writing the eFuses, or a core dump) unless `--device` or a port (`-p`, or `ESPPORT`) selects the device:

```
$ tools/idf flash
error: 2 devices are attached; select one with --device NAME (or -p PORT):
  x4 02:00:00:00:00:04 /dev/cu.usbmodem101 xteink
  x3 02:00:00:00:00:03 /dev/cu.usbmodem1101 xteink
```

With one device attached, a command that names none goes to that device.

`tools/idf` rejects the debuggers (`openocd`, `gdb`, `gdbtui`, and `gdbgui`) while more than one device is attached, even if the command names one.
OpenOCD looks for a device by its USB vendor and product, which are the same for all of them, and ignores the port.

`tools/idf` also rejects a command that reaches a device whose line gives another board than the one that the command is for, however the command selects the device:

```
$ tools/idf --board papers3 --device t5 flash
device-port: /Users/me/.config/biblionaut/devices gives t5, at /dev/cu.usbmodem101, the board 't5', not 'papers3'
error: this command is for the board papers3; name the device's board with --board, or another device with --device
```

ESP-IDF rejects only a device with another chip, and four of the boards have an ESP32-S3.
The board that a command is for is the one that `--board` or `-DBN_BOARD` names, or else the one that the build directory was configured for, or else `xteink`.
The check covers the monitor as well, because the monitor builds and flashes at a key press (Ctrl-T Ctrl-F).
Nothing checks the board of a device that is not in the list, or whose line gives no board.

`tools/idf` passes a port, whether `--device` named it or `-p` specified it, to `idf.py` in `ESPPORT` as well as in `-p`.
ESP-IDF's serial targets read only `ESPPORT`, and `idf.py` sets `ESPPORT` from `-p` for its own actions (`flash`, `monitor`) but not for the project's own targets.
With `-p` alone, `fonts-flash` would let esptool search for a port, and esptool can pick the other device.
`tools/idf` rejects a `-p` and an `ESPPORT` that disagree.

`tools/device-port --list` prints what is attached, and `tools/device-port x3` prints the X3's port, for a script to pass to `bn-trace` or esptool.
It finds the devices without opening any port: on macOS it reads them from the I/O registry, and on Linux from `/dev/serial/by-id`.
If it cannot list the devices, it fails, and `tools/idf` then rejects a command that reaches a device unless `-p` or `ESPPORT` gives the port.
That happens on macOS if `ioreg` fails, and on Linux if `/dev` has a USB serial device (`ttyACM*` or `ttyUSB*`) but no `/dev/serial/by-id`, as in a container or another system where udev does not run.
A Linux with neither has no serial device attached.

`tools/idf` finds the port before it builds, and flashes that port when the build is done.
On Linux the port is the device's name in `/dev/serial/by-id`, which holds the device's MAC address, so the flash reaches that device or fails, even if the devices were attached again in another order during the build.
On macOS a port's name comes from where the device is attached, so another device that someone attaches there during the build gets the flash.
Leave the cables alone while one command builds and flashes, or build first and flash with a second command.

CTest's `e2e.DevicePort` tests both forms, and the rejections.
It runs copies of the two scripts in a folder that has no ESP-IDF, and has `tools/idf` print each command instead of running it (`BN_IDF_SHOW=1`), so it reaches no device even if a rejection fails.

**The firmware drives the panel of the device it is in.**
At start, before anything can drive the panel, the firmware looks on the X3's I2C wires (GPIO 20 and 0) for the three chips that the X3 has and the X4 does not: its fuel gauge, its clock, and its motion sensor (`hw/xteink/board.h`).
It looks twice, 2 ms apart, and each chip must return a value that makes sense, not just answer.
If two or more chips do so both times, the device is an X3.
Otherwise it is an X4, where those pins carry the line that signals USB is attached and the battery's voltage.
The first line the firmware prints names what it found, `(x4)` or `(x3)` after its version.
The firmware then drives that device's panel (`hw/xteink/display.cpp`), with the X4's driver in `hw/parts/ssd1677.h` and its panel's values in `hw/x4`, or the X3's driver in `hw/parts/uc82xx.h` and its panel's values in `hw/x3`.

Each driver checks again when its panel starts.
On the other device, its `Start()` fails without sending the controller anything, and holds the panel's select line high so that the panel ignores what the firmware sends to the card.
The trace records a `hw/wrong_device` instant (1 for an X3, 0 for an X4).

### Other boards

Use `--board` to select the firmware target and `--device` or `-p` to select the USB port.
The default target is `xteink`.
Use the same [card preparation and host tools](#prepare-the-card-and-build) as the X4, then select your board for the firmware build.
For reading, add `-DBN_BOOK_VIEWER=ON` and any required panel option to the build command.
Use the same `--board` for every `tools/idf` command, including `flash` and [`fonts-flash`](fonts.md#fonts-on-a-device).

| Board | Target | Panel option for reading |
|---|---|---|
| Xteink X4 and X3 (ESP32-C3) | `xteink` | Built in |
| [LilyGo T5 S3 Pro Lite](t5.md) (ESP32-S3) | `t5` | `-DBN_T5_PANEL=ON` |
| [M5Stack PaperS3](papers3.md) (ESP32-S3) | `papers3` | `-DBN_PAPERS3_PANEL=ON` |
| [Metalio E-Ink 4 Plus](metalio4plus.md) (ESP32-S31) | `metalio4plus` | `-DBN_METALIO4PLUS_PANEL=ON` |
| [Eegoread A4 and A4 Lite](eegoreada4.md) (ESP32-S3) | `eegoreada4` | Built in |
| [Metalio E-Ink 4](metalio4.md) (ESP32-S3) | `metalio4` | Built in |

**Flash a T5, PaperS3, or Metalio E-Ink 4 Plus firmware that drives the panel only while the owner watches the panel.**
Read the board’s panel instructions before enabling it.

**Each of the firmwares for one board drives only that board.**
At start, it looks for the board's parts on the board's I2C pins, twice, 2 ms apart, and drives no other pin until it has found them (`hw/esp32/i2c_board.h`).
Each board's document names the parts.
One failed transfer fails a look, and it may say nothing about the board: a part may still be starting, or a run that ended in the middle of a transfer may have left a part holding the data line low.
So after a look that fails, the firmware closes the bus, clocks a part that holds the data line until the part lets go, waits 5 ms, and looks again, up to three times.
It does not call ESP-IDF's `i2c_master_bus_reset()`, which sends nine clocks whatever the data line does.
An expander whose output register was being written would take the clocks after the line rose for a byte of ones, which could raise the lines that switch a panel's voltages on.
If no look finds the board, the firmware uses none of the board's pins until it restarts.

The board selects the chip and hardware drivers (`app/firmware/components/bn_hw`).
The following example builds the default T5 firmware for hardware checks.
`tools/idf --board t5` builds the T5 firmware in its own directory, `app/firmware/build-t5`, and keeps its settings there, because ESP-IDF keeps one chip's settings in a build directory and rejects another chip's:

```
tools/idf --board t5 build
tools/idf --board t5 --device t5 flash
tools/check-firmware-size.py app/firmware/build-t5
```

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
For an E-Ink 4 Plus without a front light, add `-DBN_METALIO4PLUS_LIGHT=OFF` ([The front light](metalio4plus.md#the-front-light)).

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
| `-DBN_PICTURE_JOB_CHECK=ON` in a separate S3 or S31 build directory | [Compare picture making on one and two cores](pictures.md#dithering-on-the-second-core) with two embedded covers and the panel off |
| `-DBN_IMPORT_JOB_CHECK=ON` in a separate S3 or S31 build directory | Times chapter imports with and without the worker, with the panel off and a bundle in RAM | [Parsing chapter text](book-importer.md#parsing-chapter-text-on-the-second-core) |
| `-DBN_IMPORT_CHECK=ON`, plus `-DBN_IMPORT_CHECK_FOLDER=/.biblionaut/bundles` to make the bundles in a folder other than `/imported` | Makes a bundle of every book on the card, imports its chapters, writes each bundle to the card, and reports what that cost | [Importing books on a device](import-check.md) |
| `-DBN_POWER_CHECK=awake`, `light`, or `clock`, each in its own build directory, plus `-DBN_POWER_CHECK_BUSY=ON` to drain the battery faster | Keeps a record on the card of what happens to the battery, and spends idle time in the way the mode names | [Power](power.md#keeping-a-record-of-the-battery) |
| `-DBN_PLANE_CHECK=ON` | Reads back the panel's two planes whenever the panel comes to rest | [The panel's two planes](panel-and-buttons.md#the-panels-two-planes) |
| `-DBN_WINDOW_CHECK=ON` | Writes windows of a plane, reads them back, and times them | [Windows of a plane](panel-and-buttons.md#windows-of-a-plane) |
| `-DBN_GRAY_CHECK=ON` | Shows a picture in the panel's four gray levels, for a person to inspect | [Grays](panel-and-buttons.md#grays) |
| `-DBN_CLOCK_CHECK=ON` | Lets a computer read and set the device's clock over USB at start | [The clock that keeps the date](wall-clock.md#the-clock-check) |
| `-DBN_PARTITION_CHECK=ON` | Makes flashing fill the fonts partition with a pattern, which the firmware checks at start | [The partition check](fonts.md#the-partition-check) |
| `-DBN_RENDER_CHECK=ON`, with `-DBN_RENDER_CHECK_FONTS` naming font files | Makes flashing write the font files to the fonts partition, and draws their glyphs with FreeType at start, timing them | [Drawing glyphs from font files on a device](render-check.md) |
| `-DBN_DRAWING_VIEWER=ON`, plus `-DBN_DRAWING_TOUR=ON` to step through them automatically | Shows the drawings and pictures on the card | [Drawings and pictures on the panel](drawing-viewer.md) |
| `-DBN_CONTROLS_VIEWER=ON` | Shows a page of sliders that set nothing, in the faces of the fonts image in the fonts partition | [Controls](controls.md) |
| `-DBN_BOOK_VIEWER=ON`, plus `-DBN_BOOK_TOUR=ON` to step through them automatically | Opens EPUBs from `/books`, imports chapters, and draws pages with the fonts in flash | [The book viewer](book-viewer.md) |
| `-DBN_PARAGRAPH_CHECK=/path/to/paragraph.bin` | Times paragraph selection, layout, and drawing in a standalone X4 application with an embedded test font | [X4 paragraph check](render-check.md#the-x4-paragraph-check) |
| `-DBN_GLYPH_TRIAL=ON` with the book viewer, tour and `-DBN_RUNTIME_BOOK=path` | Embeds a sample EPUB and compares the reader’s fonts and caches under `/.bn-sizes` | [Built-in fonts on X4](render-check.md#built-in-fonts-on-x4) |
| `-DBN_LIVE_FONTS=ON` with `-DBN_BOOK_VIEWER=ON` | Reads `/books` with built-in TrueType files, real buttons, and separate reading data | [Interactive reader on X4](render-check.md#interactive-reader-on-x4) |
| `-DBN_CRASH_TEST=fault`, `abort`, `oom`, `stack`, or `hang` | Crashes on purpose, to produce a crash report | [Diagnostics](diagnostics.md#crash-reports) |

The book, storage, layout, pages, and import checks are each a `reader::DeviceCheck` (`app/device_check.h`), in a part of their own (`checks/`).
No two of them can be combined, and the build rejects a pair, because each would interfere with the other on the card or in its timings.
The power check is a `reader::DeviceCheck` too, and can be combined with any of them.
None of them is in a normal firmware.
The viewers are each a `ui::Screen` (`ui/screen.h`), which the firmware shows in place of the test pattern; the book viewer runs in a screen switcher, which is a screen itself ([Screens](screens.md)).
An entry point sets up a check with its function in `checks/setup.h`, and a viewer with its function in `app/viewers.h`.
The function allocates the check or the viewer and gives it to the application (`App::Add()`, `App::Show()`), which owns it from then on and calls it only through its interface.
So the application names no check and no viewer, and a firmware built without a switch contains none of that switch's code.

The desktop application runs a check or a viewer when an environment variable is set, and the check's or viewer's document names that variable; for a check, it has the same name as the option.
The window, gray, partition, and render checks have no such variable, and run only on a device.
