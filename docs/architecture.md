# Architecture

The desktop application and the firmware use the same code to import, lay out, and display books.
Only the hardware layer and the entry points differ.

- To follow an EPUB from the card to the screen, read [How a book is read](#how-a-book-is-read).
- Before you change the code, read [which parts may use which](#the-parts) and [the rules of the portable parts](#the-rules-of-the-portable-parts).
- Before you add long-running work, or work on a second task, read [One loop, in slices](#one-loop-in-slices).

## Source tree

| Directory | Responsibility |
|---|---|
| [`app/`](../app/) | The application, which shows the library, a book, or a check; the desktop and ESP-IDF entry points, and build options |
| [`library/`](../library/) | The list of books and its covers, and the Settings and Stats tabs |
| [`reader/`](../reader/) | The book viewer: page turns, the book's menu, and drawing pages |
| [`trials/`](../trials/) | The test pattern, and the viewers of drawings and controls |
| [`settings/`](../settings/) | Saved settings, the device's menu, About, and the rows of reading statistics |
| [`books/`](../books/) | The book shelf, importing, finding pages, saved places, pictures, and reading statistics, without a screen |
| [`ui/`](../ui/) | The pieces of every screen: the glyph panel, the parts of a page, menus, controls, and the queue of presses |
| [`epub/`](../epub/) | ZIP, XML, metadata, CSS, chapter import, and the bundle format |
| [`fonts/`](../fonts/) | Reading fonts, text shaping, glyph measurement, rasterization, and caches |
| [`layout/`](../layout/) | Hyphenation, line breaks, pagination, and glyph positions |
| [`draw/`](../draw/) | Fonts, glyphs, SVG, and raster images |
| [`core/`](../core/) | Storage and display interfaces, memory management, decompression, metrics, and traces |
| [`hw/`](../hw/) | Desktop simulation, shared ESP32 drivers, panels, and board-specific hardware |
| [`checks/`](../checks/) | Device tests for storage, books, import, layout, pages, and power |
| [`tools/`](../tools/) | [Command-line tools and scripts](tools.md) for builds, inspection, and checks |
| [`tests/`](../tests/) | Unit tests, end-to-end tests, fuzz targets, and regression baselines |
| [`corpus/`](../corpus/) | Test EPUBs and their [sources and licenses](../corpus/README.md) |
| [`cmake/`](../cmake/) | Shared build rules, compiler options, versions, and downloads |
| [`third_party/`](../third_party/) | Build configuration for [external dependencies](../THIRD_PARTY.md), and the license texts that the downloads do not contain |
| [`docs/`](../docs/) | [Guides and reference documentation](README.md) |

## The parts

Each part is a library with its own include directory (`<part>/include/<part>/`, with its sources in `<part>/src/`).
A part can include only the headers of the parts that it links, and of the parts that those parts pass on.
So the build enforces these dependencies:

```
app/desktop, app/firmware  ->  app, checks, hw    (the entry points)
app/firmware (book viewer), tools/font, bn_font_trials (in trials/)  ->  fonts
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

`cmake/BnParts.cmake` defines all of these parts except `fonts` and `hw` once, for both builds.
The root `CMakeLists.txt` is the host build, and `app/firmware` is an ESP-IDF project.

### The application

Six parts make up the application, and share the namespace `bn::reader`:

- **`books`** has the pieces that need no screen, such as the importer, the book shelf, the page finder, and the reading statistics.
- **`settings`** has what both the library and the book viewer show or save, such as the settings file and the device's menu.
- **`library`** has the list of books and its tabs.
- **`reader`** has the book viewer and its menu.
- **`trials`** has the test pattern, and the viewers of drawings and controls.
- **`app`** has `App`, which runs a screen or the device checks, and `ScreenSwitcher`, which shows the library or the book ([Screens](screens.md)).

Put a new piece in the lowest of these parts that it can work in: in `books`, unless it needs `ui` or a setting.
One test program, `reader_tests`, tests all six.

`ui` has the pieces that every screen uses, such as the [glyph panel](glyph-panel.md), [screen text](screen-text.md), the [parts of a page](page-parts.md), [menus](menus.md), [controls](controls.md), and [screen input](screen-input.md).
`ui` does not depend on any screen, book, or setting, so put a piece that needs one of these in a part above `ui`.

`checks` has the device checks, and uses `app`.
`App` runs a check only through `reader::DeviceCheck`, and an entry point adds the checks that a build switch or the environment requests (`checks/setup.h`).
So a firmware contains neither the code nor the metrics of a check whose switch is off.

`fonts` is separate because it needs FreeType, which the firmware and the host tools build differently.
`layout` declares the interfaces that `fonts` implements.

### Core

`core` declares the interfaces through which the other parts reach the outside world, such as `Clock`, `Storage`, `Display`, `Input`, and `Power`.
`reader::App` receives their implementations in a `Services` struct (`app/app.h`).
An entry point passes the implementations of the hardware layer that it links (`app/default_services.h`), and the tests pass fakes (`tests/support/`).

`core` also has small helpers.
Use them instead of writing the same code again:

| Header | Helps with |
|---|---|
| `core/utf8.h` | Reading, writing, and cutting UTF-8, and checking code points |
| `core/text.h` | ASCII character classes, case, hexadecimal digits, and white space; splitting and hashing text; text as bytes |
| `core/text_search.h` | Searching text in time proportional to its length, for any input |
| `core/number_text.h`, `core/log_line.h` | Writing numbers, and building a line of the log |
| `core/endian.h` | Little-endian and big-endian integers in buffers |
| `core/flags.h` | Flags in a small unsigned number |

### The hardware layer

Only `hw/` and `app/firmware` may include the headers of ESP-IDF or FreeRTOS.

| Directory | Code for |
|---|---|
| `hw/include/hw` | Every user of the hardware layer: the only headers of `hw` that the entry points may include |
| `hw/desktop` | The desktop's simulated device |
| `hw/panel` | Panels, on the desktop and on devices |
| `hw/esp32` | Every device, through ESP-IDF |
| `hw/parts` | Chips that more than one board has, such as panel controllers, gauges, and touch controllers |
| `hw/s3panel` | The panels that the processor drives: the T5's, the PaperS3's, and the Metalio E-Ink 4 Plus's |
| `hw/xteink`, `hw/x4`, `hw/x3` | The board of the X4 and the X3, and each of the two |
| `hw/t5`, `hw/papers3`, `hw/metalio4plus`, `hw/eegoreada4`, `hw/metalio4` | One board each |

The firmware's component `app/firmware/components/bn_hw` chooses the files for a board.
The X4 and the X3 share a firmware, which detects the device at startup ([Selecting a device](building.md#selecting-a-device)).
The [hardware include check](checks.md#hardware-includes) keeps the shared code from including a board's private headers.

Each port, and each device that the desktop simulates, has a `DeviceConfig` in `hw/devices.h`.
It has the device's name, its physical traits such as the panel's kind and density, its refresh policy, and the settings of its [responsiveness workload](x4-responsiveness.md).
Facts that only a running device knows, such as whether it can sleep, come from its port.

## The rules of the portable parts

The code is C++23, with exceptions and RTTI disabled.
C++23 is the newest standard that CMake can request from every compiler that builds the code.
The compilers still differ in two ways:

- **Not every compiler has all of C++23.**
  Apple's clang lacks `std::views::enumerate`, for example.
  Use a feature newer than C++20 only if every compiler in CI has it.
- **ESP-IDF compiles the firmware as GNU C++26**, whatever standard the build requests.
  So only the firmware build rejects code that uses something that C++26 removed.

The portable parts (`core`, `epub`, `draw`, and `layout`) must work on a device with a few hundred KB of RAM, and follow stricter rules.
The other parts, the tools, and the tests may use the general heap and the standard types that allocate.

- **Do not use the general heap.**
  This rules out `std::string`, `std::vector`, `std::function`, `std::shared_ptr`, every other standard type that allocates, `new`, `malloc`, iostreams, and C stdio streams.
  Placement new into the caller's memory and `snprintf` into the caller's buffer are fine.
  `tools/check-banned.py` enforces this ([Banned constructs](checks.md#banned-constructs)).
- **Do not call anything that can throw**, because a throw aborts.
  This rules out `string_view::substr`, `.at()`, and `optional::value()`, among others.
  `tools/check-firmware-symbols.sh` finds calls into exception support in the firmware's build of these parts.
  `.value()`, `std::visit`, and `std::get` on a `std::variant` abort without such a call, so `tools/check-banned.py` rejects them.
  Check for the value, and then read it with `*` or `->`.
- **Work in memory that the caller provides**: a span, an `Arena`, or a `RegionHeap` in a block that the caller owns, which is how expat gets its memory.
  If an object needs more memory, it reports that, and does not allocate more.
- **Return every failure**, usually as a status enum with a `...Name()` function for diagnostics.
  Never trust a book or a card: any sequence of bytes must end in a status.

A function that returns a status and a value should return `std::expected`, as `Storage::Open` and `PlaceFile::Read` do, so that a failure leaves no value to read.
Fill in a reference parameter instead in three cases:

- a step whose ordinary results include statuses such as `kMore` and `kEnd` (`ZipArchive::Next`, `SegmentReader::NextItem`);
- a function that also reads the parameter, or adds to it (`SegmentReader::ReadCharacters`);
- a function that begins work whose later steps fill in the parameter (`PageIndex::Load`).

## How a book is read

The code reads a book through a chain of small buffers, and never holds a whole file of the book in memory:

1. [Storage](storage.md) opens files on the card, at most `Storage::kMaxOpen` at once.
2. A `BlockFile` buffers one block of a file.
3. The [ZIP reader](zip.md) finds the entries of the EPUB, and the entry reader decompresses one entry through the [inflater](inflater.md)'s window of 32 KB.
4. The [XML parser](xml.md) or the [CSS reader](css.md) parses a small piece of the entry in each step, and reports what it finds to a handler, such as the [package reader](package.md).

The importer turns the book into a form from which the viewer can lay out pages quickly:

1. The [book importer](book-importer.md) creates a [bundle](bundle.md), one file on the card for each book.
2. The [chapter importer](chapter-import.md) applies the book's styles to a chapter, and writes it into the bundle as a [segment](segment.md) of text blocks.

The viewer can show a chapter as soon as its start is imported, so it does not have to wait for the rest of the book:

1. The [chapter pager](chapter-pager.md) reads blocks from the segment.
   The [paragraph setter](paragraph-setter.md) breaks each paragraph into lines, and the [page chooser](page-chooser.md) decides which lines fit on the page.
2. The [page drawer](page-drawer.md) places the glyphs of each line with the [line placer](line-placer.md), and adds the [pictures](page-pictures.md).
3. The [glyph panel](glyph-panel.md) draws the page in strips, when the [panel](panel-and-buttons.md) requests them.
4. While the reader looks at the page, the viewer [prepares the next one](page-preparation.md) and [imports chapters ahead](import-ahead.md).

## One loop, in slices

The application is one loop, which calls `App::Tick()` and then pauses for as long as `App::PauseUs()` returns.
The hardware layer ends the pause early when input arrives or the panel becomes idle.

Long work must not delay the panel or a press, so the code does it in steps (`XmlParser::Step()`, `Package::Step()`, `CssReader::Step()`).
Each step has a stated bound on its work that no input can exceed, and a test that checks the bound (`Inflater::MostInputFor()`, `LineBreaker::MostWorkFor()`, `CssCascade::MostWorkFor()`).
If a step calls other bounded functions, it calls each of them a stated number of times.

On a device, a watchdog monitors the loop.
If the loop completes no turn for five seconds, the watchdog stops the firmware with a [crash report](diagnostics.md#crash-reports).

### Time budgets

The viewer and the library choose their next work themselves, because only they know which memory they hold and what a press can interrupt.
Two pieces limit how long that work runs in a turn:

- **`WorkPolicy`** (`books/work_policy.h`) sets the budgets: `kForegroundUs` for work that the reader waits for, and the shorter `kBackgroundUs` for work ahead.
  Pass it the time at which the turn started, and the earlier deadline if another operation has lent part of its turn.
- **`core::RunSlice()`** (`core/work_slice.h`) calls a step again and again until the step returns something other than its "more" result, or the deadline has passed.
  It also stops after a maximum number of steps, in case the clock does not advance.

The screen builds a `core::Deadline` from its clock, the cutoff time, and the application's input queue.
Pass it by const reference to nested operations and release the reference before returning.
`Deadline::Reached()` checks only the clock.
`RunSlice()` also checks for input after the first step and then at most once per millisecond.
It leaves the queue intact.
The application handles the press in the next turn, after the step has left its state complete.

`RunSlice()` always runs the first step, and checks the deadline only between steps.
It cannot interrupt a slow read, so choose steps that are short enough for a press to wait for one.
If a step itself calls a long operation that can stop safely, pass it the same `Deadline`.

[Turn timing](turn-timing.md#slices-and-jobs) explains how to measure slices.

## Sharing work between tasks

Code outside the loop also runs on a device: the timer that reads the buttons, interrupt handlers, and, on some boards, a second core.
Follow these rules for everything that two of them share:

- Protect it with a FreeRTOS queue, semaphore, or mutex, or with a `std::atomic` and the memory order that it needs.
- Do not use `volatile`, which does not order accesses between cores.
- Use `portENTER_CRITICAL` on a `portMUX_TYPE` for a critical section.
  Masking interrupts, suspending the scheduler, and task priorities do not keep out code on another core.
- Use a portable object from one task at a time.
  If two tasks need the same object, its owner provides the lock, and the owner's header documents it.
- Add a test to `thread_tests` for each new way in which two tasks share something.

`core::Handoff` (`core/handoff.h`) passes a request and its buffers to a worker and back.
`Give()` makes the worker the owner of the buffers, and `Done()` returns them.
Neither side may touch them while the other owns them, and the class cannot check this.

Two kinds of work can run on another task while the loop continues: a refresh, and a job ([The job executor](#the-job-executor)).
Each kind has its own handoff, so a refresh never waits for a job:

| Device | Refresh driven by | Jobs run on |
| --- | --- | --- |
| T5, PaperS3, and Metalio E-Ink 4 Plus | A [refresh task](panel-and-buttons.md#panels-driven-by-the-processor) on core 1, which owns both images during the refresh | Core 1, at a lower priority than the refresh task |
| Eegoread A4 and A4 Lite, and Metalio E-Ink 4 | The panel's controller | Core 1 |
| X4 and X3 | The panel's controller | The loop only, because the chip has one core |
| Desktop | The simulator, in the loop | A second thread |

### The job executor

A `core::Job` (`core/job.h`) is a piece of work in short steps, and a `core::JobExecutor` runs one job at a time.
The book viewer uses jobs to [dither pictures](pictures.md#dithering-on-the-second-core) and to [parse chapters](book-importer.md#parsing-chapter-text-on-the-second-core) on the second core.
The build switches `-DBN_PICTURE_JOBS=ON` and `-DBN_IMPORT_JOBS=ON` enable the two uses, and the desktop application has environment variables of the same names, with the value 1.
Both uses share one executor (`hw::SystemJobs()`), which the application receives as `Services::jobs` and `Services::importJobs`.
Without an executor, the viewer does the same work in the loop.

- **Only the application's loop submits jobs and collects their results.**
  After `Submit()` succeeds, leave the job and its buffers alone until `Advance()` returns false or `Cancel()` returns.
  The executor accepts no other job until then, even if the worker has finished.
- **A job must never wait for the loop.**
  `Cancel()` waits for the step that is running, so a job that waits for the loop would stop both.
- **A wakeup does not show which job has ended**, because it can come from an earlier one.
  Only `Advance()` shows that a job is complete.
  If `WakesLoop()` returns true, the loop can pause until the worker wakes it.
  Otherwise, the loop has to call `Advance()` again in a later turn.

Use `core::JobRun` (`core/job_run.h`) for a job that can also run without a worker.
If another client has the executor, each call to `Advance()` runs one step in the loop instead.
Declare the `JobRun` after the job and its buffers, so that its destructor cancels the job before they are destroyed.
Call `Advance(false)` while you can still do other work, such as filling another buffer.
Once you need the result, call `Advance()`, and return to the loop if it returns true.

The executors are `core::JobWorker` (`core/job_worker.h`), which both the device's task (`hw/esp32/job_worker.cpp`) and the desktop's thread (`hw/desktop/job_worker.cpp`) use, and `core::CooperativeJobs` (`core/cooperative_jobs.h`), which runs one step in each call to `Advance()`.

For the loop's own work, see [Time budgets](#time-budgets).

### Panel interrupts and other shared state

On the boards whose panel has a controller, the controller's BUSY line shows when a refresh or another operation ends.
An interrupt handler sees the end and wakes the loop, so the loop does not have to wait for the end of its pause.
The driver can stop waiting at the same moment, for example because the operation took too long.
`hw::BusyWatch` (`hw/busy_watch.h`) makes sure that only one of the two handles the end.
All of these drivers share one handler, in their SPI link (`hw/parts/spi_panel_link.h`).

If device code needs a mutex, use `hw::Mutex`, and hold it for a scope with `hw::MutexLock` (`hw/esp32/mutex.h`).
The tasks also share the following state:

| Shared | Between | Protected by |
|---|---|---|
| The ring of trace records (`core/trace.h`) | Every task, and interrupt handlers | `core::TraceSync`, an ESP-IDF spinlock on a device |
| The numbers that identify tasks in trace records (`hw/task_numbers.h`) | Every task | An atomic count; a task takes the lock only to add itself |
| Counters and gauges (`core/metrics.h`) | Every task | Atomics |
| The analog converter of the X4 and the X3 (`hw/xteink/adc.h`) | The timer that reads the buttons, and the loop, which reads the X4's battery | A mutex, for one reading at a time |
| The touch gate, which is open while the input reports touches (`hw/touch_gate.h`) | The task that reads the touch panel, and the loop | An atomic |
| The state of the press of Power that starts the device (`hw/power_on_hold.h`) | The timer that reads the buttons, and the loop | An atomic |
| The front light's level (`hw/light_level.h` on the T5 and the E-Ink 4 Plus) | Any task that sets the light | A mutex |
| The setting for a buzz at each touch (`hw/motor_pulse.h`) | The timer that reads the input, and the loop | An atomic; only the timer starts and times a buzz |
| The I/O expander of the two Metalio boards (`hw/parts/tca9555.h`) | The timer that reads the input, and the tasks that power the panel or put the device to sleep | A mutex, from the read of a port to its write |

[The E-Ink 4 Plus](metalio4plus.md#power) and [the E-Ink 4](metalio4.md#the-vibration-motor) explain how the two boards stop their motor and timers before a sleep.

### Testing shared state

`thread_tests` runs these classes on two or more threads, thousands of times, except the drivers of the analog converter and the I/O expander.
The `threads` preset builds it with ThreadSanitizer, which reports data races ([Two tasks at once](checks.md#two-tasks-at-once)).

## Naming

| Names | Style |
|---|---|
| Namespaces | `snake_case` |
| Types and functions | `PascalCase` |
| Variables, parameters, and members | `camelCase`, with a trailing underscore on private members |
| Constants | `kPascalCase` |

clang-tidy enforces these styles.
