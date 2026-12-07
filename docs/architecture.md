# Architecture

## The parts

Each part is a library with an include directory of its own (`<part>/include/<part>/`, its sources in `<part>/src/`), so a part can see only the parts it links, and the build holds them to these rules:

```
reader  ->  layout, draw, epub, hw
layout  ->  draw, epub
epub, layout, draw  ->  core        (never hw)
hw                  ->  core
```

Only code under `hw/` and `app/firmware` may include ESP-IDF or FreeRTOS headers.

`cmake/BnParts.cmake` defines the portable parts once, for both builds: the host build (the root `CMakeLists.txt`, with `hw/desktop` and `hw/panel`), and the firmware (`app/firmware`, an ESP-IDF project that adds `hw/esp32`, `hw/panel` and the board's own code through its component `app/firmware/components/bn_hw`: `hw/xteink`, `hw/x4` and `hw/x3` for the X4 and the X3, or `hw/t5` for the T5).
One firmware runs on both the X4 and the X3, and drives the panel of the one it finds itself in.
Whatever draws gives the panel pictures, a strip at a time (`core/display.h`), and `hw/panel` writes them into the planes of the panel's controller ([The panel and the buttons](panel-and-buttons.md)).

`core` holds the interfaces through which everything else reaches the outside world: the clock, storage, the display, the buttons, power, a source and a sink of bytes, where a crash report is kept, and how much memory the system has left.
`reader::App` is given them all in one `Services` struct: `DefaultServices()` supplies those of the port it is linked with, and the tests pass their own (`tests/support/`).

## The rules of the portable parts

The code is C++23 with exceptions and RTTI disabled, so anything that throws ends in an abort.
C++23 is the newest standard CMake can ask of every compiler that builds the code (`cmake/BnOptions.cmake`): it has no C++26 mode for MSVC, nor for GCC before 14, as Ubuntu 24.04's own, which builds the firmware's host tools.
ESP-IDF compiles every C++ file for a chip as GNU C++26, whatever it is told (its `tools/cmake/build.cmake`), so what C++26 no longer takes is refused by the firmware's build alone, in the parts it compiles.
Not every compiler that builds the code has all of C++23 (Apple's clang, for one, has neither `std::ranges::fold_left` nor `std::views::enumerate`), so a feature newer than C++20 is used only where every one of them has it, which CI's builds show: what one lacks fails that build alone.
The portable parts (`core`, `epub`, `draw`, `layout`) are held to more: they allocate from arenas, not the general heap, and call nothing that can throw, so every failure reaches their caller as a return value.
`reader` and `hw` may use the general heap and the standard library's allocating types where that is the simpler choice.

- **No general heap**: no `std::string`, `std::vector`, `std::function`, `std::shared_ptr`, iostreams or C stdio streams (`snprintf` into a caller's buffer is fine).
  `tools/check-banned.py` holds the parts to it.
- **Nothing that can throw**, which rules out more than it seems: `string_view::substr`, `.at()`, `optional::value()`.
  `tools/check-firmware-symbols.sh` finds any call into the support for exceptions in the firmware's build of these parts.
  The `.value()` of `std::optional` and `std::expected` leaves no such call, only an abort, so `tools/check-banned.py` refuses it: test for the value, then take it with `*` or `->`.
- **Memory comes from the caller**: a span to work in, an `Arena`, or a `RegionHeap` inside a block the caller gives (which is how expat gets its memory).
  An object that needs more than it was given says so; it does not go and get more.
- **Every failure is a return value**, usually a status with a `...Name()` function for diagnostics.
  A call that gives back a value as well returns `std::expected` of the value and the status, as `PlaceFile::Read` does, so that there is no value to read where there is a failure; most still fill in a reference they are given.
  Nothing a book or a card holds is trusted: whatever bytes it is given, a reader ends in a status.

## How a book is read

A book is pulled through a chain of small buffers, and no file of it is ever whole in memory: storage, which has at most eight files open at once ([Storage](storage.md)); a `BlockFile`, one buffer of 4 KB over a file; the ZIP reader, which finds the entries, and a reader of one entry, which inflates it through a window of 32 KB ([ZIP files](zip.md), [Decompression](inflater.md)); and the XML parser, given 1 KB a step ([XML](xml.md)), which tells whatever comes after it, such as the reader of the package ([What a book says of itself](package.md)), what it finds.
A style sheet comes the same way as far as its entry, and is read 1 KB a step too ([Style sheets](css.md)).

## One loop, in slices

The application is one loop calling `App::Tick()`.
Work that takes long is written to be done a piece at a time (`XmlParser::Step()`, `Package::Step()`, `CssReader::Step()`, a check's `Tick()` working for about 20 ms and returning), so that the panel and the buttons carry on around it.
Each such piece states a bound on the work one call does, which no input can stretch, and has a test that holds it to that (`Inflater::MostInputFor()`, `LineBreaker::MostWorkFor()`, `CssCascade::MostWorkFor()`).
Where a piece calls others that have bounds of their own, it calls them a stated number of times in one call.
On the device the loop is watched: if no turn comes round for five seconds, the watchdog ends the firmware in a crash report ([Diagnostics](diagnostics.md#crash-reports)).

Beside the loop, the hardware layer has work that does not wait for a turn.
On the device the buttons are read by an ESP-IDF timer, in ESP-IDF's own timer task.
The end of a refresh comes from an interrupt on the panel's BUSY line, and on the T5 the refresh itself is sent by a task on the second core.

What these share with the loop goes through one of three things: a FreeRTOS queue or semaphore, a lock, or a `std::atomic` with the ordering it needs.
It never goes through `volatile`, which orders nothing between processor cores.
A critical section is ESP-IDF's spinlock kind (`portENTER_CRITICAL` on a `portMUX_TYPE`), never interrupts masked or the scheduler suspended.

None of it counts on there being one core, or on a task's priority, to keep two pieces of code apart: on a chip with two cores they run at the same moment.

Work one task hands another and gets back, with the memory it shares, goes through `hw::Handoff` (`hw/handoff.h`): the giver writes and hands over, the worker takes, works and hands back, and each side touches what they share only while it holds the work.
The T5's refresh is handed to its task so.
The end of a spell of the X4's or the X3's BUSY line goes through `hw::BusyWatch` (`hw/busy_watch.h`): the driver announces the spell, with what the handler is to record of it, and the handler of BUSY's interrupt takes its end; the driver may give up waiting at the moment the handler takes it, and only one of the two has it.
The desktop runs on one thread, so its tests cannot see what two cores do; `thread_tests` runs each of these on two threads, thousands of times, and ThreadSanitizer watches it for any access to shared memory that nothing orders ([Two tasks at once](checks.md#two-tasks-at-once)).

A portable object is used by one task at a time.
Where two tasks need one, the lock is its owner's, and the owner's header says so.

## Naming

Namespaces are `snake_case`; classes, structs and functions are `PascalCase`; variables, parameters and members are `camelCase`, with a trailing underscore on private members; constants are `kPascalCase`. clang-tidy enforces this.
