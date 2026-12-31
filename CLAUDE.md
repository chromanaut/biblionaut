# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.
It covers the rules, the commands, and the common pitfalls; each piece's own document in `docs/` explains how that piece works.

## What this is

Biblionaut is EPUB reader firmware for the Xteink X4 and X3 (ESP32-C3, no PSRAM, e-ink, SD card), written from scratch in C++23 with exceptions and RTTI disabled.
A separate firmware drives most of LilyGo's T5 S3 Pro Lite, an ESP32-S3 with PSRAM (`docs/t5.md`), and another drives part of M5Stack's PaperS3, which has the same panel (`docs/papers3.md`).
A third drives part of Metalio's E-Ink 4 Plus, an ESP32-S31 with a panel of the same kind (`docs/metalio4plus.md`), and a fourth part of Eegoread's A4 and A4 Lite, an ESP32-S3 whose panel has a controller (`docs/eegoreada4.md`).
A fifth drives Metalio's E-Ink 4, an ESP32-S3 whose panel has the X4's controller (`docs/metalio4.md`).
Everything except the hardware layer also builds and runs on a desktop, where nearly all testing happens.

## Documentation

`docs/` holds one document for each piece of the project, and `docs/README.md` is its index.
`README.md` explains what the project is for.

Read a piece's document before you change the piece, and update the document in the same change.
Give a new piece its own document, a line in `docs/README.md`, and a place in the table after "Where to start:" (below).

Write each fact in one place:

- A piece's document explains the problem that the piece solves, the design, the tradeoffs, and the limits.
  It also shows how to run the piece's tool or check, and points to the tests.
- A comment in a header states what a caller must know, in about 15 lines, and names the document.
- A comment in a source file explains why the code works as it does.

Update this file only when a rule, a command, or a check changes.

`tools/check-docs.py` requires one sentence per line in Markdown (`--fix` rewrites the lines), short table rows, and links that work.
It requires `docs/README.md` and the table below to list every document.
It also limits the length of each document and of each comment in a header.
Shorten a file that is over its limit, and add it to `docs/size-exceptions` only if it must be longer.
`docs/checks.md` (Documents and header comments) gives the reasons.

Where to start:

| To work on | Read |
|---|---|
| The parts, what each may use, the loop | `docs/architecture.md` |
| Building, flashing, how a firmware detects its device | `docs/building.md` |
| The devices Biblionaut runs on, their power, and their clocks | `docs/devices.md`, `docs/power.md`, `docs/battery-calibration.md`, `docs/wall-clock.md` |
| The T5, the PaperS3, the Metalio E-Ink 4 Plus, the Eegoread A4, and the Metalio E-Ink 4, separate boards | `docs/t5.md`, `docs/papers3.md`, `docs/metalio4plus.md`, `docs/eegoreada4.md`, `docs/metalio4.md` |
| The checks, CI, and the tools | `docs/checks.md`, `docs/tools.md`, `docs/fuzzing.md` |
| How much a card, a book, or a page can hold, and what the reader sees past it | `docs/limits.md` |
| Storage, ZIP, decompression, XML, the package, the table of contents | `docs/storage.md`, `docs/zip.md`, `docs/inflater.md`, `docs/xml.md`, `docs/package.md`, `docs/toc.md` |
| Style sheets and the styles each element resolves to | `docs/css.md`, `docs/css-cascade.md`, `docs/css-families.md`, `docs/document-sheets.md`, `docs/element-styles.md`, `docs/document-blocks.md` |
| Importing a book, and the files on the card | `docs/book-importer.md`, `docs/chapter-import.md`, `docs/mark-composer.md`, `docs/text-caser.md`, `docs/memory-budgets.md`, `docs/bundle.md`, `docs/contents-index.md`, `docs/segment.md`, `docs/place-file.md`, `docs/settings.md` |
| Laying out text in lines and pages | `docs/hyphenation.md`, `docs/line-breaker.md`, `docs/paragraph-setter.md`, `docs/page-chooser.md`, `docs/chapter-pager.md`, `docs/face-setting.md`, `docs/line-placer.md`, `docs/pages.md` |
| Fonts | `docs/fonts.md`, `docs/render-check.md`, `docs/glyph-store.md` |
| Drawings and pictures | `docs/svg.md`, `docs/pictures.md`, `docs/picture-cache.md`, `docs/drawing-spool.md`, `docs/page-pictures.md` |
| The panel, the buttons, and the screens | `docs/panel-and-buttons.md`, `docs/screens.md`, `docs/menus.md`, `docs/page-parts.md`, `docs/screen-text.md`, `docs/controls.md`, `docs/glyph-panel.md`, `docs/book-viewer.md`, `docs/drawing-viewer.md` |
| Presses, touches, and the book's menu | `docs/screen-input.md`, `docs/book-menu.md`, `docs/menu-contents.md` |
| The reading session and its diagnostics | `docs/viewer-diagnostics.md`, `docs/displayed-page.md`, `docs/book-notes.md`, `docs/panel-recovery.md`, `docs/reading-progress.md`, `docs/reading-stats.md`, `docs/book-progress.md` |
| Reusing chapter page counts | `docs/pagination-key.md`, `docs/page-index.md`, `docs/contents-places.md` |
| The library, the book shelf, and imports | `docs/library-index.md`, `docs/title-reader.md`, `docs/library-cover.md`, `docs/book-shelf.md`, `docs/shelf-importer.md`, `docs/foreground-import.md`, `docs/import-ahead.md`, `docs/import-ahead-chooser.md`, `docs/import-memory.md` |
| Finding, preparing, and drawing pages in the book viewer | `docs/page-finder.md`, `docs/page-preparation.md`, `docs/section-pages.md`, `docs/page-chrome.md`, `docs/page-history.md`, `docs/page-route.md`, `docs/page-drawer.md`, `docs/viewer-sleep.md`, `docs/sleep-drawer.md` |
| The device checks and their desktop counterparts | `docs/building.md` (Firmwares that check one thing), `docs/book-walk.md`, `docs/book-check.md`, `docs/layout-check.md`, `docs/pages-check.md`, `docs/import-check.md` |
| Traces, metrics, the diagnostic stream, crash reports | `docs/diagnostics.md`, `docs/turn-timing.md`, `docs/viewer-work-timing.md`, `docs/trace-summary.md`, `docs/memory-transitions.md`, `docs/trace-memory.md`, `docs/slow-turns.md`, `docs/x4-responsiveness.md` |
| Scripted desktop reading workloads and their timing reports | `docs/desktop-workloads.md` |
| The tour, which pages through the books by itself | `docs/book-tour.md` |
| The real books the tests read, what they cost, and pages of them drawn | `docs/real-books.md`, `docs/costs.md`, `docs/drawn-pages.md` |
| The name, the logos, and their colors | `docs/brand.md` |

