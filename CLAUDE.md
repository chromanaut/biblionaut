# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.
It holds the rules, the commands and what catches people out; how each piece works is in that piece's document in `docs/`.

## What this is

Biblionaut is EPUB reader firmware for the Xteink X4 and X3 (ESP32-C3, no PSRAM, e-ink, SD card), written from scratch in C++23 with exceptions and RTTI off.
A firmware for LilyGo's T5 S3 Pro Lite (ESP32-S3, with PSRAM) is begun (`docs/t5.md`).
Everything except the hardware layer also builds and runs on a desktop, which is where nearly all testing happens.

## The documents

The documentation is in `docs/`, a document for each piece; `README.md` says what the project is for and lists them, a line each.
A document is kept in step with the code: read a piece's document before changing the piece, and update it in the same change.
A new piece gets a document of its own and a line in the README's list.
A document says what its piece does, its limits and the reasons for them, how to run its tool or its check, and what they print.
It does not keep the history of how a figure was arrived at, the faults its tests were tried against, or the results of runs over collections of books outside the repository.

How a piece works is written in its own document, and only there: a change to a piece changes its document, not this file.
This file changes when a rule, a command or a check does.

Every Markdown file is written a sentence to a line, and `tools/check-docs.py` holds it to that (`--fix` writes a file so).
Git merges line by line, so two changes to different sentences of one paragraph then merge without a conflict.
A row of a table is one line however long it is, so the check also refuses a row of more than 300 characters (a link counted by its text): a table holds short entries, and what is more goes after it, a sentence to a line, or the table becomes a list.

Where to start:

| To work on | Read |
|---|---|
| The parts, what each may use, the loop | `docs/architecture.md` |
| Building, flashing, which device a firmware finds itself in | `docs/building.md` |
| The T5, a board of its own | `docs/t5.md` |
| The checks, CI, and the tools | `docs/checks.md`, `docs/tools.md`, `docs/fuzzing.md` |
| Storage, ZIP, decompression, XML, the package, the table of contents | `docs/storage.md`, `docs/zip.md`, `docs/inflater.md`, `docs/xml.md`, `docs/package.md`, `docs/toc.md` |
| Style sheets and what each element comes to | `docs/css.md`, `docs/css-cascade.md`, `docs/css-families.md`, `docs/document-sheets.md`, `docs/element-styles.md`, `docs/document-blocks.md` |
| Importing a book, and the files on the card | `docs/chapter-import.md`, `docs/bundle.md`, `docs/segment.md`, `docs/place-file.md` |
| Setting text in lines and pages | `docs/hyphenation.md`, `docs/line-breaker.md`, `docs/paragraph-setter.md`, `docs/page-chooser.md`, `docs/chapter-pager.md`, `docs/face-setting.md`, `docs/line-placer.md`, `docs/pages.md` |
| Fonts | `docs/fonts.md` |
| Drawings and pictures | `docs/svg.md`, `docs/pictures.md`, `docs/picture-cache.md`, `docs/drawing-spool.md`, `docs/page-pictures.md` |
| The panel, the buttons and the screens | `docs/panel-and-buttons.md`, `docs/menus.md`, `docs/book-viewer.md`, `docs/text-viewer.md`, `docs/drawing-viewer.md` |
| The device checks and their desktop twins | `docs/building.md` (Firmwares that check one thing), `docs/book-check.md`, `docs/layout-check.md`, `docs/pages-check.md`, `docs/import-check.md` |
| Traces, metrics, the diagnostic stream, crash reports | `docs/diagnostics.md` |
| The real books the tests read, what they cost, and pages of them drawn | `docs/real-books.md`, `docs/costs.md`, `docs/drawn-pages.md` |

## Commands

Host build (needs CMake 3.25+, Ninja, a C++23 compiler; expat, TeX's American English hyphenation patterns, FreeType, GoogleTest and, for the tests of `bn-font`, the font files of Courier Prime are downloaded at configure time, once for all of a checkout's builds, into `.downloads/`):

```
cmake --preset host                # once, and after changes to CMake files
cmake --build --preset host        # debug, ASan + UBSan, warnings are errors
ctest --preset host                # every unit and end-to-end test
```

