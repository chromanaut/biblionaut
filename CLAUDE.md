# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.
It covers the rules, the commands, and the common pitfalls.
Each piece's own document in `docs/` explains how that piece works.

## Overview

Biblionaut is EPUB reader firmware for small e-ink devices, written from scratch in C++23 with exceptions and RTTI disabled.
Each row of this table is one firmware:

| Device | `--board` | Chip | Switch that enables the panel | Document |
|---|---|---|---|---|
| Xteink X4 and X3 | `xteink` (the default) | ESP32-C3, no PSRAM | None needed | `docs/devices.md` |
| LilyGo T5 S3 Pro Lite | `t5` | ESP32-S3 | `-DBN_T5_PANEL=ON` | `docs/t5.md` |
| M5Stack PaperS3 | `papers3` | ESP32-S3 | `-DBN_PAPERS3_PANEL=ON` | `docs/papers3.md` |
| Metalio E-Ink 4 Plus | `metalio4plus` | ESP32-S31 | `-DBN_METALIO4PLUS_PANEL=ON` | `docs/metalio4plus.md` |
| Eegoread A4 and A4 Lite | `eegoreada4` | ESP32-S3 | None needed | `docs/eegoreada4.md` |
| Metalio E-Ink 4 | `metalio4` | ESP32-S3 | None needed | `docs/metalio4.md` |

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
It rejects a heading or a table cell that begins with "What", "Which", or "Where".
It requires `docs/README.md` and the table below to list every document.
It also limits the length of each document and of each comment in a header.
Shorten a file that is over its limit, and add it to `docs/size-exceptions` only if it must be longer.
`docs/checks.md` (Documents and header comments) gives the reasons.

Where to start:

| To work on | Read |
|---|---|
| The parts, their dependencies, and the loop | `docs/architecture.md` |
| Building, flashing, and how a firmware detects its device | `docs/building.md` |
| The devices Biblionaut runs on, their power, and their clocks | `docs/devices.md`, `docs/power.md`, `docs/battery-calibration.md`, `docs/wall-clock.md` |
| The T5, the PaperS3, the Metalio E-Ink 4 Plus, the Eegoread A4, and the Metalio E-Ink 4, separate boards | `docs/t5.md`, `docs/papers3.md`, `docs/metalio4plus.md`, `docs/eegoreada4.md`, `docs/metalio4.md` |
| The checks, CI, and the tools | `docs/checks.md`, `docs/tools.md`, `docs/fuzzing.md` |
| The limits on a card, a book, and a page | `docs/limits.md` |
| Storage, ZIP, decompression, XML, the package, the table of contents | `docs/storage.md`, `docs/zip.md`, `docs/inflater.md`, `docs/xml.md`, `docs/package.md`, `docs/toc.md` |
| Style sheets and the styles each element resolves to | `docs/css.md`, `docs/css-cascade.md`, `docs/css-families.md`, `docs/document-sheets.md`, `docs/element-styles.md`, `docs/document-blocks.md` |
| Importing a book, and the files on the card | `docs/book-importer.md`, `docs/chapter-import.md`, `docs/mark-composer.md`, `docs/text-caser.md`, `docs/memory-budgets.md`, `docs/bundle.md`, `docs/contents-index.md`, `docs/segment.md`, `docs/place-file.md`, `docs/settings.md` |
| Laying out text in lines and pages | `docs/hyphenation.md`, `docs/line-breaker.md`, `docs/paragraph-setter.md`, `docs/page-chooser.md`, `docs/chapter-pager.md`, `docs/text-choices.md`, `docs/face-setting.md`, `docs/line-placer.md`, `docs/pages.md` |
| Fonts | `docs/fonts.md`, `docs/render-check.md`, `docs/glyph-store.md` |
| Drawings and pictures | `docs/svg.md`, `docs/pictures.md`, `docs/picture-cache.md`, `docs/drawing-spool.md`, `docs/page-pictures.md` |
| The panel, the buttons, and the screens | `docs/panel-and-buttons.md`, `docs/screens.md`, `docs/about.md`, `docs/menus.md`, `docs/page-parts.md`, `docs/screen-text.md`, `docs/controls.md`, `docs/glyph-panel.md`, `docs/book-viewer.md`, `docs/drawing-viewer.md` |
| Presses, touches, the book's menu, and footnotes | `docs/screen-input.md`, `docs/book-menu.md`, `docs/menu-contents.md`, `docs/footnotes.md` |
| The reading session and its diagnostics | `docs/viewer-diagnostics.md`, `docs/displayed-page.md`, `docs/book-notes.md`, `docs/panel-recovery.md`, `docs/reading-progress.md`, `docs/reading-stats.md`, `docs/book-progress.md` |
| Reusing chapter page counts | `docs/pagination-key.md`, `docs/page-index.md`, `docs/contents-places.md` |
| The library, the book shelf, and imports | `docs/library-index.md`, `docs/title-reader.md`, `docs/library-cover.md`, `docs/book-shelf.md`, `docs/shelf-importer.md`, `docs/foreground-import.md`, `docs/import-ahead.md`, `docs/import-ahead-chooser.md`, `docs/import-memory.md` |
| Finding, preparing, and drawing pages in the book viewer | `docs/page-finder.md`, `docs/page-preparation.md`, `docs/section-pages.md`, `docs/page-chrome.md`, `docs/page-history.md`, `docs/page-route.md`, `docs/page-drawer.md`, `docs/viewer-sleep.md`, `docs/sleep-drawer.md` |
| The device checks and their desktop counterparts | `docs/building.md` (Firmwares that check one thing), `docs/book-walk.md`, `docs/book-check.md`, `docs/layout-check.md`, `docs/pages-check.md`, `docs/import-check.md` |
| Traces, metrics, the diagnostic stream, crash reports | `docs/diagnostics.md`, `docs/turn-timing.md`, `docs/viewer-work-timing.md`, `docs/trace-summary.md`, `docs/memory-transitions.md`, `docs/trace-memory.md`, `docs/slow-turns.md`, `docs/x4-responsiveness.md` |
| Scripted desktop reading workloads and their timing reports | `docs/desktop-workloads.md` |
| The tour, which pages through the books by itself | `docs/book-tour.md` |
| The real books that the tests read, their import and layout costs, and drawings of their pages | `docs/real-books.md`, `docs/costs.md`, `docs/drawn-pages.md` |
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
- **Name a thing with a noun, not a clause**, in headings, table labels, and comments: "The definitions of an SVG file", not "What an SVG file defines for later use", and "The entry's offset in the file", not "Where the entry begins in the file".
  A heading can begin with "How" if its section explains a process.