## Writing

Write for an experienced C++ and embedded developer who is new to this project.
Explain e-ink refreshes, the quirks of EPUB files, typesetting, and the project's own terms, but not the basics of C++ or embedded work, such as what `volatile` guarantees.

In documents and comments:

- **Describe the code as it is now**, including its support for files that older firmware wrote.
  Put history in the commit message: how an earlier version worked, or what a change improved.
  Do not mention plans, phases, or decisions that are recorded elsewhere, or results from books outside the repository.
- **State an accepted tradeoff as a present fact**, with its reason: "A fast refresh would be quicker but would leave traces of the library on the page", not "The fast refresh saved 250 ms but left traces".
- **Leave out numbers that change.**
  Name a constant, not its value.
  Give a measured size, time, or count only where it explains a decision, and round it.
  Keep numbers that the hardware or a file format fixes, such as pins, datasheet timings, and file layouts.
- **Delete what the code, a test's name, or another document already says.**
- **Rewrite the passage that your change affects**, instead of adding a sentence after it.
  If the passage breaks these rules, rewrite all of it, and keep only the facts that the developer needs.

In all text, including commit messages:

- **Name who or what acts**, in the active voice: "the importer writes the chapter's segment", not "the chapter's segment is written".
  Repeat the noun where "it", "they", or "the one before" could mean two things.
- **Name a thing before you call it "the"**: "This script checks `docs/README.md`", not "The tool checks the list".
- **Begin with the subject**: "Only a device shows what the panel does", not "What the panel does, only a device shows".
- **Tell the developer what to do**: "Remove a file from the list when you shorten it", not "A change that shortens a file removes it from the list".
- Use the standard term for a thing: "allocates" and "frees", not "takes" and "lets go"; "logs", not "says"; "returns", "fails", "rejects", "caches".
- Write full clauses rather than chains of participles: "a chapter that has not been imported yet", not "a chapter not imported yet".
- Keep sentences short.
- Use American spelling, and the Oxford comma: "the panel, the card, and the buttons".
- Use the project's terms: "drop cap", not "dropped capital"; "refused" for a chapter that the importer gives up on (`kRefused`); and "the reader" for a person, unless it could mean code such as the segment reader.

On the device's screen (notes, menus), write for someone who knows nothing about how the firmware works.
Do not use "import", "bundle", or "segment", and if that person can do something about a problem, say what.

## Commands

The host build needs CMake 3.25+, Ninja, and a C++23 compiler.
At configure time it downloads expat, TeX's American English hyphenation patterns, FreeType, GoogleTest, and, for the `bn-font` tests, the Courier Prime font files; it downloads each once per checkout, into `.downloads/`, and every build in the checkout shares them.

```
cmake --preset host                # once, and after changes to CMake files
cmake --build --preset host        # debug, ASan + UBSan, the standard library's checks, warnings are errors
ctest --preset host                # every unit and end-to-end test
```

On Windows, build the host presets with MSVC from the Native Tools Command Prompt for VS that matches the processor: x64 or ARM64 (an x64 build on ARM runs emulated, and AddressSanitizer does not work there).
CI's Windows job runs `host-release`; MSVC has no undefined-behavior sanitizer.
The firmware, flashing, `tools/device-port`, `tools/measure-size.py`, `bn-symbolize`, `tools/queued`, and the heavy checks run on macOS and Linux.
On Windows, run them in WSL's Ubuntu 26.04 with GCC 15 (`CC=gcc-15 CXX=g++-15`; `tools/setup-ubuntu.sh` installs everything), from a clone in Ubuntu's own file system, never from a Windows checkout through `/mnt/c`; the tests there are the ones CI's Linux jobs run (`docs/building.md`, On Windows).

To run one test, run its test program directly, or name it to CTest:

```
./build/host/tests/epub_tests --gtest_filter='Package.*'
ctest --preset host -R e2e.BookCheck
```

The test programs are `core_tests`, `draw_tests`, `epub_tests`, `layout_tests`, `hw_tests`, `panel_tests`, `port_tests`, `ui_tests`, `reader_tests`, `checks_tests`, `tools_tests`, and `thread_tests`, in `build/host/tests/`.
With `BN_FONT_TOOL` enabled the build also includes `font_reader_tests`, which compares the two font paths in the viewer.
`thread_tests` holds the tests that start threads; the `threads` preset builds it alone, with ThreadSanitizer (below).
The end-to-end tests are named `e2e.*`; most are Python scripts in `tests/e2e/`, and CMake registers them only if it finds Python 3 at configure time.
The scripts report what is wrong, and run the tools and the desktop application, through `tests/e2e/support.py`: a run has no `BN_*` variable in its environment but those that its test sets.
The second implementations that they compare the tools with are in `tests/e2e/reference/`, a module for each piece, which `tools/check-books.py` and the makers of some fuzz seeds use too.
The fuzz targets are `fuzz_*` in `build/host/tests/fuzz/`; in these builds, the tests named `fuzz.*` run each target over the inputs kept for it in `tests/fuzz/inputs/`.
A test's name is not its file's name (`fuzz.Font` runs `fuzz_font`, `e2e.PagesTool` runs `pages_tool.py`).
Every test preset fails when it runs no test (`noTestsAction` in `CMakePresets.json`), so a pattern that matches nothing is an error; `ctest -N -R` shows what a pattern selects.
A `ctest` run without a preset (`ctest --test-dir`) still passes when it finds no test: pass it `--no-tests=error`.

`host-release` is the optimized preset without sanitizers (`build/host-release`).
Use it to time anything and to run the tools over many files.
Run its tests too (`ctest --preset host-release`): a few things are built differently when a sanitizer is present, the heap inside a block among them, and the firmware has no sanitizer.

