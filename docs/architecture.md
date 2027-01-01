# Architecture

The desktop simulator and the firmware use the same code to import, lay out, and display books.
Start with [how a book is read](#how-a-book-is-read) to follow an EPUB from the card to the screen.
For changes to the code, check the [library dependencies](#the-parts) and [memory rules](#the-rules-of-the-portable-parts).

## Source tree

| Directory | Responsibility |
|---|---|
| [`app/`](../app/) | The application, which shows the library, a book, or a check; the desktop and ESP-IDF entry points, and build options |
| [`library/`](../library/) | The list of books and its covers, and the Settings and Stats tabs |
| [`reader/`](../reader/) | The book viewer: page turns, the book's menu, and drawing pages |
| [`trials/`](../trials/) | The test pattern, and the viewers of drawings and controls |
| [`settings/`](../settings/) | Saved settings, the device's menu, About, and the rows of reading statistics |
| [`books/`](../books/) | The book shelf, importing, finding pages, saved places, pictures, and reading statistics, without a screen |
| [`ui/`](../ui/) | What every screen is made with: the glyph panel, the parts of a page, menus, controls, and the queue of presses |
| [`epub/`](../epub/) | ZIP, XML, metadata, CSS, chapter import, and the bundle format |
| [`fonts/`](../fonts/) | Reading fonts, text shaping, glyph measurement, rasterization and caches |
| [`layout/`](../layout/) | Hyphenation, line breaks, pagination, and glyph positions |
| [`draw/`](../draw/) | Fonts, glyphs, SVG, and raster images |
| [`core/`](../core/) | Storage and display interfaces, memory management, decompression, metrics, and traces |
| [`hw/`](../hw/) | Desktop simulation, shared ESP32 drivers, panels, and board-specific hardware |
| [`checks/`](../checks/) | Device tests for storage, books, import, layout, pages, and power |
| [`tools/`](../tools/) | [Command-line tools and scripts](tools.md) for builds, inspection, and checks |
| [`tests/`](../tests/) | Unit tests, end-to-end tests, fuzz targets, and regression baselines |
| [`corpus/`](../corpus/) | Test EPUBs and their [sources and licenses](../corpus/README.md) |
| [`cmake/`](../cmake/) | Shared build rules, compiler options, versions, and downloads |
| [`third_party/`](../third_party/) | Build configuration for [external dependencies](../THIRD_PARTY.md), and the license texts that no download brings |
| [`docs/`](../docs/) | [Guides and reference documentation](README.md) |

## The parts

Each part is a library with its own include directory (`<part>/include/<part>/`, with its sources in `<part>/src/`), so a part can see only the parts it links against, and what those pass on.
The build enforces these rules:

```
app/desktop, app/firmware  ->  app, checks, hw    (the entry points)
app/firmware (book viewer), tools/font  ->  fonts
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

The firmware and host tools build `bn_fonts` from [the same source list](../fonts/CMakeLists.txt) with their own FreeType library.
The layout engine calls the interfaces in `layout/`.
The firmware supplies the implementations from `fonts/` and owns the worker, flash mappings and workspace.
The host tools build font packs and run comparisons.
The host tests and the scripted glyph trial share the size comparisons in `bn_font_trials`.
Only that target in `trials/` links `bn_fonts`.
The ordinary reader has no include path into `tools/`.

Only code under `hw/` and `app/firmware` may include ESP-IDF or FreeRTOS headers.

`cmake/BnParts.cmake` defines the portable parts once, for both builds:

- The host build: the root `CMakeLists.txt`, with `hw/desktop` and `hw/panel`.
- The firmware: `app/firmware`, an ESP-IDF project.
  It adds `hw/esp32`, `hw/panel`, and the board's own code through its component `app/firmware/components/bn_hw`: `hw/xteink`, `hw/x4`, and `hw/x3` for the X4 and the X3, `hw/t5` for the T5, `hw/papers3` for the PaperS3, `hw/metalio4plus` for the Metalio E-Ink 4 Plus, `hw/eegoreada4` for the Eegoread A4 and A4 Lite, or `hw/metalio4` for the Metalio E-Ink 4.
  The T5, the PaperS3, and the Metalio E-Ink 4 Plus share the code that drives their panels (`hw/s3panel`).
  Those three and the Eegoread A4 share the bus of a card that has one to itself (`hw/esp32/card_bus.h`), and their I2C bus and the common lines of their startup reports (`hw/esp32/bring_up.h`).
  The drivers of parts that more than one board has are in `hw/parts`, and a firmware includes a driver only if its board reads the part: the BQ27220 battery gauge, the GT911 touch controller, the TCA9555 expander, the TPS65185 that makes the panel's voltages on the T5 and the Metalio E-Ink 4 Plus, the SSD1677 panel controller of the X4 and the Metalio E-Ink 4, the UC82xx panel controllers of the X3 and the Eegoread A4, and the touch controllers of the two Metalio boards, which report alike (`hw/parts/point_touch.h`).
  The two panel controllers' drivers send over one SPI link, which also watches BUSY (`hw/parts/spi_panel_link.h`).
  The X4, the Eegoread A4, and the Metalio E-Ink 4, which sleep by switching off, share the wait that keeps the chip awake instead while USB power is present (`hw/esp32/usb_wait.h`), and the check that Power was held to start the device (`hw/esp32/start_press.h`).

Each hardware port and desktop profile selects a configuration from `hw/devices.h`.
It holds the name that the menu shows for the device, and pairs the physical traits in `hw/device_traits.h` (panel kind, density, button row, and power controls) with separate refresh defaults and settings for the responsiveness workload.
The X3 and X4 share those traits and use different defaults.
The common power implementation reads the selected controls, while each port decides at run time whether it can sleep or switch off.
The reader gets the settings it uses through its services and the interfaces in `core`.
It gets a light, a motor, or a clock only when the hardware port provides one.
The [responsiveness workload](x4-responsiveness.md) gets a profile name for its report and the experiments the port supports.

The entry points use only headers in `hw/include/hw`, including `hw/desktop.h` for the simulator.
Shared drivers cannot include a board's private headers.
The Xteink selector can use the X3 and X4 ports, and each port can use their shared Xteink code.
The [hardware include check](checks.md#hardware-includes) enforces these boundaries.

On boards that keep their I2C bus, `I2cBoard` (`hw/esp32/i2c_board.h`) caches the result of the first probe, including failure.
Each probe checks the parts on that board and sets up the pins in the order the hardware requires.
Drivers can use the bus only after the probe succeeds.
If it fails, the drivers leave the other pins alone and the port disables refresh trials.
The Xteink firmware releases the probe pins because the X4 uses them to read its battery and USB supply.

One firmware runs on both the X4 and the X3; it detects which of the two it is running on and drives that device's panel.
The drawing code sends images to the panel one strip at a time (`core/display.h`), and `hw/panel` writes them into the planes of the panel's controller ([The panel and the buttons](panel-and-buttons.md)).

`core` holds the interfaces through which everything else reaches the outside world: the clock, storage, the display, the buttons, power, the front light, the vibration motor, the clock that keeps the date, a source and a sink of bytes, bytes that are read at any offset, bytes that a caller reads in place, the store that keeps a crash report, and how much memory the system has left.
`reader::App` receives them all in one `Services` struct.
The entry points link both the application and a hardware layer, and pass the application that layer's implementations (`app::DefaultServices()`, `app/include/app/default_services.h`); the tests pass their own (`tests/support/`).
The X4 runtime font trial supplies a memory map of the tables it measured at startup in place of the installed fonts image.
The application and the parts below it link no hardware layer, so their code reaches the hardware only through the interfaces the application was given.
The device checks are a part of their own (`checks/`), which uses `app`: the application runs a check only through `reader::DeviceCheck`, and an entry point gives it the checks that a build switch or the environment requests (`checks/setup.h`).
So the application names no check.
Each check's source file defines the function that sets the check up, so a firmware built without a check's switch contains none of that check's code, nor its metrics.
The screens are made with the interface's own part, `ui`: the panel that a page is drawn on ([The glyph panel](glyph-panel.md)), the text of a screen ([The text of a screen](screen-text.md)), the parts of a page ([The parts of a page](page-parts.md)), menus ([Actions and menus](menus.md)), controls ([Controls](controls.md)), and the presses that wait for the panel ([Screen input](screen-input.md)).
It knows no screen, no book, and no setting, and it links none of the parts that do, so the build rejects a part of a page that depends on one of them.

Six parts make up the application, and share the namespace `bn::reader`:

- `books` holds the pieces that need no screen, such as the importer, the book shelf, the library's index, the search for a page, a page's pictures, and the reading statistics.
  It does not link `ui`, so a file of it that includes one of `ui`'s headers, or a screen's, does not compile.
- `settings` holds what the library and the book viewer both show or save, such as the settings file, the device's menu, and the rows of reading statistics.
- `library` holds the list of books and the tabs beside it, `reader` the book viewer and its menu, and `trials` the test pattern and the viewers of drawings and controls.
  None of the three links another, so an include from one to another does not compile.
- `app` holds `App`, which runs the screen or the check that it is given, and `ScreenSwitcher`, which shows the library or the book ([Screens](screens.md)).

A new piece belongs in the lowest of these parts that it can work in.
Their tests are one program, `reader_tests`.

`core` also holds the small helpers that the other parts share, so that each is written once:

- UTF-8 that is read a character at a time, cut between two characters, and written, and which code points text can hold (`core/utf8.h`);
- ASCII's classes of characters, its case, its hexadecimal digits, and its white space, the parts of a text, a hash of a text, and text seen as bytes (`core/text.h`);
- a search for one text in another, whose time stays proportional to their length for any input (`core/text_search.h`);
- numbers written as decimal or hexadecimal digits (`core/number_text.h`), and a line of log text built piece by piece (`core/log_line.h`);
- little-endian and big-endian integers in buffers (`core/endian.h`);
- flags kept in a small unsigned number (`core/flags.h`).

## The rules of the portable parts

The code is C++23 with exceptions and RTTI disabled, so anything that throws aborts instead.
C++23 is the newest standard that CMake can request from every compiler that builds the code (`cmake/BnOptions.cmake`).
CMake has no C++26 mode for MSVC, nor for GCC before 14, such as Ubuntu 24.04's own GCC, which builds the firmware's host tools.
ESP-IDF compiles every C++ file for a chip as GNU C++26, whatever standard the build requests (its `tools/cmake/build.cmake`).
So only the firmware build rejects code that C++26 no longer accepts, and only in the parts that it compiles.
Not every compiler that builds the code has all of C++23: Apple's clang, for one, has neither `std::ranges::fold_left` nor `std::views::enumerate`.
So use a feature newer than C++20 only where every one of these compilers has it.
CI's builds show which features they have: a feature that one compiler lacks fails only that compiler's build.

The portable parts (`core`, `epub`, `draw`, `layout`) follow stricter rules.
They allocate from arenas, not from the general heap, and they call nothing that can throw, so every failure reaches their caller as a return value.
The other parts, the tools, and the tests may use the general heap and the standard library's allocating types where that is simpler.

- **No general heap**: no `std::string`, `std::vector`, `std::function`, `std::shared_ptr`, or other standard type that allocates, no `new` or `malloc`, no iostreams, and no C stdio streams (placement new into the caller's memory and `snprintf` into a caller's buffer are fine).
  `tools/check-banned.py` enforces this in the portable parts ([Banned constructs](checks.md#banned-constructs)).
- **Nothing that can throw**, which rules out more than it seems: `string_view::substr`, `.at()`, `optional::value()`.
  `tools/check-firmware-symbols.sh` finds any call into exception support in the firmware's build of these parts.
  The `.value()` of `std::optional` and `std::expected` leaves no such call, only an abort, so `tools/check-banned.py` rejects it: test for the value, then read it with `*` or `->`.
  It rejects `std::visit`, and `std::get` on a `std::variant`, for the same reason.
- **Memory comes from the caller**: a span to work in, an `Arena`, or a `RegionHeap` inside a block that the caller provides (this is how expat receives its memory).
  An object that needs more memory than it was given reports that; it does not allocate more.
- **Every failure is a return value**, usually a status with a `...Name()` function for diagnostics.
  A call that returns a status and a value should return `std::expected` of the two, as `Storage::Open` and `PlaceFile::Read` do, so that a failure leaves no value to read.
  A call fills in a reference that the caller passes instead where `std::expected` does not fit.
  One such call is a step whose ordinary results include statuses such as `kMore` and `kEnd` (`ZipArchive::Next`, `SegmentReader::NextItem`).
  Another also reads the reference, or adds to it (`SegmentReader::ReadCharacters`).
  A third begins work whose later steps fill in the reference (`PageIndex::Load`).
  The code trusts nothing that a book or a card holds: every piece that reads such bytes ends with a status, whatever bytes it receives.

## How a book is read

The code pulls a book through a chain of small buffers, and never holds a whole file of the book in memory:

1. Storage, which keeps at most eight files open at once ([Storage](storage.md)).
2. A `BlockFile`, one 4 KB buffer over a file.
3. The ZIP reader, which finds the entries, and the entry reader, which inflates one entry through a 32 KB window ([ZIP files](zip.md), [Decompression](inflater.md)).
4. The XML parser, which reads and parses 1 KB per step ([XML](xml.md)) and reports what it finds to a handler, such as the package reader ([The package](package.md)).

A style sheet passes through the same chain as far as the entry reader, and the CSS reader then reads it 1 KB per step, as the XML parser reads a document ([Style sheets](css.md)).

Once the parsers have read the book’s structure, the viewer can show a page without importing the whole book.

1. The [book importer](book-importer.md) creates a [bundle](bundle.md) on the card.
   The [chapter importer](chapter-import.md) applies styles and writes each chapter as a [segment](segment.md) of text blocks.
2. The [chapter pager](chapter-pager.md) reads blocks from the segment.
   The [paragraph setter](paragraph-setter.md) breaks paragraphs into lines and the [page chooser](page-chooser.md) decides which lines fit.
3. The [page drawer](page-drawer.md) uses the [line placer](line-placer.md) to position glyphs.
   It combines the text with [pictures](page-pictures.md) from the original EPUB or the picture cache.
4. The [display](panel-and-buttons.md) requests strips of pixels for the panel.
   While the reader looks at the page, the viewer can [prepare the next turn](page-preparation.md) and [import chapters ahead](import-ahead.md).

## One loop, in slices

The application is one loop that calls `App::Tick()`.
The code does long work a piece at a time (`XmlParser::Step()`, `Package::Step()`, `CssReader::Step()`, a check's `Tick()` that works for about 20 ms and returns), so that the panel and the buttons keep working around it.
Each such piece states a bound on the work that one call does, which no input can exceed, and a test checks that the piece stays within it (`Inflater::MostInputFor()`, `LineBreaker::MostWorkFor()`, `CssCascade::MostWorkFor()`).
Where a piece calls other bounded pieces, it calls them a stated number of times in one call.
On the device a watchdog monitors the loop: if no turn runs for five seconds, the watchdog stops the firmware with a crash report ([Diagnostics](diagnostics.md#crash-reports)).

### Sharing work between tasks

On the device, an ESP-IDF timer reads the buttons outside the application loop (`hw/esp32/polled_input.h`).
A FreeRTOS queue or semaphore, a lock, or an atomic operation with the required memory ordering protects data shared with the loop.
`volatile` does not order accesses across cores.
Critical sections use ESP-IDF's spinlock (`portENTER_CRITICAL` on a `portMUX_TYPE`).
Masking interrupts, suspending the scheduler, or choosing task priorities cannot exclude work on another core.

[core::Handoff](../core/include/core/handoff.h) transfers a request and its buffers between one producer and one worker.
The producer finishes writing the buffers before calling `Give()`.
If `Give()` succeeds, the producer stops accessing the buffers and wakes the worker.
The worker can access the buffers once `Take()` returns the request.
The worker publishes its result with `Done()`, and the producer can read the result and reuse the buffers once `Busy()` returns false.
Release and acquire operations on the busy flag make each side's writes visible to the other.
The port supplies the wakeups separately.

The optional threaded job executor uses a handoff on every platform that supports it.
Only the three boards that drive panel frames in software need a second handoff for refreshes.
A refresh never occupies the job executor's slot.

| Device | How the panel refreshes | Optional job worker |
| --- | --- | --- |
| T5 and PaperS3 (S3), Metalio E-Ink 4 Plus (S31) | A [dedicated task](panel-and-buttons.md#panels-driven-by-the-processor) on core 1 owns both images during a refresh | Core 1, below the refresh task |
| Eegoread A4 and A4 Lite, Metalio E-Ink 4 (S3) | The panel controller drives the pixels and signals completion on BUSY | Core 1 |
| X4 and X3 (C3) | The panel controller signals completion on BUSY | None |
| Desktop | The simulator models the selected panel in the application loop | A native thread |

### The job executor

The reader can give a `core::Job` to a `core::JobExecutor` ([job.h](../core/include/core/job.h)).
The port supplies one optional executor through `hw::SystemJobs()`.
[DefaultServices](../app/include/app/default_services.h) passes it to the reader as `Services::jobs` for pictures and `Services::importJobs` for chapter imports.
When both are enabled they point to the same executor.
Only the application loop submits and collects jobs.
The owner chooses what to run next and lends the job and its buffers to the executor.
A successful `Submit` reserves the only slot until `Advance` returns false or `Cancel` returns, even if the worker finishes sooner.
A refused submission leaves the job with its owner.
[CooperativeJobs](../core/include/core/cooperative_jobs.h) takes one step per call to `Advance` on the caller's task.
[JobWorker](../core/include/core/job_worker.h) uses [Handoff](../core/include/core/handoff.h) to transfer ownership and checks for cancellation between steps.
The [device worker](../hw/esp32/job_worker.cpp) supplies the wakeups and a persistent task on core 1, at priority 1, below the panel task at 20.
The worker sleeps between jobs and wakes the loop on completion.
Cancellation can wait for the current step, so a job needs short steps and must never wait for the task that submitted it.
On S3 and S31 book viewer builds, `-DBN_PICTURE_JOBS=ON` enables the worker for [dithering pictures](pictures.md#dithering-on-the-second-core).
The viewer and the import check can also use it to [parse chapter text](book-importer.md#parsing-chapter-text-on-the-second-core) with `-DBN_IMPORT_JOBS=ON`.
The reader keeps control of navigation, storage, and display requests.

Use [JobRun](../core/include/core/job_run.h) for a job that can also run on the application task.
Declare it after the job and buffers it borrows so that it cancels before they go away.
If the slot is taken, each call to `Advance` runs one local step and leaves the other client's job alone.
A submitted job can finish while its owner processes an earlier buffer.
Call `Advance(false)` if the producer can still fill another buffer.
Once the producer needs the result, call `Advance()` and return to the loop if the job is still outstanding.
`Waiting()` then stays true until collection or cancellation.
If there is no useful work left until completion, return to the loop so it can process input.
The loop can wait for the result when the executor promises to wake it (`WakesLoop`).
The desktop and cooperative executors need another turn to collect the result.

[WorkPolicy](../books/include/books/work_policy.h) sets the reader's time budgets and decides when the loop pauses.
The viewer and library still choose the next operation because each knows which resources it holds and what a press can interrupt.
They give foreground work 20 ms and work ahead or behind the displayed page 5 ms.
Pass the turn's start time to the policy and an earlier deadline if another operation has lent part of its turn.
Check that time remains before starting optional work after a panel poll.

For work on the application task, [RunSlice](../core/include/core/work_slice.h) calls one step at a time.
The caller passes the turn's absolute deadline and the result that means another step can run.
For nested work that can yield safely, pass the same `Deadline` into each step, as an [import ahead](import-ahead.md) does between XML events.
The callee checks the deadline during the call and keeps no pointer to it.
The first step always runs.
A different result, the deadline, a count limit, or queued input can end the slice.
For interactive work, pass the application's input queue as the third member of the deadline.
The loop checks for input after the first continuing step and at intervals of at least a millisecond thereafter, using the same clock read as the deadline.
Only the application consumes events, so the step can finish updating state before any input handler runs.
This hint leaves the time budget and the periodic pause for the idle task intact.
The limit is 4,096 steps unless the caller sets a smaller one, as the [shelf](book-shelf.md) does with `RunSlice<16>` for directory entries.
Keep state in the caller and choose a unit of work small enough for input to wait through it.
The deadline is checked between steps.
It cannot interrupt a slow read or a long callback.
[Turn timing](turn-timing.md#slices-and-jobs) shows how to measure the work, the reason it yielded, and waits for a job.

The desktop defaults to a single thread.
With `BN_PICTURE_JOBS=1`, `BN_IMPORT_JOBS=1`, or both, the [desktop worker](../hw/desktop/job_worker.cpp) runs jobs on a second thread.
A completion wakes a paused loop just as on the device, so the application can wait for a result without repeatedly polling the worker.
A wake can belong to an earlier job, so only `Advance()` returns ownership of the result.

### Panel interrupts and other shared state

The panel drivers of the X4, X3, Metalio E-Ink 4, Eegoread A4, and A4 Lite pass the end of each busy period of the BUSY line through `hw::BusyWatch` (`hw/busy_watch.h`).
Before a busy period starts, the driver announces it, together with what the BUSY interrupt handler should record of it; when the period ends, the handler claims the end.
The driver may give up waiting at the same moment the handler claims the end, and only one of the two succeeds.
The SSD1677 driver on the X4 and Metalio E-Ink 4 also waits for each refresh to begin, and gives up a refresh that never does (`BusyWatch::AwaitBegin()`).
The handler that claims the end also wakes the loop, which continues with the panel at once instead of at the end of its pause.
All of these drivers use one handler, that of the SPI link they share (`hw/parts/spi_panel_link.h`), so none can leave out a step that another takes.

Every task, and an interrupt handler too, records trace spans into one ring (`core/trace.h`), and every access to the ring holds one lock: on the device, the ESP-IDF spinlock that `core::TraceSync` wraps.
Each record names the task that made it by a small number.
A task looks its number up without the lock in `hw::TaskNumbers` (`hw/task_numbers.h`), and acquires the lock only the first time, to add itself.
Any task may add to a counter or set a gauge while the loop formats the metrics line (`core/metrics.h`); all of their values are atomics.
Where tasks need a mutex, the device code uses `hw::Mutex`, which wraps a FreeRTOS mutex, and locks it for a scope with `hw::MutexLock` (`hw/esp32/mutex.h`).
On the X4 and the X3, the task that reads the buttons shares the chip's analog converter with the loop, which reads the X4's battery with it, and a FreeRTOS mutex admits one reading at a time (`hw/xteink/adc.h`).
The input task queues taps and holds of the T5 face button, the Metalio Menu button, and the A4 Home sensor.
The loop handles the [light shortcut](panel-and-buttons.md#front-light-shortcuts) and the menu through the same light port.
Each port holds a FreeRTOS mutex while driving the light and recording its level.
The T5 and Metalio share `hw::LightLevel` (`hw/light_level.h`).
The A4 records zero if its driver cuts power after a fault and keeps the last working level for the next toggle.
On the two Metalio boards, the task that reads the buttons buzzes the vibration motor while the loop turns the buzz on or off from the menu.
They share one `hw::MotorPulse` (`hw/motor_pulse.h`), whose switch is an atomic and whose buzz only the task that reads the buttons times.
On every board with a touch panel, the loop opens an `hw::TouchGate` (`hw/touch_gate.h`) once the first page is shown, while the task that follows the finger asks the gate whether to act on it; what they share is one atomic.
On the X4, the Eegoread A4, and the E-Ink 4, the timer that reads the buttons and the loop both look at the Power button after a start from power-off, and one `hw::PowerOnHold` (`hw/power_on_hold.h`) settles for both whether it was held long enough; what they share is one atomic.
On the E-Ink 4 Plus, the device's sleep stops the timers that read the input and ask the charger, waits for a callback under way, and only then ends a buzz and asks the charger from the loop's task ([Power](metalio4plus.md#power)).
On the E-Ink 4 Plus, the motor's line shares a port of the board's expander with the panel's power lines and the lines that a sleep parks, so every change to that port holds one FreeRTOS mutex from its read of the port to its write ([The vibration motor](metalio4plus.md#the-vibration-motor)).
On the E-Ink 4, each buzz switches the motor's rail on and off through the expander, and the switch-off needs that rail on, so both hold the expander's mutex, and an atomic that the switch-off sets first keeps the motor off from then on ([The vibration motor](metalio4.md#the-vibration-motor)).

### Testing shared state

`thread_tests` runs `core::JobWorker`, `core::Handoff`, `hw::BusyWatch`, `hw::LightLevel`, `hw::MotorPulse`, `hw::PowerOnHold`, `hw::TouchGate`, and `checks::TimedInput` on two threads, and the tracer, `hw::TaskNumbers`, a counter, and a gauge on several threads, thousands of times each.
ThreadSanitizer reports any access to shared memory that nothing orders ([Two tasks at once](checks.md#two-tasks-at-once)).

A portable object is used by one task at a time.
Where two tasks need the same object, the object's owner provides the lock, and the owner's header documents it.

## Naming

Namespaces are `snake_case`; classes, structs, and functions are `PascalCase`; variables, parameters, and members are `camelCase`, with a trailing underscore on private members; constants are `kPascalCase`.
The clang-tidy check enforces these rules.