- **Tell the developer what to do**: "Remove a file from the list when you shorten it", not "A change that shortens a file removes it from the list".
- Use the standard term for a thing: "allocates" and "frees", not "takes" and "lets go"; "logs", not "says"; "returns", "fails", "rejects", "caches".
- Write full clauses rather than chains of participles: "a chapter that has not been imported yet", not "a chapter not imported yet".
- Keep sentences short.
- Use American spelling, and the Oxford comma: "the panel, the card, and the buttons".
- Use the project's terms: "drop cap", not "dropped capital"; "refused" for a chapter that the importer gives up on (`kRefused`); and "the reader" for a person, unless it could mean code such as the segment reader.

On the device's screen (notes, menus), write for someone who knows nothing about how the firmware works.
Do not use "import", "bundle", or "segment", and if that person can do something about a problem, say what.

## Commands

The host build needs CMake 3.25+, Ninja, and a C++23 compiler (`docs/building.md`, Host build).
CMake downloads the dependencies once per checkout, into `.downloads/`.

```
cmake --preset host                # once, and after changes to CMake files
cmake --build --preset host        # debug, ASan + UBSan, the standard library's checks, warnings are errors
ctest --preset host                # every unit and end-to-end test
```

On Windows, build the host presets with MSVC from the Native Tools Command Prompt for VS that matches the processor, x64 or ARM64.
Use WSL's Ubuntu 26.04, which `tools/setup-ubuntu.sh` sets up, for `tools/queued`, the heavy checks, and every tool that builds, flashes, or inspects a firmware, or that finds a device.
In WSL, work in a clone in Ubuntu's own file system, never in a Windows checkout through `/mnt/c` (`docs/building.md`, On Windows).

To run one test, run its test program directly, or name it to CTest:

```
./build/host/tests/epub_tests --gtest_filter='Package.*'
ctest --preset host -R e2e.BookCheck
```

- **Unit tests** are in `build/host/tests/`: `core_tests`, `draw_tests`, `epub_tests`, `layout_tests`, `hw_tests`, `panel_tests`, `port_tests`, `ui_tests`, `reader_tests`, `checks_tests`, `tools_tests`, `font_reader_tests`, and `thread_tests`.
  `thread_tests` holds the tests that start threads.
- **End-to-end tests** are named `e2e.*`, and most are Python scripts in `tests/e2e/`.
  CMake registers the scripts only if it finds Python 3 at configure time.
  In a script, report faults and run programs through `tests/e2e/support.py`, which hides your shell's `BN_*` variables from those programs.
  `tests/e2e/reference/` holds independent implementations, and the scripts compare the tools' results with theirs.
- **Fuzz targets** are `fuzz_*` in `build/host/tests/fuzz/`.
  The tests named `fuzz.*` run each target over the inputs kept for it in `tests/fuzz/inputs/`.