The `window` preset (`build/window`) builds only the desktop application, with a window made with SDL, which that build downloads (`BN_DESKTOP_WINDOW`).
`./build/window/app/desktop/biblionaut-desktop --window` draws the device's simulated panel and buttons; click the buttons, or press them from the keyboard.
Its only test is `e2e.Window` (`ctest --preset window`).
`hw/desktop/device_profile.h` is the one place that describes which parts of each device the desktop simulates, and `BN_DEVICE` selects one (`docs/panel-and-buttons.md`).
Opening the window puts it on the screen of whoever is at the computer.
The test uses SDL's `dummy` video driver, which needs no screen; with that driver, `SDL_VIDEO_DUMMY_SAVE_FRAMES=1` saves each frame the window would show as a BMP in the current folder.

`tools/check-books.py FOLDER` runs `bn-zip`, `bn-xml`, `bn-epub`, `bn-css`, `bn-png`, `bn-gif`, `bn-jpeg`, `bn-bundle`, and `bn-pages` over every EPUB under a folder, and compares each result with Python's reading of the same book.
It imports every chapter of each book and walks the pages of the first few short ones (`--walk-all` walks every chapter; use the `host-release` tools for that).
CTest runs it over `corpus/` as `e2e.Corpus`.
For those books, `corpus/NOT-COMPARED` states how much their chapters lack of what Python finds and how much was not compared, and the script fails when a count differs.
If your change moves a count, update the count's line in the same change.
Run it, with the `host-release` tools, over any larger collection of books that a change could affect.
`e2e.CorpusCosts` compares the cost of importing and paging the books in `corpus/`, as the import check and the pages check count it, with the baseline `tests/corpus-costs.txt`.
If your change moves a count, rewrite the baseline in the same change (`tools/check-costs.py --rewrite`, `docs/costs.md`).
`e2e.DrawnPages` compares a handful of pages of those books, and the reader's own screens, drawn as a device draws them, with the baseline in `tests/drawn-pages/`: a page's lines, and each glyph's position, face, and character; a screen's texts, rectangles, and touch areas; and a checksum of the pixels of each.
If your change draws any of them differently, rewrite the baseline in the same change (`tools/check-drawn-pages.py --rewrite`, `docs/drawn-pages.md`).

### The other checks

CI runs all of these (`.github/workflows/ci.yml`); run them all before you hand work over.

| Check | Command |
|---|---|
| Formatting | `tools/check-format.sh` (`--fix` rewrites) |
| Constructs the portable parts must not use | `tools/check-banned.py` |
| Documents and header comments (Documentation, above) | `tools/check-docs.py` |
| clang-tidy on the host build | `tools/check-tidy.sh` |
| Firmware build | `tools/idf build` |
| Nothing in the portable parts can throw | `tools/check-firmware-symbols.sh` (after a firmware build) |
| clang-tidy on the code the firmware compiles | `tools/check-firmware-tidy.py` (after a firmware build) |
| Firmware flash and RAM within `app/firmware/size-limits` | `tools/check-firmware-size.py` (after a firmware build; pass the build directory if it is not the default) |
| The tests again, optimized and without sanitizers | `cmake --build --preset host-release && ctest --preset host-release` |
| The desktop application with its window (CI: macOS, Linux, and Windows) | `cmake --preset window && cmake --build --preset window && ctest --preset window` |
| The tests that start threads, with ThreadSanitizer | `cmake --preset threads && cmake --build --preset threads && ctest --preset threads` |
| CI's Linux builds: GCC 15, with and without sanitizers | `tools/linux-check.sh` (needs Docker running; `--tests`, or arguments for `ctest`, runs their tests too) |

If your change needs more flash or RAM than `app/firmware/size-limits` allows, raise the limit there, as the size check's message explains.