On Windows the host build is made with MSVC, from the x64 or ARM64 Native Tools Command Prompt for VS as the computer's processor is (a build for x64 on ARM runs emulated, where AddressSanitizer does not), with the same presets; `host-release` is what CI's Windows job runs, and MSVC has no undefined-behaviour sanitizer.
The firmware, flashing, `tools/device-port`, `bn-symbolize`, `tools/queued` and the heavy checks are for macOS and Linux, and on Windows are run in WSL's Ubuntu 24.04 with GCC 14 (`CC=gcc-14 CXX=g++-14`; `tools/setup-ubuntu.sh` installs everything there), from a clone in Ubuntu's own file system, never from a Windows checkout through `/mnt/c`, where the tests are what CI's Linux jobs run (`docs/building.md`, On Windows).

One test: run the test program directly, or name it to CTest.

```
./build/host/tests/epub_tests --gtest_filter='Package.*'
ctest --preset host -R e2e.BookCheck
```

The test programs are `core_tests`, `draw_tests`, `epub_tests`, `layout_tests`, `hw_tests`, `reader_tests`, `tools_tests` and `thread_tests`, in `build/host/tests/`; `thread_tests` holds the tests that start threads, which the `threads` preset builds alone, with ThreadSanitizer (below).
The end-to-end tests are named `e2e.*`; most are Python scripts in `tests/e2e/` and are only registered if Python 3 is found.
The fuzz targets are `fuzz_*` in `build/host/tests/fuzz/`; in these builds each goes through the inputs kept for it in `tests/fuzz/inputs/`, as the tests named `fuzz.*`.
A CTest pattern that matches no test passes, and a test's name is not its file's (`fuzz.Font` runs `fuzz_font`, `e2e.PagesTool` runs `pages_tool.py`): give `ctest -R` `--no-tests=error`, or see what a pattern selects first with `ctest -N -R`.

`host-release` is the optimised preset without sanitizers (`build/host-release`): use it for timing anything and for running the tools over many files.
Its tests are run as well (`ctest --preset host-release`): a few things are built differently when a sanitizer is there, the heap inside a block among them, and the firmware has none.

`window` (`build/window`) is the desktop application alone with a window, made with SDL, which that build fetches (`BN_DESKTOP_WINDOW`): `./build/window/app/desktop/biblionaut-desktop --window` draws the device with the simulated panel and the buttons, which are clicked or pressed from the keyboard.
Its one test is `e2e.Window` (`ctest --preset window`).
What the desktop simulates of a device is described once, in `hw/desktop/device_profile.h`, and `BN_DEVICE` chooses it (`docs/panel-and-buttons.md`).
Opening the window puts it on the screen of whoever is at the computer; the test uses SDL's `dummy` video driver, which needs no screen, and `SDL_VIDEO_DUMMY_SAVE_FRAMES=1` with that driver saves each frame the window would show as a BMP in the current folder.

`tools/check-books.py FOLDER` runs `bn-zip`, `bn-xml`, `bn-epub`, `bn-css`, `bn-png`, `bn-gif`, `bn-jpeg`, `bn-bundle` and `bn-pages` over every EPUB under a folder and compares each with a reading of the same book by Python; it imports every chapter of each book, and walks the pages of the first few short ones (`--walk-all` for every chapter, with the `host-release` tools).
CTest runs it over `corpus/` as `e2e.Corpus`; run it over any larger collection of books a change could affect, with the `host-release` tools.
`e2e.CorpusCosts` holds what importing and setting the books in `corpus/` costs, as the import check and the pages check count it, to the baseline `tests/corpus-costs.txt`.
A change that moves a count rewrites the baseline in the same change, `tools/check-costs.py --rewrite`, and its diff is what review reads (`docs/costs.md`).
`e2e.DrawnPages` holds a handful of pages of those books, drawn as the book viewer draws them, to the baseline `tests/drawn-pages/`: their lines, each glyph's place, face and character, and a checksum of their pixels.
A change that draws one otherwise rewrites the baseline in the same change, `tools/check-drawn-pages.py --rewrite` (`docs/drawn-pages.md`).

The other checks.
CI runs all of them (`.github/workflows/ci.yml`), and all of them are run before work is handed over:

| Check | Command |
|---|---|
| Formatting | `tools/check-format.sh` (`--fix` rewrites) |
| Constructs the portable parts may not use | `tools/check-banned.py` |
| Markdown written a sentence to a line | `tools/check-docs.py` (`--fix` rewrites) |
| clang-tidy on the host build | `tools/check-tidy.sh` |
| Firmware build | `tools/idf build` |
| Nothing in the portable parts can throw | `tools/check-firmware-symbols.sh` (after a firmware build) |
| clang-tidy on what the firmware compiles | `tools/check-firmware-tidy.py` (after a firmware build) |
| The firmware's flash and RAM within the limits in `app/firmware/size-limits`, which a change that needs more raises, as the check says | `tools/check-firmware-size.py` (after a firmware build; the build's directory, if not the usual one) |
| The tests again, optimised and without sanitizers | `cmake --build --preset host-release && ctest --preset host-release` |
| The desktop application with its window (CI: macOS, Linux and Windows) | `cmake --preset window && cmake --build --preset window && ctest --preset window` |
| The tests that start threads, with ThreadSanitizer | `cmake --preset threads && cmake --build --preset threads && ctest --preset threads` |
| CI's Linux builds: GCC 14, with sanitizers and without | `tools/linux-check.sh` (needs Docker running; `--tests`, or arguments for `ctest`, runs their tests too) |

A pull request that changes nothing but Markdown files has only the documents checked: CI skips the jobs that build and test.
The one check a pull request needs to be merged is `CI passed`, the last job, which waits for all the others; a new job in `ci.yml` goes in its `needs`, or nothing waits for it (`docs/checks.md`).

The heavy checks take turns.
`tools/linux-check.sh`, `tools/check-tidy.sh`, `tools/check-firmware-tidy.py` and `tools/fuzz.py` each take every processor for minutes, so each waits until no other of them is running on the machine, whichever checkout it was started from (`tools/queued`; `tools/queued --list` says what is running and what is waiting, and `--watch` keeps saying it until it is stopped).
A wait can be far longer than the check itself, so start them in the background; and do not go round the queue by typing the `cmake` or `docker` command a script would have run.
Anything else as heavy can be given a turn in the same queue: `tools/queued COMMAND`.
A turn is the whole machine unless the command says how many processors it keeps to, `tools/queued --cores 2 COMMAND`, and then others that say so run beside it: say it for whatever uses a processor or two (one test program, a trial that compiles one file and runs one test, a script that mostly waits), ask for no fewer than the command uses, and give each check a turn of its own, not one turn to a script of several.
A trial of many planted faults takes a turn for each fault, not one for the lot: a turn that lasts a quarter of an hour holds back whatever wants the whole machine for as long, and everything behind that.
A command that will be over in half a minute says so, `tools/queued --limit 30 COMMAND`, and then does not wait behind what is long, the first time it is run either; it is ended if it is not over by then, and whatever it started with it, so a limit is also what keeps a test with a fault planted in it from holding its turn for ever.
A run on a device, flashing and capturing as one command, can take turns in the same way, in a queue of the device's own: `tools/queued --name x4 sh -c '...'`.
What is in no hurry and is not being timed has its turn in the background, `tools/queued --background COMMAND`: a queue of its own, which nothing in the other waits for, at the lowest priority the machine has (on a Mac, its efficiency cores), where it gets much less done in a minute, about a ninth on a Mac that is busy.
`tools/fuzz.py` runs its targets so, after a turn with the whole machine to build them; started in a turn of the ordinary kind (`tools/queued --cores 4 tools/fuzz.py ...`), it does all of its work there, at the ordinary priority.

CI builds the X4's and X3's firmware with no build switch and with the book viewer (`-DBN_BOOK_VIEWER=ON`), which is how a book is read on a device, and the T5's; and no other build switch (below), the device checks and the other viewers alike.
Build and test such a switch here when a change touches what it builds; one CI is to build too is an entry in the matrix of its firmware job.

Nor do CI's checks fuzz: they only take the fuzz targets through their kept inputs.
Fuzzing is a workflow of its own (`.github/workflows/fuzz.yml`), which no pull request waits for: a pull request that changes anything a target is built from gets five minutes a target in each build, main gets half an hour every night, and `gh workflow run fuzz.yml -f seconds=3600 -f targets='svg png'` starts it for any length on the targets named.
A run for main keeps what the engine has kept for the next run to go on from; one that finds something fails, and the input is among its files (`gh run download`).
`tools/fuzz.py` builds the targets with LLVM's fuzzing engine and runs each for a minute (`--time SECONDS` for longer; name targets to run only those), in two builds: with AddressSanitizer, and without it, where the heap inside a block is laid out as the firmware has it.
Run it for its minute, on the targets of what was changed, after a change to anything a fuzz target is built from (`docs/fuzzing.md` lists the targets and what each covers): anything that reads a book's bytes or the fonts image.
Say what it found; the pull request's run is the longer one, and is looked at before the pull request is merged.
What it builds up and finds stays in `.fuzz/`, which git ignores.