A test's name is not its file's name: `fuzz.Font` runs `fuzz_font`, and `e2e.PagesTool` runs `pages_tool.py`.
`ctest --preset host -N -R PATTERN` shows which tests a pattern selects.
If a pattern selects no test, a test preset fails, but `ctest --test-dir` passes unless you add `--no-tests=error`.

**Optimized build.**
`host-release` (`build/host-release`) is optimized and has no sanitizers.
Use it to time anything, and to run the tools over many files.
Run its tests too: a sanitizer changes some code, such as the heap inside a block, and the firmware has no sanitizer.

**Desktop window.**
The `window` preset builds the desktop application with a window that simulates a device's panel and buttons: `./build/window/app/desktop/biblionaut-desktop --window`.
`BN_DEVICE` selects the device, and `hw/desktop/device_profile.h` describes each device (`docs/panel-and-buttons.md`).
The window opens on the screen of whoever is at the computer.
To run without a screen, set `SDL_VIDEO_DRIVER=dummy`, and `SDL_VIDEO_DUMMY_SAVE_FRAMES=1` to save each frame as a BMP in the current folder.

**Real books.**
`tools/check-books.py FOLDER` runs the tools over every EPUB under a folder, and compares each result with Python's reading of the same book (`docs/real-books.md`).
Run it, with the `host-release` tools, over any larger collection of books that your change could affect.
By default, the script walks the pages of only the first few short chapters of each book.
Add `--walk-all` to walk every chapter.

Three tests compare the books in `corpus/` with a baseline.
If your change alters a count or the drawing of a page or a screen, update the baseline in the same change.
Explain or fix every difference that you did not intend.

| Test | Baseline | How to update the baseline |
|---|---|---|
| `e2e.Corpus`: content missing from the chapters, and content that the script did not compare | `corpus/NOT-COMPARED` | Edit the count's line |
| `e2e.CorpusCosts`: the cost of importing and paging (`docs/costs.md`) | `tests/corpus-costs.txt` | `tools/check-costs.py --rewrite` |
| `e2e.DrawnPages`: pages and screens as a device draws them (`docs/drawn-pages.md`) | `tests/drawn-pages/` | `tools/check-drawn-pages.py --rewrite` |

### The other checks

CI runs all of these (`.github/workflows/ci.yml`); run them all before you hand work over.

| Check | Command |
|---|---|
| Formatting | `tools/check-format.sh` (`--fix` rewrites) |
| Constructs the portable parts must not use | `tools/check-banned.py` |
| Hardware headers only in the parts that may include them | `python3 tools/check-hardware.py` |
| Documents and header comments (Documentation, above) | `tools/check-docs.py` |
| clang-tidy on the host build | `tools/check-tidy.sh` |
| Firmware build | `tools/idf build` |
| The patched FatFS and the card's driver | `tools/check-fatfs.py` (after a firmware build) |
| Nothing in the portable parts can throw | `tools/check-firmware-symbols.sh` (after a firmware build) |
| clang-tidy on the code the firmware compiles | `tools/check-firmware-tidy.py` (after a firmware build) |
| Firmware flash and RAM within `app/firmware/size-limits` | `tools/check-firmware-size.py` (after a firmware build) |
| The tests again, optimized and without sanitizers | `cmake --build --preset host-release && ctest --preset host-release` |
| The desktop application with its window | `cmake --preset window && cmake --build --preset window && ctest --preset window` |
| The tests that start threads, with ThreadSanitizer | `cmake --preset threads && cmake --build --preset threads && ctest --preset threads` |
| CI's Linux builds: GCC 15, with and without sanitizers | `tools/linux-check.sh` (needs Docker running; `--tests`, or arguments for `ctest`, runs their tests too) |

- Pass the build directory to the checks that read a firmware build, if it is not `app/firmware/build`.
- If your change needs more flash or RAM than `app/firmware/size-limits` allows, raise the limit there, as the size check's message explains.
- Run the Linux check's builds, not its tests: the builds catch what only GCC or libstdc++ rejects, and CI runs the tests.
  If Docker is not running, say that the check was not run.
