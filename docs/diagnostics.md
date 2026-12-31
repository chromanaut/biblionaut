# Diagnostics

## Diagnostic stream

The application sends trace records, log text, and metrics as binary frames (`core/frame.h`) over its serial line, which on a device is the USB port.
On the desktop the application writes the same stream to the file that `BN_SERIAL_OUT` names:

```
BN_SERIAL_OUT=run.bin ./build/host/app/desktop/biblionaut-desktop --run-ms 5000
```

Zero bytes delimit the frames, so the frames can share the line with plain text such as boot messages.
In a serial monitor the frames appear as short bursts of unreadable bytes between the readable lines.
Code in a device's hardware layer that runs outside the loop, such as a panel's refresh task, logs with `hw::SayLine()` (`hw/esp32/say_line.h`), which sends each line as one text frame.
A line that such code wrote with the ROM's printf could land in the middle of a frame, because the ROM writes past the driver that the stream uses, and the frame would be lost.

`bn-trace` decodes the stream, and the host build builds it.
It prints every event as a line of text, and it can write a timeline that you open at [ui.perfetto.dev](https://ui.perfetto.dev) or `chrome://tracing`:

```
# A capture file from a desktop run
./build/host/tools/trace/bn-trace run.bin --out run.json

# The plugged-in device, live, until Ctrl-C
./build/host/tools/trace/bn-trace --out device.json --save device.bin
```

When you name no input, `bn-trace` finds the USB serial device itself.
If more than one device is plugged in, name the port (for example `/dev/cu.usbmodem101`, or `COM5` on Windows).
`bn-trace` restarts the device first, so the capture begins with the boot messages and the hello that names the firmware.
`--no-reset` attaches without restarting the device, and `bn-trace` then shows whatever the device has buffered since something last read from it.

The hello also reports why the device started, as the device's hardware records it (`core/start.h`).
The reasons are: power coming on, the reset pin, a host on the USB port (which is how `bn-trace` restarts the device), the firmware itself, a crash, a watchdog, the supply voltage falling too low, waking from deep sleep, or unknown, where the hardware reports a reason that the firmware has no name for.
With the reason in the boot line, you can distinguish a run that was cut short from a fresh start:

```
=== boot 1: 0.1.0-dev+5e81f9e (stream protocol 3), started by power on ===
```

`bn-trace` also reads a capture in stream protocol 2, whose hello carries no reason, and leaves the `started by` part out of that capture's boot line.

On a device, the application sends a line of text right after the hello, with what the hardware reports of the start beyond its cause (`hw::StartDetail()`).
The line begins `start: chip reset`, then gives the chip's own reason for its last reset: its number, as the chip's ROM prints it at start, and what the number means, as ESP-IDF's `soc/reset_reasons.h` describes it for that chip.
The start cause puts several of the chip's reasons under one name (every watchdog's reset is "a watchdog"), and the chip's reason tells them apart: the RTC watchdog from the main watchdogs, and which part of the chip each reset.
The line ends `; in light sleep` or `; awake` where the firmware finds a mark that it keeps in RTC memory, which a reset leaves as it was.
The power port of every board but the X3 sets the mark on the way into each light sleep and clears it on the way out (`hw/esp32/light_sleep.h`), so the mark shows whether a reset came while the chip slept.
Each start clears the mark, so where no light sleep has set it since, as after power comes on or on a board that does not mark its sleeps, the line has neither ending.
The desktop sends no such line.

In the timeline, each boot of the device is a process and each task is a thread.
Spans are slices, log lines are markers, and each counter and gauge has its own graph.
`--save` keeps the raw bytes, so that you can decode a capture again later.

`bn-trace` turns trace ids back into names using the lists in each part's `trace_ids.h`, which the tool is built from.
For a capture from firmware newer than the tool, `bn-trace` shows the ids it does not know as numbers.

Every five seconds the application samples how much memory is free (`core/memory_probe.h`) and sends the figures with the metrics.
`heap_free`, `heap_largest_block`, and `heap_low_water` describe the heap in the chip's internal RAM.

- `heap_free` is the memory that is free now.
- `heap_largest_block` is the largest block that could be allocated now.
- `heap_low_water` is the least memory that has been free at any time since the start, which the system tracks between samples.

`psram_free`, `psram_largest_block`, and `psram_low_water` report the same figures for the heap in PSRAM on a device that has PSRAM, and show as `-` on a device that does not.
On the X4 and the X3 (ESP32-C3, no PSRAM) the chip's internal RAM is the whole heap.
On the T5 (ESP32-S3) the allocators place a request of more than 16 KB in PSRAM, so the internal RAM and the PSRAM run out at different rates, and the metrics report them separately.
`stack_headroom` is the amount of stack that the application's task has never used.

[Measuring application turns](turn-timing.md) explains the timing metrics and the extra spans at trace level 3.

[Timing work in the book viewer](viewer-work-timing.md) describes the spans within a turn.

[Summarizing trace timings](trace-summary.md) explains the per-boot tables from `bn-trace --summary`.

[Measuring page memory on the X4](memory-transitions.md) covers heap samples around imports and recovery.

[Summarizing page memory](trace-memory.md) compares heap readings before and after imports.

[Finding slow application turns](slow-turns.md) shows how to account for nested operations in a single turn.

## Crash reports