The format check and clang-tidy need the LLVM major version in `tools/llvm-version`.
CI's lint job runs on the project's own Mac, which has that LLVM installed by hand: a change to the file needs the new one installed there first, or the job fails (`docs/checks.md`, CI's Macs).
The Linux check catches what a macOS build does not, such as a header that libc++ pulls in by itself and libstdc++ does not, or code that only GCC parses differently.
Before work is handed over its builds are what is run: the tests in them are run by CI's Linux jobs on every pull request, and here with `--tests`, as when those jobs have failed.
If Docker is not running, say that the check was not run.

Firmware: `tools/setup-idf.sh` once installs the pinned ESP-IDF into `.esp/`; `tools/idf` runs `idf.py` on `app/firmware` with it and passes its arguments through, so build options go first: `tools/idf -DBN_BOOK_CHECK=ON build`.
The firmware build also compiles `bn-hyphen` with the computer's own compilers (in `app/firmware/build/host-tools`), to make the hyphenation table it compiles in (`third_party/hyph-en-us`).
Flashing replaces what is on the device, bootloader included: do not flash unless asked.
Flash a device by its name, `tools/idf --device x4 flash`: `tools/device-port` finds its port by its MAC, from `~/.config/biblionaut/devices` (`name MAC`, a line each, outside the repository), and `tools/device-port --list` says what is attached.
While more than one device is attached, `tools/idf` refuses to flash, monitor or erase without `--device` or `-p`: an X4 and an X3 can be attached at once, and the port each is at changes.
One firmware runs on both: it finds at start which device it is in, and drives that one's panel (`docs/building.md`, Which device).
Never run an X4's firmware on an X3 to see what happens: their panels' controllers take different commands.
LilyGo's T5 S3 Pro Lite, an ESP32-S3, has a firmware of its own: `tools/idf --board t5 build` builds it in `app/firmware/build-t5`, with its settings there, and every check that reads a build is given that directory (`docs/building.md`, Other boards; `docs/t5.md`).
Its panel's power chip makes the panel's high voltages: no firmware wakes it, or drives the panel, without its owner watching.

The firmware is compiled at `-O2` (`app/firmware/sdkconfig.defaults`), and a timing from a device is only worth recording from such a build: ESP-IDF's default is `-Og`, at which the inflater runs a third slower.
Nor is a difference of up to a fifth between two builds a change's: where the linker places code moves the time of code that did not change by 12 to 20% from one build to the next.
A change's effect on the device is a count made exactly on the desktop times a rate measured on the device, a slope within one build (the same code given more to do), or both versions built into one firmware and chosen as it runs; and a figure says which it is, and whether it was measured on the device, measured on the desktop or worked out.
ESP-IDF writes a build's settings to `app/firmware/sdkconfig` the first time and keeps them, so after a change to `sdkconfig.defaults`, or to the pinned ESP-IDF, that file has to be deleted before the change is taken up (`grep OPTIMIZATION app/firmware/sdkconfig` says what a build is using).
The build stops until it is, saying which settings disagree (`tools/check-sdkconfig.py`): every setting a file of defaults names is held to it, so a setting one build alone wants goes in a file of defaults of its own, as `sdkconfig.power` does, not into `sdkconfig` by `menuconfig`.

## Architecture

### Parts and what they may use

```
reader  ->  layout, draw, epub, hw
layout  ->  draw, epub
epub, layout, draw  ->  core        (never hw)
hw                  ->  core
```

Each part is a library with its own include directory (`<part>/include/<part>/`, sources in `<part>/src/`), so a part can only include what it links.
`cmake/BnParts.cmake` defines the portable parts once for both builds: the host build (root `CMakeLists.txt`, with `hw/desktop` and `hw/panel`) and the firmware (`app/firmware`, an ESP-IDF project that adds `hw/esp32`, `hw/panel` and the board's own code through the component `app/firmware/components/bn_hw`: `hw/xteink`, `hw/x4` and `hw/x3` for the X4 and the X3, or `hw/t5` for the T5).
One firmware runs on both the X4 and the X3: it finds at start which it is in (`hw/xteink/board.h`) and drives that one's panel, the X4's SSD1677 (`hw/x4`) or the X3's UC8253 (`hw/x3`, `docs/panel-and-buttons.md`).
Whatever draws gives the panel pictures, a strip at a time (`core/display.h`); `hw::PlanePanel` (`hw/panel`) writes them into the planes of a controller that keeps two (`hw/plane_controller.h`), which the X4's, the X3's and the desktop's simulated panel are, and keeps what the planes hold in step with the controller's rules.
Only `hw/` and `app/firmware` may include ESP-IDF or FreeRTOS headers.

`core` holds the interfaces everything else reaches the outside world through (`Clock`, `Storage`, `Display`, `Input`, `Power`, `ByteSource`, `ByteSink`, `ByteMap`, `CrashStore`, `MemoryProbe`).
`reader::App` is given them as a `Services` struct: `DefaultServices()` supplies the linked port's, and tests pass the fakes in `tests/support/`.

### The rules of the portable parts

`core`, `epub`, `draw` and `layout` are written for a device with a few hundred KB of RAM:

- No general heap: no `std::string`, `std::vector`, `std::function`, `std::shared_ptr`, no iostreams, no C stdio streams (`snprintf` into a caller's buffer is fine).
  `tools/check-banned.py` enforces this.
- Nothing that can throw, which with exceptions off means abort.
  That rules out more than it seems: `string_view::substr`, `.at()`, `optional::value()`.
  `tools/check-firmware-symbols.sh` finds calls into exception support in the firmware's build of these parts.
  The `.value()` of `std::optional` and `std::expected` leaves no such call, only an abort, so `tools/check-banned.py` refuses it: test for the value, then take it with `*` or `->`.
- Memory comes from the caller: a span to work in (`Package`, `ZipEntryReader`'s window), an `Arena`, or a `RegionHeap` inside a caller's block (how expat gets its memory).
  An object that needs more than it was given reports that; it does not go and get more.
- Every failure is a return value, usually a status enum with a `...Name()` function for diagnostics.
  A call that gives back a value as well returns `std::expected` of the value and the status (`PlaceFile::Read`); most still fill in a reference they are given.
  Input from a book or a card is never trusted: any bytes at all must end in a status.

`reader`, `hw`, tools and tests may use the heap and the allocating standard types where that is simpler.
`new (std::nothrow)` works as it says (see `core/heap.h`).
What `reader::App` makes whole, a check or a viewer, is one block of the device's heap, held to 128 KiB by a `static_assert` in `app/firmware/main/app_main.cpp`, and it takes whatever more it needs in pieces of its own (`docs/checks.md`, What the heap gives in one piece).

### How a book is read

Reading is pulled through a chain of small buffers, never a whole file in memory: `core::Storage` (at most eight files open) → `core::BlockFile` (one 4 KB buffer over a file) → `epub::ZipArchive` (finds entries) and `epub::ZipEntryReader` (a `ByteSource` over one entry, inflating through `core::Inflater` with a 32 KB window) → `epub::XmlParser` (expat, fed 1 KB a `Step()`, telling an `XmlHandler`) → `epub::Package` and whatever comes after it: a book's style sheets and what each element comes to, the blocks of a document, the importer that writes them into the book's file on the card, the pager that sets a chapter in pages, and the screens that show them, each in its document (above).

A book is opened twice, with one `BlockFile` for the ZIP directory and one for the entry being read; sharing one costs a re-read at every switch between them.
`ZipArchive::Find` looks an entry up by its name from where its last search ended: names asked in the directory's own order cost next to nothing each, and a name asked out of that order, or one that is not there, costs up to a read of the whole directory.
So anything that wants many entries goes through the directory once with `Next` (as `Package::FindFiles` does), and a document of the spine is opened from the place the package keeps for it (`SpineItem::entry`), not found by its name again.

A book is imported into one file on the card, a bundle (`docs/bundle.md`, and `docs/segment.md` for a chapter's bytes): a header page and tables written once, two slots of chapter records written in turn, and the chapters' segments appended, so that the power going loses at most the chapter in hand.
Anything that changes any of it has to keep three rules: nothing committed shares a 512-byte sector with anything written later; a step does a stated amount of the card's work at the most (a step of the bundle's own reads and writes a page, a call of the segment's writer that is no step two, and a step of the importer `ChapterImporter::kMostPagesPerStep`); and a change to what a bundle or a segment holds, byte for byte, raises `kBundleFormat`, so that a bundle made before it is refused and made again, not misread.
The place file (`epub/place_file.h`, `docs/place-file.md`) is the one file on the card that is not made again from its book: as the code stands, one of another `kPlaceFormat` is refused, so a change to its format loses every place saved.

### One loop, in slices

The application is a single loop calling `App::Tick()`.
Work that takes long is written to be done a piece at a time (`XmlParser::Step()`, `Package::Step()`, `TocReader::Step()`, `CssReader::Step()`, the checks' `Tick()` working about 20 ms and returning), so the panel and the buttons carry on around it.
Between turns the loop pauses for as long as `App::PauseUs()` says, in `hw::WaitForTurn(app.Idle())`, which the hardware layer ends early when it has a button event or the panel has come to rest; a firmware built with power management waits longer, and may sleep, when the application is idle.
A piece has a stated bound on its work that no input can stretch, and a test that holds it to that (`Inflater::MostInputFor()`, `Package::kEntriesPerStep`, `LineBreaker::MostWorkFor()`, `CssCascade::MostWorkFor()`, `StyleStack::MostWorkFor()`, `DocumentBlocks::MostWorkFor()`, `ChapterImporter::kMostPagesPerStep`).
Where a piece calls others that have bounds of their own, it does so a stated number of times in one call, as `ParagraphSetter` gives the breaker one item at the most and a step of `ChapterPager` makes one call of the segment's reader or one of the setter.
On the device the loop is watched: if no turn comes round for five seconds, the watchdog ends the firmware in a crash report.

Beside the loop, `hw` has work that does not wait for a turn: on the device the buttons are read by an ESP-IDF timer, in ESP-IDF's own timer task, and the end of a refresh comes from an interrupt on the panel's BUSY line.
Anything shared between tasks, or with an interrupt, goes through a FreeRTOS queue or semaphore, a lock, or a `std::atomic` with the ordering it needs, never `volatile`; a critical section is `portENTER_CRITICAL` on a `portMUX_TYPE`, never interrupts masked or the scheduler suspended.
Nothing may count on there being one core, or on a task's priority, to keep two pieces of code apart: on a chip with two cores they run at the same moment.
A portable object is used by one task at a time; where two need one, the lock is its owner's, and the owner's header says so.
The desktop runs everything on one thread, so its tests say nothing of what two cores would do: code shared between tasks is checked by reading it against these rules, work handed from one task to another goes through `hw::Handoff` (`hw/handoff.h`), and the end of a spell of a panel's BUSY line, between its driver and the interrupt's handler, through `hw::BusyWatch` (`hw/busy_watch.h`), whose tests run the two sides on two threads under ThreadSanitizer (the `threads` preset, `docs/checks.md`).
A new way for two tasks to share something gets a test of its own in `thread_tests`, so that ThreadSanitizer watches it too.

### Diagnostics

- **Trace spans** (`core/trace.h`): each part lists its span ids once in `<part>/trace_ids.h`.
  An id's index is part of the trace format: add at the end, never renumber.
  `tools/trace/names.cpp` builds the tool's name table from those lists.
- **Counters and gauges** (`core/metrics.h`) are globals that register themselves and go out in the metrics lines.
- All of it leaves the device as one framed **diagnostic stream** on the serial port; `bn-trace` (`tools/trace`) decodes a capture.
  A line of log text carries at most 192 bytes.

### Device checks and their desktop twins

A firmware can be built to check one thing on real hardware, or to show something in place of the test pattern, by a build switch: the checks (`-DBN_BOOK_CHECK=ON` and the rest) and the viewers of drawings, text and books (`-DBN_DRAWING_VIEWER=ON`, `-DBN_TEXT_VIEWER=ON`, `-DBN_BOOK_VIEWER=ON`, each with a tour that goes round by itself), all listed in `docs/building.md` (Firmwares that check one thing) with what each does and where it is described.
The five that are `reader::DeviceCheck`s (book, storage, layout, pages, import) cannot be combined, and none is in a normal firmware.
The power check (`-DBN_POWER_CHECK=awake`, `light` or `clock`, a record of the battery kept on the card) is a `reader::DeviceCheck` too, and goes with any of them.
`light` and `clock` need ESP-IDF's power management (`app/firmware/sdkconfig.power`), so each kind of power check is built in a directory of its own: `tools/idf -B "$PWD/build/fw-power-light" -DSDKCONFIG="$PWD/build/fw-power-light/sdkconfig" -DBN_POWER_CHECK=light build`.
A firmware that sleeps cannot be reached over USB: the power check keeps the device awake while USB power is there and for a minute after each start, and anything else that lets the chip sleep has to see to the same.
Flashing `-DBN_PARTITION_CHECK=ON` fills the fonts partition with a pattern in place of any fonts image, which has to be flashed again afterwards.
The desktop application runs the same checks and viewers when the environment variable of the same name is set, with `BN_STORAGE` naming a folder that stands for the card and `BN_SERIAL_OUT` a file to capture the stream in.

A check reports in the terms of a desktop tool that runs the same code on the same input, so that what a device found can be set beside what the desktop finds: the book check beside `bn-zip`, `bn-xml`, `bn-epub` and `bn-css`; the layout check beside `bn-lines --figures`; the pages check beside `bn-pages figures`; the import check beside `bn-bundle figures`.
When a check gains a figure, the matching tool prints it too.

### Fonts

The firmware reads no font files: `bn-font` (`tools/font`) draws the faces a preset names, at the sizes it gives, with FreeType on the computer that builds, and writes the fonts image that the firmware reads where it lies (`docs/fonts.md`).
`cmake --build --preset host --target fonts` makes an image of a preset (`tools/font/presets`: Noto unless `-DBN_FONTS=plex` or `source` or a preset file's path is given, with Courier Prime as the monospace face unless `-DBN_FONTS_MONO=family`), downloading its font files then and not before (`third_party/fonts`); the sizes are in `presets/ladder.preset`.
On a device the image is in the `fonts` partition of the firmware's partition table (`app/firmware/partitions.csv`); flashing a firmware leaves it as it was, and `tools/idf --device x4 -DBN_FONTS_IMAGE=PATH fonts-flash` writes it.
FreeType is only ever linked into `bn-font`.
No font is in the repository: the presets' fonts are fetched, each pinned by commit and hash, and what their licence asks of a firmware given out with them is in `THIRD_PARTY.md`; the tests of `bn-font` use Courier Prime, which the build fetches for them (`third_party/courier-prime`), and for kerning and ligatures two of the Noto files, fetched when a build with tests is built; and a preset naming fonts from someone's own computer stays out of it, as those fonts do.

## Conventions

- **Naming** (clang-tidy enforces it): namespaces `snake_case`; types and functions `PascalCase`; variables, parameters and members `camelCase`, with a trailing `_` on private members; constants `kPascalCase`.
- **An enum becomes a number only through `std::to_underlying`**, which assumes nothing of the type the enum is kept in, where a `static_cast` would state that type and silence the compiler if it were ever wrong.
  Where another type is wanted, the number is brace-initialised into it (`std::uint32_t{std::to_underlying(kind)}`), which the compiler refuses if it could narrow, or, for a constant, if its value does not fit: ESP-IDF's pins are `int`s, and a pin is a shift count as `unsigned{std::to_underlying(kPinBusy)}`, which no negative pin passes.
  A `static_cast` is left only for a number made narrower on purpose, such as a pin that is not a constant made unsigned.
- **Comments and the documents** say what the code does and why, in plain sentences.
  They describe the repository as it is: no references to plans, phases or decisions recorded anywhere else.
- **Tests** are named as sentences about behaviour (`TEST(Package, FindsTheCoverTheWayTheBookNamesIt)`).
  End-to-end tests compare a tool with something that shares none of its code (Python's `zipfile`, its expat, ElementTree) on books the test makes itself, and `e2e.Corpus` does the same on the real books in `corpus/`.
- **Everything that reads bytes a book's maker chose has a fuzz target** in `tests/fuzz/`, and a new reader comes with its own: the target, its seed inputs (`tests/fuzz/make_seeds.py` makes them, out of text written for the purpose), and a row in `tools/fuzz.py`.
  A target checks what the reader's header promises, not only that it does not crash, and holds each call to its stated bound.
  An input that finds a fault is cut down (`tools/fuzz.py --shrink`) and, once the fault is mended, kept as `tests/fuzz/inputs/<target>/found-<what it found>`.
  A target that does much for one input (sets text, walks pages, works a thing out a second way) counts its work and stops at a cap, so that its slowest input takes about 20 ms in the fuzzing build: `tools/fuzz.py` runs in the background, at the machine's lowest priority, where libFuzzer's limit of 10 s an input can be reached by an input that takes a tenth of that at the ordinary priority.
  A timeout it reports is timed at the ordinary priority (`fuzz_<target> -runs=1 FILE`) before it is taken for a hang.
- **End-to-end tests of the desktop application must not count turns.**
  A CI machine gives the application far fewer turns a second than a developer's does.
  Script them against the clock, and give a run longer if it has not finished.
- **Hidden files on the card.**
  Anything that lists a folder of the card passes over a name that begins with a dot, file or folder: a Mac writes a `._` file beside each file it copies to a card, and nobody can be asked to clear them each time.
- **Tests run side by side.**
  CI runs them one to a core, and a local run can do the same (`ctest --preset host -j 8`: under a minute on a ten-core Mac, against four one at a time).
  A test writes only files no other test writes: in a directory, or under names, of its own.
- **Output shown in the documents is real output** of the tools, not written by hand, cut to a line of each kind it has (`...` where lines are left out).
  It is taken again when its form changes, a line or a field added, changed or taken out, and not when only its figures do: its timings, counts and checksums are one run's, so a change that only moves them leaves it as it is, and pull requests open at once do not each rewrite the same lines.
  Prose that quotes a sample's figures is taken again with it.
  A figure the prose relies on is stated there, rounded or as a bound, not left to a sample, and is corrected when the sentence stops being true.
  Only a name that would be a real book's is replaced with a made-up one.
  A run of `tools/fuzz.py` is not shown there: its figures are different every run, and every change to a reader would rewrite them.
- **A size in a document** (the RAM a class takes, the flash a piece takes) is the firmware compiler's, measured, not the desktop's: the desktop is 64-bit and the device 32.
  `app/firmware/build/compile_commands.json` gives the command a file is compiled with, and the toolchain's `riscv32-esp-elf-size -A` what an object takes.
- **Third-party code** is not copied into the repository.
  A dependency is fetched when a build is configured, through `cmake/BnDownload.cmake` (which keeps it for every build and tries again when a download fails), pinned by hash (see `third_party/expat/`), and gets an entry in `THIRD_PARTY.md`, with its licence checked against its own licence file, before it lands.
  Where a method or a set of values came from somewhere else, a comment and `THIRD_PARTY.md` say so.
  `tools/check-deps.py` says which pinned dependency has a newer release, and a workflow runs it every day; a pin is moved by hand, version and hash together (`docs/checks.md`, Dependencies).
  The workflows' actions are pinned to commits, with the version in a comment, which Dependabot moves: a new `uses:` is pinned the same way.
- **The only real books in the repository are those in `corpus/`**, kept byte for byte as they were fetched, each listed in `corpus/README.md` with its authors, where it came from and its terms, and in `corpus/SHA256SUMS`.
  A book is added there only with both, and only on one of two grounds: it is in the public domain and everyone who wrote, translated or illustrated it died more than seventy years ago (the books from Project Gutenberg and Standard Ebooks); or the file itself states a licence that lets unchanged copies be passed on, such as CC BY-SA (the IDPF samples).
  Read the terms in the file, not only where it was downloaded from, and look at the fonts inside: a file that carries a font which may not be passed on stays out.
  No book from anyone's own library goes into the repository, and no captures from a device: a capture names the books on its owner's card.
- clang-tidy treats its findings as errors.
  Two that come up often: write a size as a literal (`32768`, not `32 * 1024`), and search for a character as a character (`find('.')`).
  GoogleTest's `ASSERT_TRUE` hides from clang-tidy that an `optional` has a value, so `*x` after `ASSERT_TRUE(x.has_value())` is a finding: compare with the optional itself (`EXPECT_EQ(cost, x)`), or stop the test with `if (!x) { FAIL() << ...; }`, which it can see.
- **What only one build refuses.**
  The code is C++23, and not every compiler that builds it has all of it (Apple's clang, for one, has no `std::views::enumerate`): a feature that one of them lacks fails only that one's build, so use one newer than C++20 only once CI has built it on all of them, and nothing of C++26's (`docs/architecture.md`).
  ESP-IDF compiles the firmware as GNU C++26 whatever it is told, so what C++26 no longer takes only the firmware's build refuses.
  The device's compiler makes `int32_t` a `long`, where both desktops make it an `int`: `std::max(x, 0)` with an `int32_t` builds on the desktop and only `tools/idf build` refuses it, so give `std::min`, `std::max` and `std::clamp` their type (`std::max<std::int32_t>(x, 0)`), and mind `printf`'s formats for it.
  GCC reads `T x(std::span(v).first(n), y);` as the declaration of a function, and only the Linux check says so: give the span its type (`std::span<std::int16_t>(v)`).
  MSVC warns, and so refuses, where `std::fill` or `std::fill_n` is given an `int` for bytes (`std::fill_n(bytes, n, 0xFF)`), and only CI's Windows job says so: give the value its type (a `constexpr std::uint8_t`).
  A test that makes up its input from a seeded generator draws each number in a statement of its own, never two among one call's arguments, whose order is the compiler's to choose (the Linux check on an Apple-silicon Mac is arm64 and CI's Linux x86-64, and they choose differently); and what `std::mt19937` gives is an `unsigned long` under GCC and an `unsigned int` under Clang, so a draw goes through a helper that gives a `std::size_t`.