- The format check and clang-tidy need the LLVM major version named in `tools/llvm-version`.
  Before you change that file, someone must install the new LLVM by hand on the project's own Mac, which runs CI's lint job for pull requests from this repository (`docs/checks.md`, CI's Macs).

When you change a workflow (`docs/checks.md`, How CI runs the checks):

- Add a new job of `ci.yml` to the `needs` of `CI passed`.
  A merge requires only that check, so nothing waits for a job that its `needs` leaves out.
- Give every job a limit (`timeout-minutes`), several times as long as the job takes.
- Pin every `uses:` to a commit, with the version in a comment, so that Dependabot can update both.

### Heavy checks take turns

`tools/linux-check.sh`, `tools/check-tidy.sh`, `tools/check-firmware-tidy.py`, and `tools/fuzz.py` each use every processor for minutes.
Each one waits for its turn in a queue that all checkouts on the machine share (`tools/queued`; `docs/checks.md`, The queue for heavy checks).
A wait can last far longer than the check itself, so start these checks in the background.
`tools/queued --list` shows what is running and what is waiting, and `--watch` keeps showing it.
Do not bypass the queue by typing the `cmake` or `docker` command that a script would have run.

- Give anything else equally heavy a turn in the same queue: `tools/queued COMMAND`.
- Declare how many processors a command uses if it uses only one or two, such as one test program (`tools/queued --cores 2 COMMAND`).
  Commands that declare their cores run side by side, and any other command takes the whole machine.
  Never declare fewer cores than the command uses.
- Give each check its own turn, not one turn for a script that runs several.
  If you plant faults in the code to try its tests, give each fault its own turn.
  A long turn blocks everything behind it.
- Give a command that finishes within half a minute a limit (`tools/queued --limit 30 COMMAND`).
  The command then skips the wait behind long turns.
  The queue kills a command that runs past its limit, so a limit also stops a test that a planted fault makes run forever.
- Flash a device and capture its output in one command, in the device's own queue: `tools/queued --name x4 sh -c '...'`.
- Use the background queue for work that is not urgent and that you are not timing (`tools/queued --background COMMAND`).
  That work delays nothing in the other queues, but it runs far more slowly, at the machine's lowest priority.
  `tools/fuzz.py` runs its targets in the background, unless you start it inside an ordinary turn (`tools/queued --cores 4 tools/fuzz.py ...`).

### Firmware builds in CI

CI builds each board's firmware with no build switch, and with the book viewer (`-DBN_BOOK_VIEWER=ON`) and the switch that enables the board's panel.
CI also builds the T5 and Metalio E-Ink 4 Plus book viewers with `-DBN_PICTURE_JOBS=ON -DBN_IMPORT_JOBS=ON`.
It builds no firmware with any other switch.
When you change code that another switch builds, build and test that switch locally.
To have CI build a switch as well, add an entry to the matrix of the firmware job.
Also add the build's limits to `app/firmware/size-limits`, or the job fails.

### Fuzzing

`ci.yml` runs the fuzz targets only over the inputs kept in the repository.
A separate workflow, `.github/workflows/fuzz.yml`, searches for new inputs that make a target fail.
It runs on main every night, and for each pull request that changes what a target is built from.
GitHub can merge a pull request before its fuzz run ends, so check that run before you merge.
`gh workflow run fuzz.yml -f seconds=3600 -f targets='svg png'` runs the named targets, and `gh run download` fetches an input that made a target fail.

`tools/fuzz.py` builds the targets with LLVM's fuzzing engine, both with AddressSanitizer and without, and runs each target for a minute.
Add `--time SECONDS` for longer runs, and name targets to run only those.
After you change anything that a target is built from, run the script on the affected targets, and report what it found.
`docs/fuzzing.md` lists the targets, most of which read a book's bytes or the fonts image.
The script keeps its inputs, failures, and logs in `.fuzz/`, which git ignores.

### Firmware

`tools/setup-idf.sh` installs the pinned ESP-IDF into `.esp/`; run it once.
`tools/idf` runs that ESP-IDF's `idf.py` on `app/firmware`, with the build options first: `tools/idf -DBN_BOOK_CHECK=ON build`.
`tools/idf --board t5 build` builds another board's firmware in its own directory, `app/firmware/build-t5`, with its own settings (`docs/building.md`, Other boards).

**Flashing overwrites the firmware on the device, the bootloader included: do not flash unless asked.**

- Flash a device by its name: `tools/idf --device x4 flash`.
  `tools/device-port` finds the port by the MAC address in `~/.config/biblionaut/devices`, and `tools/device-port --list` shows what is attached (`docs/building.md`, Selecting a device).
  While more than one device is attached, `tools/idf` refuses to flash, monitor, or erase without `--device` or `-p`.
- Reset or flash a device only while its firmware is idle, never during a refresh, a tour, or a check.
  The reset can leave the panel's high voltages on (`docs/building.md`, When to reset or flash).
- On the T5, the PaperS3, and the Metalio E-Ink 4 Plus, the firmware itself switches on the panel's high voltages.
  Unless the device's owner is watching, no firmware may drive one of these panels.
  The same rule forbids a firmware to wake the TPS65185, the power chip of the T5's and the E-Ink 4 Plus's panels, or to set GPIO46 high on the PaperS3.
- The X4 and the X3 run the same firmware, which detects its device at startup and drives that device's panel.
  Never run the X4's panel driver on an X3, or the X3's on an X4: their panel controllers take different commands.

**Settings.**
ESP-IDF writes a build's settings to `app/firmware/sdkconfig`, or to the build directory of another board, on the first build, and keeps them.
After you change `sdkconfig.defaults` or the pinned ESP-IDF, delete that file.
Until you do, the build stops and lists the settings that disagree (`tools/check-sdkconfig.py`).
Put a setting that only one build needs in a separate defaults file, never into `sdkconfig` through `menuconfig`.

**Timings.**
Record device timings only from a build at `-O2` (`app/firmware/sdkconfig.defaults`), not at ESP-IDF's default, `-Og`.
A difference of up to a fifth between two builds does not show a change's effect, because where the linker places code can move timings that much.
Measure a change's effect in one of three ways:

- multiply an exact count from the desktop by a rate measured on the device;
- measure a slope within one build, by giving the same code more work;
- build both versions into one firmware, and select one at run time.

When you report such a figure, name the method, and say whether you measured the figure on the device, measured it on the desktop, or calculated it.

## Architecture

### Parts and their dependencies

```
app/desktop, app/firmware  ->  app, checks, hw    (the entry points)
app/firmware, tools/font   ->  fonts
fonts                      ->  layout, draw, epub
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

Each part is a library with its own include directory (`<part>/include/<part>/`, sources in `<part>/src/`), so a part can include only the headers of the parts that it links, directly or through another part.
`cmake/BnParts.cmake` defines the portable parts once for the host build and the firmware.
`docs/architecture.md` describes each part, and the folders of `hw/` that each firmware links.

- Only `hw/` and `app/firmware` may include ESP-IDF or FreeRTOS headers.
- `app` and the parts below it reach the hardware only through the interfaces that `core` defines.
  `reader::App` receives them in a `Services` struct (`app/include/app/app.h`).
  The entry points pass the hardware layer's implementations (`app::DefaultServices()`), and tests pass the fakes in `tests/support/`.
- Put a new piece of the application in the lowest part that it can work in, which is `books` unless the piece needs `ui` or a setting.
  `ui` holds the building blocks of every screen, such as menus and controls, so nothing in it may depend on a particular screen, a book, or a setting.
  `settings` holds what the library and the book viewer both show or save.
- `app`, `library`, `reader`, `trials`, `settings`, and `books` share the namespace `bn::reader`.
- Never name a device check in `app`.
  An entry point gives `app` the checks to run (`checks/setup.h`, namespace `bn::checks`), and `app` calls them only through `reader::DeviceCheck`.

### Rules for the portable parts

`core`, `epub`, `draw`, and `layout` target a device with a few hundred KB of RAM (`docs/architecture.md`, The rules of the portable parts):

- **No general heap allocation**: no `std::string`, `std::vector`, `std::function`, `std::shared_ptr`, or other standard type that allocates, no `new` or `malloc`, no iostreams, and no C stdio streams.
  Placement new into the caller's memory and `snprintf` into a caller's buffer are fine.
  `tools/check-banned.py` enforces this.
- **Nothing that can throw**, because a throw aborts.
  That rules out `string_view::substr`, `.at()`, and `.value()` on `std::optional` and `std::expected`, among others.
  Check for the value, then read it with `*` or `->`.
- **The caller provides the memory**: a span, an `Arena`, or a `RegionHeap` inside a block that the caller owns.
  If an object needs more memory than the caller provided, it reports that, and never allocates more.
- **Every failure is a return value**, usually a status enum with a `...Name()` function for diagnostics.
  Return a status and a value as `std::expected`.
  Use a reference parameter for the value only if the function also reads it, if later steps fill it in, or if a step's ordinary results include statuses such as `kMore`.
- **Never trust input from a book or a card**: any sequence of bytes must end in a status.

The other parts, the tools, and the tests may use the heap and the allocating standard types where that is simpler.
The function that sets up a check or a viewer (`checks/setup.h`, `app/viewers.h`) allocates the check or the viewer as one block of the heap.
A `static_assert` in `app/firmware/main/app_main.cpp` limits that block to 128 KiB.
A check or a viewer that needs more memory allocates it separately (`docs/checks.md`, The largest block the heap can allocate).

### How a book is read

The code streams a book through a chain of small buffers, and never holds a whole file in memory (`docs/architecture.md`, How a book is read).

- Keep at most eight files open, the limit of `core::Storage`.
- Open a book twice, with one `BlockFile` for the ZIP directory and one for the entry being read.
  With a shared `BlockFile`, every switch between the directory and the entry would read the card again.
- `ZipArchive::Find` starts where its last search ended, so a name that code requests out of order, or that does not exist, can cost a read of the whole directory.
  To find many entries, walk the directory once with `Next`, as `Package::FindFiles` does.
  Open a spine document from the position that the package stores for it (`SpineItem::record`), not by its name.
- Never call `Find` from code that works in steps.
  Use `ZipArchive::FindStep`, or `BookFiles::BeginOpen` and `StepOpen`, which examine a bounded part of the directory in each call.

The importer writes each book into a single file on the card, a bundle (`docs/bundle.md`), so that a power loss costs at most the chapter that the importer is adding.
A bundle has two slots of chapter records, and each commit of a chapter writes the older slot.
Any change to the bundle must keep these rules:

- Nothing committed shares a 512-byte sector with anything written later.
- The card stores a chapter's whole segment before a slot records the segment.
- The card stores a new slot before the next commit writes over the other slot.
- Each step does at most a stated amount of card I/O:
  - A step of the bundle reads at most one page and writes at most one.
  - A segment-writer call that is not a step writes at most two pages.
  - An importer step writes at most `ChapterImporter::kMostPagesPerStep` pages.

Raise the version when you change what the firmware stores:

| If you change | Raise | Cost to a reader |
|---|---|---|
| The bytes of a bundle or a segment | `kBundleFormat` | The viewer imports every book again, if its EPUB is on the card |
| The importer's output, in the same format | `kImportTextRules` if text can move, otherwise `kImportVersion` (`docs/chapter-import.md`, The versions) | The same |
| The place file (`docs/place-file.md`) | `kPlaceFormat` | The reader loses every saved place |
| The settings file (`docs/settings.md`) | `kSettingsFormat` | The reader loses the settings |
| The library's index (`docs/library-index.md`) | `kLibraryFormat` | The library reads the titles again, and shows each book as new until the reader opens it |
| How the code draws glyphs from font files | `kGlyphRules` (`fonts/glyph_rules.h`) | The viewer draws the stored glyphs again |

### One loop, in slices

The application is a single loop that calls `App::Tick()`.
The code does long-running work a slice at a time, so that the panel and the buttons keep working around it (`docs/architecture.md`, One loop, in slices).

- State a bound on the work of each call that no input can exceed, such as `LineBreaker::MostWorkFor()` or `ChapterImporter::kMostTagsPerStep`, and enforce it with a test.
  If a piece calls other bounded pieces, state how many times it calls them.
- If no turn runs for five seconds on a device, a watchdog stops the firmware with a crash report.

Some work runs outside the loop, such as the timer that reads the buttons, the interrupt on the panel's BUSY line, and the job worker on a second core.
Review code shared between tasks, or with an interrupt, against these rules (`docs/architecture.md`, Sharing work between tasks):

- Share data only through a FreeRTOS queue or semaphore, a lock, or a `std::atomic` with the memory ordering it needs, never `volatile`.
- A critical section uses `portENTER_CRITICAL` on a `portMUX_TYPE`; never mask interrupts or suspend the scheduler.
- Never rely on a single core, or on task priorities, to keep two pieces of code apart: on a dual-core chip they run at the same time.
- Only one task at a time may use a portable object.
  If two tasks need the same object, its owner provides the lock, and documents it in its header.
- Hand work from one task to another through `core::Handoff` (`core/handoff.h`), and the end of a panel's BUSY period through `hw::BusyWatch` (`hw/busy_watch.h`).
- Give any new way for two tasks to share something its own test in `thread_tests`, so that ThreadSanitizer checks it (`docs/checks.md`, Two tasks at once).

### Diagnostics

Trace spans, metrics, and log lines leave the device as one framed diagnostic stream on the serial port, and `bn-trace` decodes it (`docs/diagnostics.md`).

- Each part lists its span IDs once, in `<part>/trace_ids.h`.
  An ID's index is part of the trace format: add new IDs at the end, and never reuse or renumber one.
- Counters and gauges (`core/metrics.h`) are globals that register themselves.
- A log line carries at most `core::kMaxTextLength` bytes.

### Device checks and their desktop counterparts

By default a firmware shows a test pattern.
A build switch makes it show a viewer instead, such as the book viewer (`-DBN_BOOK_VIEWER=ON`), or test one thing on real hardware, such as reading books (`-DBN_BOOK_CHECK=ON`).
`docs/building.md` (Firmwares that check one thing) lists the switches.

- Never combine two of the book, storage, layout, pages, and import checks.
- The power check (`-DBN_POWER_CHECK=awake`, `light`, or `clock`) combines with any of them.
  Build each kind in its own directory: `tools/idf -B "$PWD/build/fw-power-light" -DSDKCONFIG="$PWD/build/fw-power-light/sdkconfig" -DBN_POWER_CHECK=light build`.
- If you let the chip sleep, keep the device awake while USB power is present and for a minute after each start, as the application and the power check do (`docs/power.md`).
  A computer cannot reach a sleeping firmware over USB.
- Flashing a firmware built with `-DBN_PARTITION_CHECK=ON` overwrites the fonts partition with a pattern.
  Flash the fonts image again afterward.

The desktop application runs most of these checks and viewers if you set an environment variable.
For a check, the variable has the name of the switch.
For a viewer, set `BN_DRAWINGS`, or set `BN_BOOK` or `BN_CONTROLS` to the path of a fonts image.
`BN_STORAGE` names a folder that acts as the card, and `BN_SERIAL_OUT` names the file in which the application saves the diagnostic stream.

A check reports what a desktop tool reports for the same input, so that you can compare the two.
The book check matches `bn-zip`, `bn-xml`, `bn-epub`, and `bn-css`; the layout check matches `bn-lines --figures`; the pages check matches `bn-pages figures`; and the import check matches `bn-bundle figures`.
When you add a figure to a check, make the matching tool print it too.

### Fonts

On a device, the book viewer draws text with the font files and the raster image in the fonts partition.
The desktop application and the controls viewer use another raster image (`docs/fonts.md`).

- `cmake --build --preset host-release --target fonts` builds two images of the partition.
  `builtin/fonts.bin` is for a device whose partition does not have this layout yet.
  After that, use `builtin/fonts-update.bin`, which keeps the glyphs that the device has stored.
- `tools/idf --device x4 -DBN_BOOK_VIEWER=ON -DBN_FONTS_IMAGE="$PWD/build/host-release/builtin/fonts.bin" fonts-flash` writes an image.
  Flashing the firmware leaves the partition unchanged.
- The target `raster-fonts` builds the desktop's image, `fonts/fonts.bnfn`.
  `-DBN_FONTS` and `-DBN_FONTS_MONO` select its typefaces.
- On the host, `-DBN_SHAPING_CHECK=ON` adds the tests of text shaping and of books' own fonts.
  Add `-DBN_COMPACT_BOOK_FONTS=ON` to apply the limits of a device without PSRAM.
- `docs/render-check.md` describes the firmwares that test glyph drawing on a device.
  One of them, `-DBN_LIVE_FONTS=ON`, is a book viewer that keeps its settings and places separate from those of the ordinary book viewer.
- The repository contains no fonts.
  The build downloads them, each pinned by commit and hash, and `THIRD_PARTY.md` lists what their licenses require of a firmware distributed with them.
  Keep a preset that names fonts from someone's own computer out of the repository.

## Conventions

- **Naming** (clang-tidy enforces it): namespaces `snake_case`; types and functions `PascalCase`; variables, parameters, and members `camelCase`, with a trailing `_` on private members; constants `kPascalCase`.
- **Convert an enum to a number only with `std::to_underlying`.**
  A `static_cast` would state the enum's underlying type, and silence the compiler if that were ever wrong.
  To get another integer type, brace-initialize it from the result (`std::uint32_t{std::to_underlying(kind)}`), so that the compiler rejects a narrowing.
  Use `static_cast` only to narrow a number on purpose.
- **Comments and documents** follow Writing (above).
- **Name tests as sentences about behavior** (`TEST(Package, FindsTheCoverTheWayTheBookNamesIt)`).
- **In an end-to-end test, compare a tool with an implementation that shares none of its code**, such as Python's `zipfile` or ElementTree, on books that the test generates.
- **Never count turns of the loop in an end-to-end test of the desktop application**, because the loop runs far fewer turns per second on a CI machine than on a developer's.
  Write the test against the clock, and give a run more time if it has not finished.
- **Write only files that no other test writes**, in the test's own directory or under its own names, because tests run in parallel.
- **Everything that reads bytes chosen by whoever made a book has a fuzz target** in `tests/fuzz/`, and every new reader comes with one (`docs/fuzzing.md`):
  - Add the target, a module of the same name in `tests/fuzz/seeds/` that generates its seeds, an entry in `docs/fuzzing.md`, and a line at the end of `tests/fuzz/targets.txt`.
    The fuzz workflow finds a target's saved inputs by the target's position in that list, so a line higher up would separate every later target from its inputs.
  - Make the target check that the code does what its header promises, and that each call stays within its stated bound, not only that nothing crashes.
  - Shrink an input that finds a fault (`tools/fuzz.py --shrink`), and after you fix the fault, keep the input as `tests/fuzz/inputs/<target>/found-<what it found>`.
  - Run `tests/fuzz/make_seeds.py` after you change a format or what a target reads, and commit what it writes.
  - Cap the work that a target does per input, so that its slowest input takes about 20 ms in the fuzzing build.
    A slower input can reach libFuzzer's time limit when `tools/fuzz.py` runs the target in the background.
    Before you treat a reported timeout as a hang, time the input at normal priority (`fuzz_<target> -runs=1 FILE`).
- **Skip every file and folder on the card whose name begins with a dot**, because a Mac writes a `._` file beside each file that it copies to a card.
- **Show real output of the tools in the documents**, trimmed to one line of each kind (`...` marks omitted lines).
  Capture it again only when its format changes, and do not quote its figures in the text.
  Replace a name that would identify a real book with a made-up one, and change nothing else.
  Never show a run of `tools/fuzz.py`, because its figures differ on every run.
- **Measure sizes with the firmware compiler**, because the desktop is 64-bit and the device is 32-bit.
  After `tools/idf reconfigure`, `tools/measure-size.py layout::ChapterPager` prints the size of a class, and `tools/measure-size.py layout/src/chapter_pager.cpp` prints the size of a file's code.
- **Never copy third-party code into the repository.**
  - Download each dependency at configure time through `cmake/BnDownload.cmake`, pinned by hash (see `third_party/expat/`).
  - Before you merge a dependency, give it an entry in `THIRD_PARTY.md`, and check its license against its own license file.
  - If its code or tables ship in a firmware, also add it to the table in `tools/firmware-notices.py`, and add a row that names its license texts to `settings/src/about.cpp`.
    Then run `tools/firmware-notices.py --shown BUILD` on a firmware build, read what it changed in `third_party/licenses/about`, and commit it (`docs/building.md`, The notices).
  - Name the source of a method or a set of values that comes from elsewhere, in a comment and in `THIRD_PARTY.md`.
  - Update a pin by hand, version and hash together (`docs/checks.md`, Dependencies).
- **Keep real books only in `corpus/`**, and never change a byte of a downloaded file.
  Add a book only on one of these grounds:
  - The book is in the public domain, and everyone who wrote, translated, or illustrated it died more than seventy years ago.
  - The file itself states a license that allows anyone to redistribute unchanged copies, such as CC BY-SA.

  Read the terms in the file, not only on the site it came from, and reject a file that embeds a font that may not be redistributed.
  List the book with its authors, its source, and its terms in `corpus/README.md`, and in `corpus/SHA256SUMS`.
  Never add a book from anyone's personal library, or a capture from a device, which names the books on its owner's card.
- **clang-tidy findings are errors.**
  These are common:
  - Write a size as a literal (`32768`, not `32 * 1024`), and search for a character as a character (`find('.')`).
  - Give an algorithm the whole range, not its two iterators (`std::ranges::fill(bytes, zero)`).
    A range algorithm returns its own type: `std::ranges::search(text, word).begin()`, `std::ranges::copy(name, out).out`.
  - Remove an include that its file does not use, in a header as well.
    If the file needs the include although it names nothing from it (`<new>` for placement new), mark the line `// IWYU pragma: keep` with the reason.
  - After `ASSERT_TRUE(x.has_value())`, `*x` is a finding, because GoogleTest's macro hides the check.
    Compare with the optional itself (`EXPECT_EQ(cost, x)`), or end the test with `if (!x) { FAIL() << ...; }`.
  - To ignore a `std::expected`, read its `.has_value()`, because clang-tidy also reports a result that you cast to `void`.
  - Keep a `NOLINTNEXTLINE` comment on one line, directly above the code.
    It applies only to the next line, even if that line continues the comment.
- **Some errors appear in only one build**:
  - Use a feature newer than C++20 only after CI has built it on every compiler, and use nothing from C++26 (`docs/architecture.md`, The rules of the portable parts).
    ESP-IDF compiles the firmware as GNU C++26, so a feature that C++26 removed fails only in the firmware build.
  - The device's compiler defines `int32_t` as `long`, and the desktops define it as `int`, so `std::max(x, 0)` fails only in `tools/idf build`.
    Give `std::min`, `std::max`, and `std::clamp` an explicit type (`std::max<std::int32_t>(x, 0)`), and use the right `printf` formats.
  - GCC parses `T x(std::span(v).first(n), y);` as a function declaration, and only the Linux check reports it.
    Give the span an explicit type (`std::span<std::int16_t>(v)`).
  - MSVC rejects an `int` for bytes in `std::fill` and `std::fill_n` (`std::fill_n(bytes, n, 0xFF)`).
    Give the value an explicit type (a `constexpr std::uint8_t`).
  - In a test that generates input from a seeded random generator, draw each number in its own statement.
    Compilers evaluate the arguments of a call in different orders.
    Draw through a helper that returns `std::size_t`, because the result type of `std::mt19937` differs between systems.