For a pull request that changes only Markdown files, PNGs under `docs/images/`, and `docs/size-exceptions`, CI runs only the [documentation checks](docs/checks.md#how-ci-runs-the-checks).
The only check required to merge a pull request is `CI passed`, the last job, which waits for all the others.
A new job in `ci.yml` must go in that job's `needs`, or nothing waits for it (`docs/checks.md`).
Every job of every workflow states a limit (`timeout-minutes`), several times as long as the job takes, and a new job states its own.

### Heavy checks take turns

`tools/linux-check.sh`, `tools/check-tidy.sh`, `tools/check-firmware-tidy.py`, and `tools/fuzz.py` each use every processor for minutes.
Each one waits until no other heavy check is running on the machine, whichever checkout started it (`tools/queued`).
`tools/queued --list` shows what is running and what is waiting, and `--watch` keeps showing it until you stop it.
A wait can last far longer than the check itself, so start these checks in the background.
Do not bypass the queue by typing the `cmake` or `docker` command a script would have run.

- Give anything else equally heavy a turn in the same queue: `tools/queued COMMAND`.
- A turn takes the whole machine unless the command declares how many processors it uses (`tools/queued --cores 2 COMMAND`); commands that declare their cores run side by side.
  Declare cores for anything that uses one or two processors: one test program, a trial that compiles one file and runs one test, a script that mostly waits.
  Never declare fewer cores than the command uses.
- Give each check its own turn, not one turn for a script that runs several.
  A trial of many planted faults takes one turn per fault, not one for all of them: a turn that lasts a quarter of an hour blocks everything that needs the whole machine, and everything queued behind it.
- Give a command that finishes within half a minute a limit (`tools/queued --limit 30 COMMAND`).
  It then skips the wait behind long turns, even on its first run.
  The queue kills it, and everything it started, if it runs past the limit, so a limit also stops a test with a planted fault from holding its turn forever.
- A run on a device, flashing and capturing in one command, takes turns the same way in the device's own queue: `tools/queued --name x4 sh -c '...'`.
- Work that is in no hurry and is not being timed goes in the background queue (`tools/queued --background COMMAND`).
  Nothing in the other queues waits for it, and it runs at the machine's lowest priority (on a Mac, the efficiency cores), where it does far less work per minute: about a ninth as much on a busy Mac.
  `tools/fuzz.py` runs its targets this way, after a whole-machine turn to build them.
  Started inside an ordinary turn (`tools/queued --cores 4 tools/fuzz.py ...`), it does all its work in that turn, at normal priority.

### Firmware builds in CI

CI builds each board's firmware once with no build switch and once with the book viewer (`-DBN_BOOK_VIEWER=ON`, the firmware for reading books on a device): the X4 and X3's, the T5's, the PaperS3's, the Metalio E-Ink 4 Plus's, the Eegoread A4's, and the Metalio E-Ink 4's.
The T5, the PaperS3, and the Metalio E-Ink 4 Plus draw on their panels only with a second switch, which their book viewer builds also have (`-DBN_T5_PANEL=ON`, `-DBN_PAPERS3_PANEL=ON`, `-DBN_METALIO4PLUS_PANEL=ON`).
CI also builds the T5 and Metalio E-Ink 4 Plus book viewers with both `-DBN_PICTURE_JOBS=ON` and `-DBN_IMPORT_JOBS=ON`.
It does not build the standalone device checks or the other viewers.
When a change touches code that a switch builds, build and test that switch locally; to have CI build a switch as well, add an entry to the matrix of its firmware job, and the build's limits to `app/firmware/size-limits`, without which the job fails.

### Fuzzing

CI's checks do not fuzz: they only run the fuzz targets over their kept inputs.
Fuzzing has its own workflow (`.github/workflows/fuzz.yml`), which no pull request waits for.
The workflow runs each target for five minutes in each build on a pull request that changes anything a target is built from, and for half an hour on main every night; `gh workflow run fuzz.yml -f seconds=3600 -f targets='svg png'` runs the named targets for any length of time.
A run on main saves the inputs the engine has kept, so the next run continues from them.
A run that finds something fails, and the input is among its artifacts (`gh run download`).

`tools/fuzz.py` builds the targets with LLVM's fuzzing engine and runs each one for a minute (`--time SECONDS` for longer; name targets to run only those).
It uses two builds: one with AddressSanitizer, and one without, where the heap inside a block has the firmware's layout.
After a change to anything a fuzz target is built from (anything that reads a book's bytes or the fonts image; `docs/fuzzing.md` lists the targets and what each covers), run it for its minute on the affected targets.
Report what it found; the pull request's fuzz run is longer, and is reviewed before the pull request is merged.
It keeps the inputs the engine has saved, each input that made a target fail, and its logs in `.fuzz/`, which git ignores; its two builds are in `build/fuzz` and `build/fuzz-noasan`.

### LLVM and the Linux check

The format check and clang-tidy need the LLVM major version named in `tools/llvm-version`.
The project's own Mac runs lint for pull requests from this repository and needs the new LLVM installed by hand before the file changes (`docs/checks.md`, CI's Macs).
The Linux check catches what a macOS build misses, such as a header that libc++ includes implicitly and libstdc++ does not, or code that only GCC parses differently.
Before you hand work over, run its builds, not its tests: CI's Linux jobs run the tests on every pull request, and `--tests` runs them locally, for example when those jobs have failed.
If Docker is not running, say that the check was not run.

### Firmware

`tools/setup-idf.sh` installs the pinned ESP-IDF into `.esp/`; run it once.
`tools/idf` runs that ESP-IDF's `idf.py` on `app/firmware` and passes its arguments through, so build options come first: `tools/idf -DBN_BOOK_CHECK=ON build`.
The firmware build also compiles `bn-hyphen` with the computer's own compilers (in `app/firmware/build/host-tools`), and uses it to generate the hyphenation table compiled into the firmware (`third_party/hyph-en-us`).

Flashing overwrites the firmware on the device, the bootloader included: do not flash unless asked.
Flash a device by its name, `tools/idf --device x4 flash`.
Reset or flash a device only while its firmware is idle, never during a refresh, a tour, or a check: the reset can leave the panel's high voltages on (`docs/building.md`, When to reset or flash).
`tools/device-port` finds the device's port by its MAC address, from `~/.config/biblionaut/devices` (one `name MAC board` per line, where the board is optional; the file is outside the repository); `tools/device-port --list` shows what is attached.
While more than one device is attached, `tools/idf` refuses to flash, monitor, or erase without `--device` or `-p`: an X4 and an X3 can be attached at once, and their ports change.
One firmware runs on both: at startup it detects which device it is running on and drives that device's panel (`docs/building.md`, Which device).
Never run an X4 firmware on an X3 to see what happens: their panel controllers take different commands.
The T5 S3 Pro Lite, an ESP32-S3, has its own firmware: `tools/idf --board t5 build` builds it in `app/firmware/build-t5`, with its settings there, and every check that reads a build must be given that directory (`docs/building.md`, Other boards; `docs/t5.md`).
The power chip of the T5's panel generates the panel's high voltages: no firmware may wake that chip, or drive the panel, unless the device's owner is watching.
The same holds for the PaperS3's panel (`tools/idf --board papers3`, `docs/papers3.md`), whose high voltages GPIO46 switches on.
It holds for the Metalio E-Ink 4 Plus's panel too (`tools/idf --board metalio4plus`, `docs/metalio4plus.md`), whose TPS65185 its expander wakes.

The firmware is compiled at `-O2` (`app/firmware/sdkconfig.defaults`); record device timings only from such a build.
ESP-IDF's default is `-Og`, where the inflater runs a third slower.
A difference of up to a fifth between two builds is not evidence of a change's effect: where the linker places code moves the timing of unchanged code by 12 to 20% from one build to the next.
Measure a change's effect on the device in one of three ways: an exact count from the desktop multiplied by a rate measured on the device; a slope within one build (the same code given more work); or both versions built into one firmware and selected at run time.
When you report such a figure, name the method, and say whether you measured the figure on the device, measured it on the desktop, or calculated it.

ESP-IDF writes a build's settings to `app/firmware/sdkconfig` on the first build and keeps them.
After a change to `sdkconfig.defaults` or to the pinned ESP-IDF, delete that file so the build picks up the change (`grep OPTIMIZATION app/firmware/sdkconfig` shows what a build uses).
Until then the build stops and lists the settings that disagree (`tools/check-sdkconfig.py`).
The check requires every setting that a defaults file names to have that file's value, so a setting that only one build needs goes in its own defaults file, never into `sdkconfig` through `menuconfig`.

## Architecture

### Parts and their dependencies

```
app/desktop, app/firmware  ->  app, checks, hw    (the entry points)
checks                     ->  app, layout, draw, epub
app                        ->  library, reader, trials    (never hw, never checks)
library, reader, trials    ->  settings    (never each other)
settings                   ->  books, ui
books                      ->  layout, draw, epub    (never ui)
ui                         ->  layout, draw, epub    (never books, never hw)
layout                     ->  draw, epub
epub, layout, draw         ->  core    (never hw)
hw                         ->  core
```

Each part is a library with its own include directory (`<part>/include/<part>/`, sources in `<part>/src/`), so a part can only include what it links against.
A part passes on what it links, so `library` also uses `books`, `ui`, and `core`.
`cmake/BnParts.cmake` defines the portable parts once for both builds.
The host build (root `CMakeLists.txt`) adds `hw/desktop` and `hw/panel`.
The firmware (`app/firmware`, an ESP-IDF project) adds `hw/esp32`, `hw/panel`, and the board's own code through the component `app/firmware/components/bn_hw`: `hw/xteink`, `hw/x4`, and `hw/x3` for the X4 and X3, `hw/t5` for the T5, `hw/papers3` for the PaperS3, or `hw/metalio4plus` for the Metalio E-Ink 4 Plus, with `hw/s3panel` for the panel code those three share, or `hw/eegoreada4` for the Eegoread A4 and A4 Lite, or `hw/metalio4` for the Metalio E-Ink 4, and `hw/parts` for the drivers of parts that more than one board has.
One firmware runs on both the X4 and the X3: at startup it detects which one it is running on (`hw/xteink/board.h`) and drives that device's panel controller, the X4's SSD1677 (`hw/parts/ssd1677.h`, with the X4's values in `hw/x4`) or the X3's UC8253 (`hw/parts/uc82xx.h`, with the X3's values in `hw/x3`, `docs/panel-and-buttons.md`).
Drawing code sends the panel images one strip at a time (`core/display.h`).
`hw::PlanePanel` (`hw/panel`) writes them into a controller that keeps two image planes (`hw/plane_controller.h`), as the X4's, the X3's, and the desktop's simulated controller do, and keeps the planes consistent with the controller's rules.
Only `hw/` and `app/firmware` may include ESP-IDF or FreeRTOS headers.

`core` defines the interfaces through which everything else reaches the outside world (`Clock`, `Storage`, `Display`, `Input`, `Power`, `Light`, `Haptics`, `WallClock`, `ByteSource`, `ByteSink`, `ByteStore`, `ByteMap`, `NorFlash`, `CrashStore`, `MemoryProbe`).
`reader::App` receives them in a `Services` struct: the entry points pass the linked hardware layer's implementations (`app::DefaultServices()`, `app/include/app/default_services.h`), and tests pass the fakes in `tests/support/`.
`app` and the parts below it do not link `hw`: their code reaches the hardware only through that struct.
`ui` holds what every screen is made with, such as the glyph panel, the parts of a page, menus, controls, and the queue of presses; it knows no screen, no book, and no setting, so a piece that needs one of those belongs in a part above it.
`books` holds the pieces that need no screen, such as the shelf, the importer, the search for a page, a page's pictures, and the reading statistics; `settings` holds what the library and the book viewer both show or save.
`library` holds the list of books and the tabs beside it, `reader` the book viewer and its menu, `trials` the test pattern and the drawing and controls viewers, and `app` the application, which shows one of them at a time.
Put a new piece in the lowest of these parts that it can work in: in `books` unless it needs `ui` or a setting.
These six parts share the namespace `bn::reader`.
The device checks are a part of their own (`checks/`, namespace `bn::checks`), which uses `app`; `app` names no check, and runs the checks an entry point gives it (`checks/setup.h`) only through `reader::DeviceCheck`.

### Rules for the portable parts

`core`, `epub`, `draw`, and `layout` target a device with a few hundred KB of RAM:

- No general heap allocation: no `std::string`, `std::vector`, `std::function`, `std::shared_ptr`, or other standard type that allocates, no `new` or `malloc`, no iostreams, no C stdio streams (placement new into the caller's memory and `snprintf` into a caller's buffer are fine).
  `tools/check-banned.py` enforces this.
- Nothing that can throw; with exceptions disabled, a throw aborts.
  That rules out more than it seems: `string_view::substr`, `.at()`, `optional::value()`.
  `tools/check-firmware-symbols.sh` finds calls into exception support in the firmware's build of these parts.
  `.value()` on `std::optional` and `std::expected` leaves no such call, only an abort, so `tools/check-banned.py` rejects it: check for the value, then read it with `*` or `->`.
- The caller provides the memory: a span to work in (`Package`, `ZipEntryReader`'s window), an `Arena`, or a `RegionHeap` inside a block the caller owns (which is how expat gets its memory).
  An object that needs more memory than it was given reports that; it never allocates more.
- Every failure is a return value, usually a status enum with a `...Name()` function for diagnostics.
  A function that returns a status and a value should return `std::expected` of the two (`Storage::Open`, `PlaceFile::Read`).
  A function fills in a reference parameter instead where `std::expected` does not fit: a step whose ordinary results include statuses such as `kMore` and `kEnd`, a function that also reads the reference, or one whose later steps fill the reference in (`docs/architecture.md`).
  Never trust input from a book or a card: any sequence of bytes must end in a status.

The other parts, the tools, and the tests may use the heap and the allocating standard types where that is simpler.
`new (std::nothrow)` behaves as documented (see `core/heap.h`).
The function that sets up a check or a viewer for `reader::App` (`checks/setup.h`, `app/viewers.h`) allocates it as one block of the device's heap, which a `static_assert` in `app/firmware/main/app_main.cpp` limits to 128 KiB; the check or viewer allocates anything more it needs separately (`docs/checks.md`, The largest block the heap can allocate).

### How a book is read

Reading streams through a chain of small buffers and never holds a whole file in memory:

1. `core::Storage`, with at most eight files open;
2. `core::BlockFile`, one 4 KB buffer over a file;
3. `epub::ZipArchive`, which finds entries, and `epub::ZipEntryReader`, a `ByteSource` over one entry that inflates through `core::Inflater` with a 32 KB window;
4. `epub::XmlParser`, expat fed 1 KB per `Step()`, which calls an `XmlHandler`;
5. `epub::Package`, and everything after it: the book's style sheets and the styles each element resolves to, the blocks of a document, the importer that writes them into the book's file on the card, the pager that lays out a chapter in pages, and the screens that show them, each described in its own document (above).

The code opens a book twice, with one `BlockFile` for the ZIP directory and one for the entry being read; sharing one would mean a re-read at every switch between them.
`ZipArchive::Find` looks an entry up by name, starting where its last search ended.
When code requests names in the directory's own order, each costs almost nothing; a name that it requests out of order, or one that does not exist, can cost a read of the whole directory.
So code that needs many entries walks the directory once with `Next` (as `Package::FindFiles` does), and opens a spine document from the position the package stores for it (`SpineItem::record`), not by looking its name up again.
Code that works in steps never calls `Find`: it searches with `ZipArchive::FindStep`, or opens a file with `BookFiles::BeginOpen` and `StepOpen`, which examine a bounded part of the directory in each call.

The importer writes each book into a single file on the card, a bundle (`docs/bundle.md`, and `docs/segment.md` for a chapter's bytes).
The bundle holds a header page and tables that the importer writes once, two slots of chapter records that it writes alternately, and the chapters' segments, which it appends at the end.
So a power loss loses at most the chapter that the importer is importing.
Any change to the bundle must keep three rules:

- Nothing committed shares a 512-byte sector with anything written later.
- Each step does at most a stated amount of card I/O: a step of the bundle itself reads at most one page and writes at most one, a segment-writer call that is not a step writes at most two pages, and an importer step at most `ChapterImporter::kMostPagesPerStep`.
- When you change the bytes that a bundle or a segment holds, raise `kBundleFormat`.
  The code then rejects an older bundle instead of misreading it, and the book viewer remakes the bundle if its EPUB is on the card.

When you change what the importer writes but keep the bundle's format, raise `kImportTextRules` or `kImportVersion` (`epub/chapter_import.h`).
The book viewer rebuilds every bundle that records another value of either, so each such change has every book imported again (`docs/chapter-import.md`, The versions).

The place file (`epub/place_file.h`, `docs/place-file.md`) and the reader's settings (`settings/settings_file.h`, `docs/settings.md`) are the only files on the card that are not rebuilt from a book, apart from the library's index (`books/library_index.h`, `docs/library-index.md`).
The code rejects a place file with a different `kPlaceFormat`, so a change to its format loses every saved place, and settings with a different `kSettingsFormat`, so a change to their format loses them.
A change to `kLibraryFormat` loses less: the library reads the titles again from the EPUBs, and shows each book as new until it is opened again.

### One loop, in slices

The application is a single loop that calls `App::Tick()`.
The code does long-running work a slice at a time (`XmlParser::Step()`, `Package::Step()`, `TocReader::Step()`, `CssReader::Step()`, and the checks' `Tick()`, which works for about 20 ms and then returns), so the panel and the buttons keep working around it.
Between turns the loop pauses for as long as `App::PauseUs()` returns, in `hw::WaitForTurn(app.Idle())`; the hardware layer ends the wait early when a button event arrives or the panel becomes idle.
While the application is idle, the loop waits longer, and the chip may sleep.
Every piece has a stated bound on its work that no input can exceed, and a test that enforces it (`Inflater::MostInputFor()`, `Package::kEntriesPerStep`, `ZipArchive::kRecordsPerFindStep`, `LineBreaker::MostWorkFor()`, `CssCascade::MostWorkFor()`, `StyleStack::MostWorkFor()`, `DocumentBlocks::MostWorkFor()`, `ChapterImporter::kMostPagesPerStep`, `ChapterImporter::kMostTagsPerStep`).
A piece that calls other bounded pieces calls them a stated number of times per call: `ParagraphSetter` gives the line breaker at most one item, and a step of `ChapterPager` makes one call to the segment reader or one to the setter.
On the device a watchdog monitors the loop: if no turn runs for five seconds, it stops the firmware with a crash report.

Outside the loop, `hw` does work that does not wait for a turn.
On the device, an ESP-IDF timer reads the buttons in ESP-IDF's timer task, and an interrupt on the panel's BUSY line signals the end of a refresh.
Anything shared between tasks, or with an interrupt, goes through a FreeRTOS queue or semaphore, a lock, or a `std::atomic` with the memory ordering it needs, never `volatile`.
A critical section uses `portENTER_CRITICAL` on a `portMUX_TYPE`; never mask interrupts or suspend the scheduler.
Never rely on a single core, or on task priorities, to keep two pieces of code apart: on a dual-core chip they run at the same time.
A portable object is used by one task at a time; where two tasks need the same object, its owner provides the lock, and the owner's header documents it.
The desktop uses one thread by default and can run jobs on a second thread with `BN_PICTURE_JOBS=1`.
Review code shared between tasks against these rules.
Work that one task hands to another goes through `core::Handoff` (`core/handoff.h`), and the end of a panel BUSY period, which passes between the panel driver and the interrupt handler, goes through `hw::BusyWatch` (`hw/busy_watch.h`).
Their tests run the two sides on two threads under ThreadSanitizer (the `threads` preset, `docs/checks.md`).
Any new way for two tasks to share something gets its own test in `thread_tests`, so ThreadSanitizer checks it too.

### Diagnostics

- **Trace spans** (`core/trace.h`): each part lists its span IDs once, in `<part>/trace_ids.h`.
  An ID's index is part of the trace format: add new IDs at the end and never renumber.
  `tools/trace/names.cpp` builds the decoder's name table from those lists.
- **Counters and gauges** (`core/metrics.h`) are globals that register themselves and are emitted in the metrics lines.
- All of it leaves the device as one framed **diagnostic stream** on the serial port; `bn-trace` (`tools/trace`) decodes a capture.
  A log line carries at most 192 bytes.

### Device checks and their desktop counterparts

A build switch builds a firmware that tests one thing on real hardware, or shows something other than the test pattern.
The switches are the checks (`-DBN_BOOK_CHECK=ON` and the others) and the drawing, controls, and book viewers (`-DBN_DRAWING_VIEWER=ON`, `-DBN_CONTROLS_VIEWER=ON`, `-DBN_BOOK_VIEWER=ON`).
`docs/building.md` (Firmwares that check one thing) lists them all, with what each does and which document describes it.
The five checks that are `reader::DeviceCheck`s (book, storage, layout, pages, import) cannot be combined, and none of them is in a normal firmware.
The power check (`-DBN_POWER_CHECK=awake`, `light`, or `clock`, which records the battery on the card) is also a `reader::DeviceCheck`, and combines with any of them.
Every firmware has ESP-IDF's power management (`app/firmware/sdkconfig.power`), which `light` and `clock` need; build each kind of power check in its own directory: `tools/idf -B "$PWD/build/fw-power-light" -DSDKCONFIG="$PWD/build/fw-power-light/sdkconfig" -DBN_POWER_CHECK=light build`.
Every device but the X3 also sleeps lightly while the book viewer waits for a press or a touch (`docs/power.md`, Light sleep while reading).
A computer cannot reach a sleeping firmware over USB.
The power check and the application keep the device awake while USB power is present and for a minute after each start, and any other code that lets the chip sleep must do the same.
Flashing `-DBN_PARTITION_CHECK=ON` overwrites the fonts partition with a fixed pattern, so flash the fonts image again afterward.
The desktop application runs the same checks and viewers when the environment variable of the same name is set; `BN_STORAGE` names a folder that stands in for the card, and `BN_SERIAL_OUT` names a file to capture the stream in.

A check reports in the terms of a desktop tool that runs the same code on the same input, so a device's results can be compared with the desktop's.
The book check matches `bn-zip`, `bn-xml`, `bn-epub`, and `bn-css`; the layout check matches `bn-lines --figures`; the pages check matches `bn-pages figures`; the import check matches `bn-bundle figures`.
When a check gains a figure, the matching tool prints it too.

### Fonts

The ordinary reader firmware reads prebuilt glyphs.
`bn-font` (`tools/font`) renders the faces a preset names, at the sizes it lists, with FreeType on the build machine, and writes the fonts image that the firmware reads in place (`docs/fonts.md`).
`cmake --build --preset host --target fonts` builds the image for a preset from `tools/font/presets`: Noto by default, or `-DBN_FONTS=plex`, `source`, or a preset file's path, with Courier Prime as the monospace face unless `-DBN_FONTS_MONO=family` names another.
It downloads the preset's font files only then (`third_party/fonts`); the sizes are in `presets/ladder.preset`.
On a device the image lives in the `fonts` partition of the firmware's partition table (`app/firmware/partitions.csv`).
Flashing a firmware leaves that partition unchanged; `tools/idf --device x4 -DBN_FONTS_IMAGE=PATH fonts-flash` writes it.
FreeType runs in the host font tools and two firmwares that draw glyphs from font files on a device (`docs/render-check.md`).
The render check measures what that costs (`-DBN_RENDER_CHECK=ON`), and the X4 glyph trial draws part of a book's text that way in the book viewer (`-DBN_GLYPH_TRIAL=ON`).
The repository contains no fonts.
The build downloads the presets' fonts, each pinned by commit and hash, and `THIRD_PARTY.md` lists what their licenses require of a firmware distributed with them.
The build downloads Courier Prime for the `bn-font` tests (`third_party/courier-prime`), two Noto files for kerning and ligatures, and Noto Serif Regular for the viewer comparison.
The X4 glyph trial can also compare paragraph widths with the installed image at 30 px (`BN_READER_PLAN` in `docs/render-check.md`).
The optional `builtin-fonts` target packs thirteen Noto files, their plans, and a rasterized Barlow interface into the fonts partition for the X4 size trial (`BN_BUILTIN_FONTS` in `docs/render-check.md`).
The interactive reader uses the same partition with `BN_BOOK_VIEWER` and either `BN_RUNTIME_FONTS` (ordinary card paths) or `BN_LIVE_FONTS` (isolated data, same books).
With `runs.epub`, `BN-RUNS` and `BN-RUNS-SANS` exercise all three reading families on the same page and compare turns and resume against the installed faces.
With `styles.epub`, the same commands exercise all nine faces.
With `scaled.epub` use `BN-SCALED` and `BN-SCALED-SANS` to compare mixed CSS sizes with a 31 px body and the version 7 partition.
Its partition test also downloads Noto Sans Mono Regular and Barlow Regular.
A preset that names fonts from someone's own computer stays out of the repository, as those fonts do.

## Conventions

- **Naming** (clang-tidy enforces it): namespaces `snake_case`; types and functions `PascalCase`; variables, parameters, and members `camelCase`, with a trailing `_` on private members; constants `kPascalCase`.
- **Convert an enum to a number only with `std::to_underlying`**, which assumes nothing about the enum's underlying type; a `static_cast` would state that type and silence the compiler if it were ever wrong.
  To get another integer type, brace-initialize it from the result (`std::uint32_t{std::to_underlying(kind)}`); the compiler rejects that if it could narrow, or, for a constant, if the value does not fit.
  For example, ESP-IDF's pins are `int`s, and a pin used as a shift count is `unsigned{std::to_underlying(kPinBusy)}`, which no negative pin passes.
  Use `static_cast` only to narrow a number on purpose, such as converting a pin that is not a constant to unsigned.
- **Comments and documents** follow Writing (above).
- **Name tests as sentences about behavior** (`TEST(Package, FindsTheCoverTheWayTheBookNamesIt)`).
  End-to-end tests compare a tool with an implementation that shares none of its code (Python's `zipfile`, its expat, ElementTree) on books the test generates, and `e2e.Corpus` does the same on the real books in `corpus/`.
- **Everything that reads bytes chosen by whoever made a book has a fuzz target** in `tests/fuzz/`, and every new reader comes with one: the target, its seed inputs, an entry in `docs/fuzzing.md`, and a line at the end of `tests/fuzz/targets.txt` with the longest input that the engine may make for it.
  The fuzz workflow keeps its inputs by the targets' groups of four in that list's order, so a line added higher up separates every later target from the inputs kept for it.
  The build and the tools read their targets from that one list.
  A module named after the target in `tests/fuzz/seeds/` generates its seeds from text written for the purpose, and `tests/fuzz/make_seeds.py` runs that module.
  `e2e.FuzzSeeds` fails while the kept seeds are not what the script generates, while an input kept for a target is longer than its line in the list allows, and while the list leaves out a target.
  A target checks what the header of the code it tests promises, not only that it does not crash, and checks that each call stays within its stated bound.
  Shrink an input that finds a fault (`tools/fuzz.py --shrink`) and, once the fault is fixed, keep it as `tests/fuzz/inputs/<target>/found-<what it found>`.
  A target that does a lot of work per input (lays out text, walks pages, computes something a second way) counts its work and stops at a cap, so its slowest input takes about 20 ms in the fuzzing build.
  `tools/fuzz.py` runs in the background at the machine's lowest priority, where an input that takes a tenth of libFuzzer's 10-second limit at normal priority can reach the limit.
  Before treating a reported timeout as a hang, time the input at normal priority (`fuzz_<target> -runs=1 FILE`).
- **End-to-end tests of the desktop application must not count turns.**
  A CI machine gives the application far fewer turns per second than a developer's machine does.
  Write them against the clock, and give a run more time if it has not finished.
- **Hidden files on the card.**
  Code that lists a folder on the card skips every name that begins with a dot, file or folder: a Mac writes a `._` file beside each file it copies to a card, and nobody should have to delete them each time.
- **Tests run in parallel.**
  CI runs them one per core, and a local run can do the same (`ctest --preset host -j 8`: under a minute on a ten-core Mac, against four minutes serially).
  A test writes only files that no other test writes: in its own directory, or under its own names.
- **Show real output of the tools in the documents**, trimmed to one line of each kind (`...` marks omitted lines).
  Capture it again when its format changes, not when only its figures change, and do not quote its figures in the text.
  Replace a name that would identify a real book with a made-up one, and change nothing else.
  Never show a run of `tools/fuzz.py`, because its figures differ on every run.
- **Measure sizes with the firmware compiler**, because the desktop is 64-bit and the device is 32-bit.
  After `tools/idf reconfigure`, `tools/measure-size.py layout::ChapterPager` prints the size of a class, and `tools/measure-size.py layout/src/chapter_pager.cpp` prints the size of a file's code (`docs/checks.md`, The size of a class or a file's code).
- **Third-party code** is never copied into the repository.
  The build downloads each dependency at configure time through `cmake/BnDownload.cmake` (which shares it across builds and retries a failed download), pinned by hash (see `third_party/expat/`).
  Each dependency gets an entry in `THIRD_PARTY.md`, with its license checked against its own license file, before it is merged.
  A project whose code or tables ship in a firmware also gets a part in the table of `tools/firmware-notices.py`, which writes the notices beside each firmware, and a row in `settings/src/about.cpp`.
  The row names the project's license texts, which `tools/firmware-notices.py --shown BUILD` writes from a firmware build into `third_party/licenses/about`; read what the command changed there, and commit it.
  The firmware build fails if it links a file whose copyright holder that table does not have (`docs/building.md`, The notices).
  Where a method or a set of values comes from elsewhere, a comment and `THIRD_PARTY.md` name the source.
  `tools/check-deps.py` reports which pinned dependencies have newer releases, and a workflow runs it every day; update a pin by hand, version and hash together (`docs/checks.md`, Dependencies).
  The workflows' actions are pinned to commits, with the version in a comment, and Dependabot updates them: pin any new `uses:` the same way.
- **The only real books in the repository are the ones in `corpus/`**, each kept byte for byte as it was downloaded, and each listed with its authors, its source, and its terms in `corpus/README.md`, and in `corpus/SHA256SUMS`.
  Add a book only with both entries, and only on one of two grounds.
  Either it is in the public domain and everyone who wrote, translated, or illustrated it died more than seventy years ago (the books from Project Gutenberg and Standard Ebooks), or the file itself states a license that allows unchanged copies to be redistributed, such as CC BY-SA (the IDPF samples).
  Read the terms in the file, not only on the site it came from, and check the fonts inside: a file that embeds a font that may not be redistributed stays out.
  No book from anyone's personal library goes into the repository, and no captures from a device either: a capture names the books on its owner's card.
- **clang-tidy findings are errors.**
  Two common ones: write a size as a literal (`32768`, not `32 * 1024`), and search for a character as a character (`find('.')`).
  A third: give an algorithm the whole range, not its two iterators (`std::ranges::fill(bytes, zero)`, not `std::fill(bytes.begin(), bytes.end(), zero)`).
  Where the code uses the result, a range algorithm returns its own type: `std::ranges::search(text, word).begin()`, `std::ranges::copy(name, out).out`.
  An include that its file does not use is a finding too, in a header as well (`tools/check-header-includes.py`, which `tools/check-tidy.sh` runs): remove it, or, where the file needs it although it names nothing from it (`<new>` for placement new), mark the line `// IWYU pragma: keep` with the reason.
  GoogleTest's `ASSERT_TRUE` hides from clang-tidy that an `optional` has a value, so `*x` after `ASSERT_TRUE(x.has_value())` is a finding.
  Compare with the optional itself (`EXPECT_EQ(cost, x)`), or end the test with `if (!x) { FAIL() << ...; }`, which clang-tidy can see.
  A cast to `void` does not discard a `std::expected`: clang-tidy reports the call all the same, so code that does not need the result reads `.has_value()`.
- **Errors that only one build reports.**
  The code is C++23, and not every compiler that builds it supports all of C++23 (Apple's clang, for one, lacks `std::views::enumerate`).
  A feature one compiler lacks fails only that compiler's build, so use a feature newer than C++20 only after CI has built it on all of them, and use nothing from C++26 (`docs/architecture.md`).
  ESP-IDF compiles the firmware as GNU C++26 regardless of what it is told, so anything C++26 removed fails only in the firmware build.
  The device's compiler defines `int32_t` as `long`, where both desktops define it as `int`: `std::max(x, 0)` with an `int32_t` compiles on the desktop and fails only in `tools/idf build`.
  Give `std::min`, `std::max`, and `std::clamp` an explicit type (`std::max<std::int32_t>(x, 0)`), and use the right `printf` formats for it.
  GCC parses `T x(std::span(v).first(n), y);` as a function declaration, and only the Linux check reports it: give the span an explicit type (`std::span<std::int16_t>(v)`).
  MSVC warns, and so fails, when `std::fill` or `std::fill_n` is given an `int` for bytes (`std::fill_n(bytes, n, 0xFF)`), and only CI's Windows job reports it: give the value an explicit type (a `constexpr std::uint8_t`).
  A test that generates input from a seeded random generator draws each number in its own statement, never two in one call's arguments, whose evaluation order is up to the compiler (the Linux check on an Apple-silicon Mac is arm64 and CI's Linux is x86-64, and they choose differently).
  `std::mt19937` returns an `unsigned long` on Linux and an `unsigned int` on macOS and Windows, so draw numbers through a helper that returns `std::size_t`.
