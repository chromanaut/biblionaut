# Measuring reader responsiveness

Use a dedicated test card.
The test expects the first two visible EPUBs in `/books` to be `01a.epub` and `01b.epub`, copies of `corpus/gutenberg/pg11-images-3.epub` and `corpus/gutenberg/pg28885-images-3.epub` respectively.
The 20-cycle card also works.
Use the default Noto fonts and an 8 px margin.
The firmware checks both filenames and sizes before preparing the card.
It uses `/.biblionaut/test-places`, `/.biblionaut/test-stats`, and `/.biblionaut/test-settings` for reading positions, statistics, and settings.

Follow the [X4 installation instructions](building.md#install-the-reader-on-an-x4-or-x3) for the toolchain and fonts.
This command replaces the application on the registered X4.

```sh
tools/idf --device x4 -DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=OFF -DBN_BOOK_RESPONSIVENESS=ON -DBN_TRACE_LEVEL=3 build flash
```

## Comparing jobs

Use a separate build directory and results directory for each set of options.
For the same board, refresh settings, card, and books, compare these builds.

| Mode | `BN_PICTURE_JOBS` | `BN_IMPORT_JOBS` |
| --- | --- | --- |
| `serial` | OFF | OFF |
| `picture` | ON | OFF |
| `import` | OFF | ON |
| `both` | ON | ON |

The X4 and X3 only support `serial`.
Use `--expect-jobs both` (or another mode) with `run` to check the firmware before the first cache command.
The runner rejects a mismatch or a missing mode.
Older captures still replay, with the mode shown as unreported.
A report requires one job configuration throughout.
If a configured worker fails to start, the test firmware rejects the trial.
The runner checks for unused worker stack space on every boot with a worker, including wake, and rejects work attributed to a disabled client.
A cache hit can legitimately leave an enabled client with no work.
Rotate the order of builds across repetitions and pair cold with warm trials within each build.

The scheduling table covers each captured boot, including setup, whereas the action table starts after setup.
Use the [job timings](turn-timing.md#slices-and-jobs) to check which work actually ran and how long cancellation took.
The JSON retains timing distributions in microseconds and available memory samples.
Compare input latency, panel lateness, canceled work, and the lowest available stack space together.
Only compare equivalent page paths and cache states.
A run can spend less time on the worker because it used cached results.
The diagnostic stream does not measure energy.

## Comparing devices

The same runner works on the X4, X3, T5, PaperS3, Metalio E-Ink 4, Eegoread A4, and A4 Lite.
The command and file names still accept the original X4 workflow.
The firmware announces the board, queued turn wait, and fast book selection setting before it accepts a request.
The runner checks the banner and device profile before sending any cache command.
It records the settings in each trial and rejects mixed profiles in one report.
Old plans without a device identify X4 captures.

| Reader | Firmware build option | Runner option |
| --- | --- | --- |
| X4 | Default Xteink build | `--device x4` (default) |
| X3 | Default Xteink build | `--device x3` |
| T5 | `--board t5 -DBN_T5_PANEL=ON` | `--device t5` |
| PaperS3 | `--board papers3 -DBN_PAPERS3_PANEL=ON` | `--device papers3` |
| Metalio E-Ink 4 Plus | `--board metalio4plus -DBN_METALIO4PLUS_PANEL=ON` | `--device metalio4plus` |
| Metalio E-Ink 4 | `--board metalio4` | `--device metalio4` |
| A4 | `--board eegoreada4` | `--device a4` |
| A4 Lite | `--board eegoreada4` | `--device a4lite` |

The hardware port supplies the profile name and the experiments it accepts (`hw::SystemRefreshTrials()`).
The A4 firmware selects its profile by the detected front light.
The workload uses the panel dimensions to choose the number of turns for the fixture.
With the default Noto fonts, chapter two fills four pages at 1216 by 684, six pages at 960 by 540 and 768 by 552, and seven on the other panels in the suite.
For the ESP32-S31, follow the [Metalio 4 Plus panel instructions](metalio4plus.md#the-panel) and watch the display throughout.
The Metalio 4 Plus always keeps its ordinary refresh policy, including in a job trial.
The four text pages and 667 by 921 cover are expectations from a desktop run at 1216 by 684, pending a hardware check.
The default suite omits sleep on this board, which requires a physical key to wake even on USB.
An explicit sleep request fails before the runner opens the port.

For the book switch, the firmware locates Books in the open menu and wraps upward past any clock and Sleep rows.
The host checks those presses and the book that opened.
The workload injects logical buttons even on a touch device.
It measures the reader after input generation, excluding physical touch sampling.

For example, build a control application for the Metalio E-Ink 4 and install it using the [board instructions](building.md#other-boards).
Then run the cases below with the port for that reader.

```sh
tools/idf --board metalio4 -DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=OFF -DBN_BOOK_RESPONSIVENESS=ON -DBN_TRACE_LEVEL=3 -DBN_REFRESH_TRIAL=baseline build
python tools/x4-responsiveness.py run COM9 --device metalio4 --case burst advance boundary switch --delay-us 120000 --out build/metalio-control
```

Repeat with `-DBN_REFRESH_TRIAL=both`, a fresh output directory, and the same card, fonts, and delay.
The `turns` and `books` settings isolate the two effects.
With an empty setting, only the X4 enables them by default, and it alone also shows a page turned into another chapter with a fast refresh.
The report calls that policy `default`.
To measure what the fast refresh saves at a chapter, compare the `boundary` case of an X4 firmware built with an empty setting with one built with `both`.
Clear the cached trial with `-DBN_REFRESH_TRIAL=` when returning to regular firmware.
Compare the reported refresh sequences, pictures, power-offs, and final action times.
Inspect residual images after returning from the library and check idle power on each physical panel before changing a default.

### T5 baseline

Follow the [T5 panel instructions](t5.md#the-panel) and watch the panel while this firmware runs.
Use the VCOM value for that panel.
The T5 menu includes two light controls.
Its four-level panel shows grays in the same refresh.
To compare book selection, repeat the switch case with `-DBN_REFRESH_TRIAL=books` and a fresh output directory.
The T5 has no queued turn wait, so `both` reports the same settings as `books`.
On the test T5, the fast refresh saved about 250 ms but left visible traces of the library on the illustrated page.
The default keeps the half refresh.
Inspect the screen as well as the report when repeating this trial.

```sh
tools/idf --board t5 -DBN_T5_PANEL=ON -DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=OFF -DBN_BOOK_RESPONSIVENESS=ON -DBN_TRACE_LEVEL=3 -DBN_REFRESH_TRIAL=baseline build
python tools/x4-responsiveness.py run COM6 --device t5 --case idle advance switch burst boundary --delay-us 120000 --out build/t5-control
```

Install the application before running the second command, and substitute the T5's port for COM6.
The refresh task reports completion before lowering the panel voltages.
Preparing another page can overlap power-down.
If the next refresh request arrives during power-down, its panel time includes the remaining wait.
Compare the refresh and `panel_power_on` spans in the timeline to see that delay.

### PaperS3 baseline

Follow the [PaperS3 panel instructions](papers3.md#the-panel) and watch the display while this firmware runs.
The PaperS3 has the T5's page layout and no light controls in the menu.
Install the application between commands and substitute the PaperS3's port for COM7.

```sh
tools/idf --board papers3 -DBN_PAPERS3_PANEL=ON -DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=OFF -DBN_BOOK_RESPONSIVENESS=ON -DBN_TRACE_LEVEL=3 -DBN_REFRESH_TRIAL=baseline build
python tools/x4-responsiveness.py run COM7 --device papers3 --case idle advance switch burst boundary --delay-us 120000 --out build/papers3-control
```

As on the T5, `books` and `both` try fast book selection without a queued turn wait.
Compare the final book selection, since the two readers take different numbers of presses to reach Books.
Inspect the illustrated page for residual menu text and compare it with the baseline.
The PaperS3 switches off the high voltages before reporting the refresh complete.

## What runs on the device

Only this build replaces physical input with timed events.
A USB reset opens a command window before the reader starts.
After `BN-RESP ready`, the host sends a line such as `BN-RESP cold reverse 50000` ending in LF.
No command leaves the device idle.
A cold request clears the first book's bundle, counts, and pictures, plus the second book's for a switch.
Identical copies share pictures.
A warm request reuses existing caches.
Both start with fresh test settings and positions except for the paired wake check.

The reader opens the cover and turns to the start of the first text chapter.
An ESP timer task checks deadlines every millisecond and timestamps events when it generates them, independently of the application loop.
The delay in microseconds selects a point up to 250,000 microseconds after arming.
Cold interruption scenarios arm when the background importer is active.
Warm scenarios and the idle baseline arm when the page is ready and the reader is idle.
Each tap lasts 20 ms.
The firmware reports its largest timer delay separately from [application dispatch](turn-timing.md).

| Scenario | Action and expected result |
| --- | --- |
| `idle` | Turn forward from the settled text page. |
| `forward` | Turn forward while importing and wait for the importer to finish or resume. |
| `reverse` | Advance once more before arming, then return to the first text page. |
| `burst` | Press Down twice and Up twice at 40 ms intervals, ending where the burst began. |
| `switch` | Open the menu, select Books, then choose the second book. |
| `reflow` | Open Text through the menu, decrease the size, and return to the same text. |
| `sleep` | Hold Power and verify the saved position on the next boot. |

For menu scenarios the opening press is the interruption.
Subsequent choices wait for the screen to settle.
The test does not include the physical button's debounce time.

## Running and replaying the suite

Build the host decoder and install pyserial in your Python environment.
Use the port for the registered X4, substituting its name for COM3.
Each live run needs a new output directory.

```sh
cmake --preset host-release
cmake --build --preset host-release --target bn-trace
python tools/x4-responsiveness.py run COM3 --out build/responses
python tools/x4-responsiveness.py check build/responses
```

The runner resets the reader for each trial and pairs a cold trial with a warm one at 50, 120, and 200 ms.
Use `--case reverse burst`, `--delay-us 50000`, `--repeat 5`, or `--state cold` to change the plan.
Use `--state warm` only after priming the corresponding books.
The runner checks that the requested bundles were present or missing.
A warm bundle can still have chapters left to import.
Use `--decoder PATH` with either command to select a different host build.

The directory contains the plan, one subdirectory per reset, a Markdown report, and a JSON summary.
Each capture includes the serial bytes, the selected boot, the decoded timeline and text, decoder diagnostics, slow turns, and heap transitions.
The check command rebuilds the report from captured boots without opening a port.
A failed trial stops the run and leaves its evidence on disk.
Missing presses, unexpected page sequences, lost trace records, and incomplete memory recovery invalidate a trial.
The test firmware samples trace and stream losses at completion, or before arming sleep, so a warm run can finish before the first five-second metrics report.
The fixed page offsets are specific to the fixture, fonts, settings, and layout.

## Queued page turns

The navigation cases are opt-in so earlier run plans and the default seven scenarios still work.
Use the same two books, fonts, and settings as above.

```sh
python tools/x4-responsiveness.py run COM9 --case advance retreat rock paced boundary cover --delay-us 120000 --out build/turns
python tools/x4-responsiveness.py check build/turns
```

| Case | Presses and expected result |
| --- | --- |
| `advance` | Down reaches the last text page in chapter 2 after five presses on the T5, PaperS3, or either A4, or six on the other readers. |
| `retreat` | Visit each page first, then press Up from rest the same number of times to return to the first. |
| `rock` | Down, Up, Down, Up at 40 ms intervals return to the first text page. |
| `paced` | The same presses at 300 ms intervals. On the X4 the last pair cancels while the first return refresh is running. |
| `boundary` | One more Down than `advance` reaches chapter 3, which may need a foreground import. |
| `follow` | Down, Up, then Down 30 ms after the return page is shown. Checks the cost of preparing the next page after a reversal. |
| `cover` | Down, Up, Up returns to the illustrated cover and checks that its picture came from the cache. |

Each case checks every dispatch, the intervening pages, and the final position.
On the X4 only the last press of `retreat` has its own refresh.
Faster panels can show more intermediate pages.
Each shown page must match the position reached by the presses up to that point.
When the last pair cancels, the sequence ends at the last shown marker and the report leaves the final press time blank.
The JSON records the actual intervals between inputs.
The firmware samples the panel wait at the end of each loop turn.
The report counts a wait as ending in power-off when the hardware starts powering down during that interval.
A power-off later in the trace can belong to the final page.
Refreshes include the preparation notice when the reader logs one, and exclude the gray pass.

## Layout during refresh

On the T5 and PaperS3, the reader can lay out the next page throughout a refresh, and the report shows how often it does and how many rows are late.
Use a warm book after the baseline and keep watching the screen during the test.

```sh
python tools/x4-responsiveness.py run COM7 --device papers3 --state warm --delay-us 120000 --case burst follow paced advance --out build/layout
```

The report pairs each refresh after the start marker with its late-row count and the time spent laying out the next page during that refresh.
At the end of a chapter there may be no next page to lay out.
A row counts as late when starting the next transfer and preparing row data runs past its deadline.
Level 3 traces with row timing show the sum and maximum of these overruns in microseconds and the number of rows in each range.
The first maximum identifies a zero-based frame across all phases and a zero-based driven row within that frame.
The offset runs from refresh start to the end of that row's work.
The last column tells whether speculative layout was running at that instant.
This measurement cannot establish what caused a miss or how long the electrical pulse lasted.
Compare runs of the same binary, since instrumentation can affect the timing.
In `burst` and `follow`, look at the second refresh to see how often layout ran while turning back.
Check the screen separately for uneven shading or residual text.

## Workspace under pressure

Use `--pressure` on the X4 or X3 with the responsiveness firmware to exercise the [reader workspace](import-memory.md) and the [flash mapping pool](fonts.md#fonts-on-a-device).

```sh
python tools/x4-responsiveness.py run COM3 --pressure --delay-us 120000 --out build/pressure
python tools/x4-responsiveness.py check build/pressure
```

The host appends ` pressure` to each request, including the wake request.
After the reader reserves its workspace and before the first book opens, the workload allocates 48 blocks of 20 bytes and releases every other block.
It holds the remaining 24 until reset.
This puts small live allocations on the heap during normal use.
It does not control the addresses the allocator chooses or simulate a failed reservation.

A pressure trial requires a workspace reservation, a successful EPUB directory check for each fixture, and no rejected heap requests or failed importer allocations.
The runner reads the decoded serial text as well as the timeline because the allocator reports individual failures directly to the console.
It rejects any reported flash mapping pool refusal.
Each trial needs a pool sample except the short wake boot, which can finish before the first periodic metrics report.
On the T5, PaperS3, Metalio E-Ink 4, and both A4s, the importer can pause beside the reader in PSRAM.
A pause can leave page memory in place, so there may be no restoration time.
The runner checks the heap and PSRAM summaries separately and rejects any incomplete restoration.
These devices do not have the C3 mapping pool, so the runner rejects `--pressure` for them.

The plan preserves pressure mode for replay, and the report lists the reserved bytes, held blocks, and checks for each boot.
Regular runs still report recovered allocation failures so that comparisons with older firmware remain possible.

## Reading the results

Compare the first measured action after setup across trials.
A cold interruption marked `overlap` arrived inside a traced background import step.
A `gap` landed outside such a step even if the importer was still active.
The activity column identifies the shortest overlapping operation.
Dispatch measures queue time, preparation runs from dispatch to refresh, and panel time runs from refresh to the shown marker.
Refresh and shown times are cumulative from the input timestamp.
For multi-press trials, `last_shown` runs from the final press to its shown marker and `sequence` runs from the opening press to that same marker.
Shown uses the reader's existing marker and does not measure later grayscale work or optical changes.

For a switch, the report splits the last book selection through the first page shown.
The JSON field `book_switch.times_us` counts each microsecond once.
Layout includes seeking and loading page counts.
Pictures includes checking the cache or making the picture.
Write includes reading cached rows from the card during the first picture pass.
Other covers gaps between the measured operations.
The second table shows nested JPEG stages (rounded to whole milliseconds by the viewer) and SD reads during Write.
The report flags a picture that the viewer could not place.
An unreported picture source does not establish a cache hit.
Compare trials with the same picture source and check the refresh mode.

For a burst, the final Up has its own table in the report and a `reversal` object in the JSON.
Dispatch ends when the application receives Up.
Forward left measures the remaining wait for the first Down's shown marker.
From then until the return refresh begins, the report separates panel power-off, restoring the old plane, page layout, drawing, and writing the return picture.
A whole picture pass includes its strip writes.
If spans overlap, the earlier span gets the shared time.
On the T5 and PaperS3, the Power off column counts only the wait after the return refresh request.
The Return refresh column excludes that wait, so concurrent power-down leaves layout and drawing visible in the table.
Other includes gaps and work outside these spans.
Return refresh ends at the return page's shown marker.
The columns add up to the final action time before rounding.

The JSON retains each dispatch, including menu actions and burst inputs without a separate timed refresh.
A missing display timing for a middle input does not by itself show that the input was lost.
Cancellation and memory restoration times start at the opening action, including any later actions in a burst.
Abandoned pieces count traced import pieces in the last cancelled attempt, which may still have been opening the chapter.
Allocation failures count failed importer allocations, including retries that later succeeded.
Heap statistics and maximum timer lateness include setup.
The percentiles describe this sample and are not performance thresholds.

## Sleep and resume

The sleep trial measures from the generated Power hold, 600 ms after the press.
The cold trial requires an abandoned import and both trials require a saved position and a completed sleep span.
The trace ends before a normal completion marker, so this trial has no maximum timer lateness.
Leave USB connected throughout the sleep and restart pair.
On the T5 and PaperS3, the injected hold exercises the reader's sleep path even though the physical key only wakes the board.
When USB keeps either reader powered, the runner checks for its announced software restart and decodes only the preceding boot.
After checking sleep, the runner resets the reader and sends `BN-RESP warm wake 0` without clearing the test settings or position.
It verifies that the reader read the saved place and displayed the same book and text on its first page.
The nested `wake` directory contains that boot.
The wake page timestamp comes from the firmware clock and includes startup through the page log.
This checks persistence across a USB reset and leaves physical wake and battery behavior untested.