When the firmware stops unexpectedly, ESP-IDF prints what it knows on the console and restarts the device.
The causes are a processor fault, `abort()`, a failed assertion, running out of memory, a stack overflow, and the watchdog.
Before ESP-IDF's handler prints anything, the firmware saves its own report: the reason, the task, the registers, the top of the stack, and the last 32 trace records.
On the T5, PaperS3, and Metalio E-Ink 4 Plus, the handler first tries to [switch off the panel voltages](panel-and-buttons.md#crashes-during-a-refresh), which would otherwise stay up during the restart.
A board gives the crash handler that step (`hw/esp32/crash_action.h`), which runs once at most: if it faults itself, the handler goes on to the report.
The firmware keeps the report in RTC memory, which survives a restart.
Every later start sends the report on the diagnostic stream, until the device loses power or crashes again.
So after a crash, plug the device in and run `bn-trace`: the report is the first thing after the boot.

The report contains addresses.
`tools/bn-symbolize` turns them into functions and source lines:

```
./build/host/tools/trace/bn-trace | tools/bn-symbolize
./build/host/tools/trace/bn-trace capture.bin | tools/bn-symbolize
tools/bn-symbolize 0x4200614a
```

Addresses only mean something for the exact build that crashed.
Every firmware build keeps a copy of its ELF file in `.elf-archive/`, named by the file's SHA-256 hash.
Git ignores that folder, and the build keeps the newest 40 files there.
A report carries the start of the hash, and `bn-symbolize` uses it to pick the right file.
If a report comes from a build that is not in the archive, `bn-symbolize` leaves its addresses unchanged; `--elf FILE` names a file to use regardless.
`bn-symbolize` looks addresses up with the RISC-V tools, so it handles the X4's and the X3's reports only.
For a report from the T5, `bn-trace` names the ESP32-S3's registers (`pc`, `ps`, `a0` to `a15`, `sar`, `exccause`, `excvaddr`, `lbeg`, `lend`, and `lcount`).
Look up a T5 report's addresses by hand with `xtensa-esp32s3-elf-addr2line -pfiaC -e app/firmware/build-t5/biblionaut.elf ADDRESS`.
For a report from the Metalio E-Ink 4 Plus, `bn-trace` names the same registers as for the X4, because both chips are RISC-V.
Its ESP32-S31 runs code from other addresses than the X4's chip, so look them up by hand too, with `riscv32-esp-elf-addr2line -pfiaC -e app/firmware/build-metalio4plus/biblionaut.elf ADDRESS`.
The ESP32-S31 keeps code and read-only data together in flash, so some of the values that `bn-trace` lists from the stack may point at data.

The watchdog turns a hang into a crash.
The application is one loop, and each turn of the loop reports to ESP-IDF's task watchdog.
If no turn reports for five seconds, because something that a turn called has not returned, the firmware stops as it does for any other fatal error.
The report's reason then names each watched task that was late, as in `watchdog: main, IDLE did not report in time`.
`main` is the task that the loop runs on, and `IDLE` is the idle task (`IDLE0` and `IDLE1` on a chip with two cores).
The report's task, registers, and stack are those of whatever was running when the time ran out.
If a call kept the processor busy, that is the call that did not return, and the idle task is usually late too.
If the loop was waiting for something that never came, the reason names `main` and the task is usually an idle one.
The registers and the stack then show nothing of the loop, but the trace records show what the loop did last.
On an X4, an X3, or a Metalio E-Ink 4 Plus, the last four registers of such a report, `mstatus` to `mtval`, are zero.
They hold the machine's state at a fault, and nothing saves them when the watchdog interrupts the task.
The T5's chip saves all of its registers in both cases.
With ESP-IDF's default settings, the watchdog watches only the idle task, and prints a warning on the console every five seconds while the device stays hung.
The firmware's own settings for the watchdog are in `app/firmware/sdkconfig.defaults`.

Before each turn, the loop pauses for as long as the application requests (`App::PauseUs()`).
The pause is 10 ms, which is the longest a button press waits before the application acts on it.
When the screen has work waiting that it can do now, such as a drawing that it is reading or drawing (`Screen::WorkWaiting()`), the loop does not pause.
Neither does it pause while a device check has work that it can do now (`DeviceCheck::WorkWaiting()`), so the pauses take little of a check's run.
Even then, it pauses at least once every 250 ms, so that the idle task, which the watchdog also watches, can run.
The desktop's loop does the same, with a pause of 10 ms unless `BN_TURN_PAUSE_MS` sets another length in milliseconds.
A value of 0 runs the turns back to back, for a run that only needs the work done ([What the real books cost](costs.md)).
A longer pause stands in for a slower machine, which runs fewer of the application's turns a second, as CI's machines do.

The hardware layer performs the pause (`hw::WaitForTurn()`).
The pause ends early when the hardware layer has a button event for the application or the panel becomes idle.
A firmware that can sleep makes the pause longer when the application is idle ([Power](power.md#idle-time)).

To see a report without waiting for a bug, build a firmware that crashes on purpose ten seconds after it starts:

```
tools/idf --device x4 -DBN_CRASH_TEST=fault build flash     # or abort, oom, stack, hang
./build/host/tools/trace/bn-trace | tools/bn-symbolize
tools/idf --device x4 -DBN_CRASH_TEST= build flash          # back to the normal firmware
```

`hang` does not crash by itself: the loop stops completing turns, and the watchdog ends the firmware five seconds later.
None of these firmwares crashes again on the restart that follows a crash.
On the desktop, `BN_FAKE_CRASH=1` makes the application start with an invented report, which exercises everything that happens after the crash itself.
