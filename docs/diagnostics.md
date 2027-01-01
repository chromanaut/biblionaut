# Diagnostics

The application reports what it does on one serial stream, on a device and on the desktop, and a firmware that crashes saves a report for the next start.
`bn-trace` decodes the stream, and `tools/bn-symbolize` turns the addresses in a crash report into source lines.

## Diagnostic stream

The application sends trace records, log text, and metrics as binary frames (`core/frame.h`) over its serial line, which on a device is the USB port.
A trace record is either a span, which times an operation, or an instant, which marks one moment (`core/trace.h`).
On the desktop, `BN_SERIAL_OUT` names a file that receives the same stream:

```
BN_SERIAL_OUT=run.bin ./build/host/app/desktop/biblionaut-desktop --run-ms 5000
```

Zero bytes delimit the frames, so the frames can share the line with plain text such as boot messages.
A serial monitor shows each frame as a short burst of unreadable bytes between the readable lines.

Code in the hardware layer that runs outside the loop, such as a panel's refresh task, must log with `hw::SayLine()` (`hw/esp32/say_line.h`), which sends each line as one text frame.
The ROM's printf bypasses the stream's driver, so its text can land in the middle of a frame and destroy the frame.

`bn-trace` is part of the host build.
It prints each event as a line of text, and it can write a timeline to open at [ui.perfetto.dev](https://ui.perfetto.dev) or `chrome://tracing`:

```
# A capture file from a desktop run
./build/host/tools/trace/bn-trace run.bin --out run.json

# The plugged-in device, live, until Ctrl-C
./build/host/tools/trace/bn-trace --out device.json --save device.bin
```

If you name no input, `bn-trace` finds the USB serial device.
If more than one device is attached, name the port, such as `/dev/cu.usbmodem101`, or `COM5` on Windows.
`bn-trace` restarts the device first, so the capture begins with the boot messages and the hello, the frame that names the firmware.
Never restart a device during a refresh ([When to reset or flash](building.md#when-to-reset-or-flash)).
`--no-reset` attaches without a restart, and first shows the output that the device buffered while no program read it.
`--save` keeps the raw bytes, so that you can decode the capture again later.

In the timeline, each boot is a process and each task is a thread.
Spans are slices, log lines are markers, and each counter or gauge has its own graph.

`bn-trace` names the trace IDs from the lists in each part's `trace_ids.h`.
If a capture comes from firmware newer than the tool, `bn-trace` shows the IDs that it does not know as numbers.

### Why the device started

The hello reports the cause of the start, as the hardware recorded it (`core/start.h`), so that you can tell an interrupted run from a fresh start:

```
=== boot 1: 0.1.0-dev+5e81f9e (stream protocol 3), started by power on ===
```

A hello in stream protocol 2 has no cause, and `bn-trace` then omits `started by`.

On a device, a second line gives the details (`hw::StartDetail()`).
It begins with `start: chip reset`, then gives the number and the meaning of the chip's own reset reason.
That reason is more precise than the start cause: for example, it separates the RTC watchdog from the other watchdogs.

The line ends with `; in light sleep` or `; awake` if the firmware finds a mark in RTC memory, which survives a reset.
The firmware sets the mark before each light sleep and changes it after each wake (`hw/esp32/light_sleep.h`), so the mark shows whether the chip was asleep at the reset.
Each start erases the mark.
The line therefore has neither ending if the chip did not sleep lightly since the previous start.
The X3 never sleeps lightly, so its line never has an ending.

### Memory metrics

The application sends its metrics every five seconds, and samples the free memory for each report (`core/memory_probe.h`).

| Metric | Value |
| --- | --- |
| `heap_free` | The free bytes in the internal RAM's heap |
| `heap_largest_block` | The largest block that the heap can allocate |
| `heap_low_water` | The fewest free bytes since the start, which the system tracks between samples |
| `psram_free`, `psram_largest_block`, `psram_low_water` | The same values for PSRAM, or `-` on a device without PSRAM |
| `stack_headroom` | The bytes of the application task's stack that it has never used |

The X4 and the X3 have no PSRAM, so the internal RAM is their whole heap.
On the other devices, `malloc` tries PSRAM first for a request larger than `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL`.
The two kinds of memory therefore run out at different rates.

### Further reports

- [Measuring application turns](turn-timing.md) explains the timing metrics and the extra spans at trace level 3.
- [Timing work in the book viewer](viewer-work-timing.md) describes the spans within a turn.
- [Summarizing trace timings](trace-summary.md) explains the tables from `bn-trace --summary`.
- [Finding slow application turns](slow-turns.md) divides one turn's time among its operations.
- [Measuring page memory on the X4](memory-transitions.md) samples the heap around imports, and [Summarizing page memory](trace-memory.md) compares the samples.

## Crash reports

A processor fault, `abort()`, a failed assertion, a lack of memory, a stack overflow, or the watchdog can stop the firmware.
ESP-IDF then prints what it knows on the console and restarts the device.
Before ESP-IDF prints anything, the firmware saves its own report: the reason, the task, the registers, the top of the stack, and the last trace records (`core/crash.h`).

On the T5, the PaperS3, and the Metalio E-Ink 4 Plus, the crash handler first tries to [switch off the panel voltages](panel-and-buttons.md#crashes-during-a-refresh), which would otherwise stay on during the restart.
Each of these boards provides that step to the handler (`hw/esp32/crash_action.h`).
The step runs at most once: if it faults, the handler continues with the report.

The report stays in RTC memory, which survives a restart but not a loss of power.
Every later start sends it on the stream, until the device loses power or crashes again.
After a crash, attach the device and run `bn-trace`: the report follows the boot messages.

```
./build/host/tools/trace/bn-trace | tools/bn-symbolize
./build/host/tools/trace/bn-trace capture.bin | tools/bn-symbolize
tools/bn-symbolize 0x4200614a
```

An address is valid only for the exact build that crashed.
Every firmware build copies its ELF file to `.elf-archive/`, which git ignores, under the file's SHA-256.
The archive keeps the newest `ARCHIVE_LIMIT` files.
A report holds the start of the hash, and `bn-symbolize` uses it to find the file.
If the archive lacks the build, `bn-symbolize` leaves the addresses unchanged.
`--elf FILE` uses one file regardless of the hash.

`bn-symbolize` supports only the X4 and the X3.
Look up addresses from another device by hand, with the ELF file of the build that crashed.
For another ESP32-S3 board, use the T5's command with that board's build folder.

| Device | Command |
| --- | --- |
| T5 | `xtensa-esp32s3-elf-addr2line -pfiaC -e app/firmware/build-t5/biblionaut.elf ADDRESS` |
| Metalio E-Ink 4 Plus | `riscv32-esp-elf-addr2line -pfiaC -e app/firmware/build-metalio4plus/biblionaut.elf ADDRESS` |

`bn-trace` names the registers of each kind of processor.
The Metalio E-Ink 4 Plus's ESP32-S31 keeps code and read-only data together in flash, so some of the values that `bn-trace` lists from the stack may point to data.

### Hangs

The watchdog turns a hang into a crash.
Each turn of the application's loop reports to ESP-IDF's task watchdog.
If no turn reports for five seconds, because a call has not returned, the watchdog stops the firmware.
`app/firmware/sdkconfig.defaults` holds its settings.
With ESP-IDF's own defaults, the watchdog would watch only the idle task, and would print a warning instead of stopping the firmware.

The report's reason names each watched task that was late, as in `watchdog: main, IDLE did not report in time`.
`main` runs the loop, and `IDLE` is the idle task (`IDLE0` and `IDLE1` on a chip with two cores).
The report's task, registers, and stack belong to the code that was running when the time ran out:

- If a call kept the processor busy, the registers and the stack show that call, and the idle task is usually late too.
- If the loop was waiting for an event that never came, the reason names `main`, but the task is usually an idle one.
  The registers and the stack then show nothing about the loop, so read the trace records to see what the loop did last.

In a watchdog report from an X4, an X3, or a Metalio E-Ink 4 Plus, the registers from `mstatus` to `mtval` are zero.
These registers describe a fault, and a watchdog's interrupt does not save them.

### Pauses between turns

Before each turn, the loop pauses for as long as the application requests (`App::PauseUs()`), and the hardware layer performs the pause (`hw::WaitForTurn()`).
The pause lasts `WorkPolicy::kPauseUs`.
It ends early when a button event arrives or the panel becomes idle.
If the firmware can sleep, it makes the pause longer while the application is idle ([Power](power.md#idle-time)).

The loop does not pause while the screen or a device check has work that it can do immediately (`Screen::WorkWaiting()`, `DeviceCheck::WorkWaiting()`).
Even then, it pauses at least once in each `WorkPolicy::kLongestRunUs`, so that the idle task can run and report to the watchdog.

On the desktop, `BN_TURN_PAUSE_MS` sets the length of the pause in milliseconds.
Set it to 0 for a run in which only the results matter ([What the real books cost](costs.md)).
Set a longer pause to simulate a slow machine, such as CI's, which runs fewer turns in a second.

### Producing a crash

To see a report without waiting for a fault, build a firmware that crashes ten seconds after it starts:

```
tools/idf --device x4 -DBN_CRASH_TEST=fault build flash     # or abort, oom, stack, hang
./build/host/tools/trace/bn-trace | tools/bn-symbolize
tools/idf --device x4 -DBN_CRASH_TEST= build flash          # back to the normal firmware
```

`hang` stops the loop, and the watchdog ends the firmware five seconds later.
The run that follows the crash does not crash again.
On the desktop, `BN_FAKE_CRASH=1` starts the application with an invented report, to exercise the code that sends and decodes reports.
