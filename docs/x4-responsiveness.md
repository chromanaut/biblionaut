# Measuring reader responsiveness

`tools/x4-responsiveness.py` measures how quickly a device answers a press, above all while it is importing a chapter.
It works with a special firmware that replaces the physical buttons with timed events.
The script resets the device for each trial, sends one request over USB, captures the [diagnostic stream](diagnostics.md), and checks and times what the device did.
In spite of its name, the script supports every board that Biblionaut runs on.

## Preparing the card and the firmware

Use a dedicated test card, because a *cold* trial deletes the files that the firmware made from the test books.
A *warm* trial keeps those files.
The first two visible EPUBs in `/books` must be copies of these books, and the firmware checks their names and sizes:

| Name on the card | Copy of |
| --- | --- |
| `01a.epub` | `corpus/gutenberg/pg11-images-3.epub` |
| `01b.epub` | `corpus/gutenberg/pg28885-images-3.epub` |

Use the default Noto fonts and margins, because the script expects fixed page positions.
The test firmware stores reading positions, statistics, settings, and the library index in `test-places`, `test-stats`, `test-settings`, and `test-library` under `/.biblionaut`.
It shares bundles, page counts, and picture caches with the reader.

Follow the [X4 installation instructions](building.md#install-the-reader-on-an-x4-or-x3) for the toolchain and the fonts.
This command replaces the firmware on the X4:

```sh
tools/idf --device x4 -DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=OFF -DBN_BOOK_RESPONSIVENESS=ON -DBN_TRACE_LEVEL=3 build flash
```

## Running and replaying the suite

Install pyserial in your Python environment, build the decoder, and run the script with the device's port in place of COM3.
Each run needs a new output folder.

```sh
cmake --preset host-release
cmake --build --preset host-release --target bn-trace
python tools/x4-responsiveness.py run COM3 --out build/responses
python tools/x4-responsiveness.py check build/responses
```

`check` rebuilds the report from the saved captures without a device.

By default, the script runs each [scenario](#trials-on-the-device) cold and warm, with three different delays before the first press.
To change this plan, use `--case`, `--state`, `--delay-us`, and `--repeat`, such as `--case reverse burst --state cold --delay-us 50000 --repeat 5`.
Before you use `--state warm` alone, open the books once so that their [bundles](bundle.md) exist.
A warm bundle can still have chapters to import.
`--decoder PATH` selects another build of `bn-trace`.

The output folder holds the plan, `report.md`, `summary.json`, and a folder for each reset with the serial bytes, the timeline, the slow turns, and the heap samples.
A failed trial stops the run and leaves its files for you to inspect.
A trial fails if a press is missing, if the pages come in an unexpected order, or if the trace lost records.
It also fails if the viewer released its [page memory](import-memory.md) for an import and did not restore it.

## Trials on the device

After a USB reset, the firmware waits briefly for a request before the application starts.
It prints `BN-RESP ready`, and the script answers with a line such as `BN-RESP cold reverse 50000`.
Without a valid request, no trial runs.

- A cold request deletes the first book's bundle, page counts, and pictures, and the second book's too for `switch`.
  A cold switch also clears the test index so the library lists the open book first and sorts the rest by file name.
- A warm request keeps the caches and the test index.
- Both requests delete the test settings and the places, except for the wake check after a sleep trial.

The application then opens the cover and turns to the first text page, in chapter 2.
A timer task generates the presses, independently of the application's loop, and records the time of each.
In a cold trial that interrupts an import, the delay begins while the viewer is importing ahead.
In the other trials, it begins when the application is idle.
If the timer task runs late, the report shows its largest delay as `late`, separately from the time that a press [waits in the application's queue](turn-timing.md).

On devices with PSRAM, the importer can still index headings or look for work after it commits a chapter.
If the trace shows that the importer finished the last requested chapter before the press, the report groups the step under `after import`.
The JSON field `completed_chapter` gives its chapter number.
The press may leave the import running.

The presses are logical buttons, even on a touch device.
The trial therefore leaves out the debouncing of a button and the sampling of the touch panel.

| Scenario | Action and expected result |
| --- | --- |
| `idle` | Turn forward from an idle text page. |
| `forward` | Turn forward during an import, and wait for the importer to finish. |
| `reverse` | Turn forward once before the trial, then return to the first text page. |
| `burst` | Press Down twice and Up twice at 40 ms intervals, and end on the first text page. |
| `switch` | Open the menu, go to the library, and choose the second book. The firmware checks that the selection is `01b.epub` before it confirms. |
| `reflow` | Open Text in the menu, decrease the size, and return to the same text. |
| `sleep` | Hold Power, and check the saved place at the next boot. |

In `switch` and `reflow`, the delay applies to the first press.
The firmware sends each later press when the screen is idle.
In `switch`, it chooses Library in the menu.
The firmware treats every board as a device with a row of buttons, because only on such a device does a button choose an item of the menu ([The mark](menus.md#the-mark)).

## Queued page turns

These cases are not in the default suite, so name them:

```sh
python tools/x4-responsiveness.py run COM9 --case advance retreat rock paced boundary cover --delay-us 120000 --out build/turns
```

| Case | Presses and expected result |
| --- | --- |
| `advance` | Press Down until the last text page of chapter 2. |
| `retreat` | Visit each of those pages first, then press Up the same number of times. |
| `rock` | Press Down, Up, Down, and Up at 40 ms intervals, and return to the first text page. |
| `paced` | The same presses at 300 ms intervals. On the X4, the last two presses cancel each other while the panel still refreshes for the first return. |
| `boundary` | Press Down once more than `advance`, to reach chapter 3, which may need a foreground import. |
| `follow` | Press Down and Up, then Down 30 ms after the panel shows the return page, to time the preparation after a reversal. |
| `cover` | Press Down, Up, and Up to return to the cover, whose picture must come from the cache. |

The firmware chooses the number of presses from the panel's size, because the chapter fills a different number of pages on each panel.
A faster panel can show more of the intermediate pages.
Each page shown must match the position that the presses up to that point reach.
If the last two presses cancel each other, the report has no time for the final press.

If another page turn is queued, some panels keep their drive voltages on for a short time, so that the next refresh starts sooner (`core::Display::HurryForTurn()`).
The firmware checks for this wait once in each turn of the loop.
The report counts a wait as ending in power-off if the panel began to power down during the wait.

The report also lists the refreshes, including the refresh for a notice before an import.
The list leaves out the [gray pass](panel-and-buttons.md#grays), which adds the grays to a page after its refresh.

## Comparing devices

Build the firmware for the board and name the device to the script:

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

The firmware announces its board, device profile, and refresh policy.
The script checks the board and the profile before it sends a request that deletes anything, and records the policy in the report.
The A4 and the A4 Lite run the same firmware, which chooses between their two profiles by whether it detects a front light.
One report cannot mix profiles, refresh policies, or [job modes](#comparing-jobs).

The Metalio E-Ink 4 Plus needs its [panel instructions](metalio4plus.md#the-panel): watch the display throughout.
This device always keeps its ordinary refresh policy.
The script rejects `sleep` for it, because only its physical key wakes it, even on USB power.
The expected pages and cover size for this device come from a desktop run at its panel's size.

### Comparing refresh policies

A fast refresh takes less time than a half refresh, but it can leave [traces of the previous page](panel-and-buttons.md#ghosts).
`BN_REFRESH_TRIAL` builds a firmware with one of these policies:

| Value | Wait for a queued turn | Fast refresh after a switch to another book |
| --- | --- | --- |
| `baseline` | No | No |
| `turns` | Yes | No |
| `books` | No | Yes |
| `both` | Yes | Yes |
| Empty | The device's default | The device's default |

Only the X4 enables both by default.
Its default also uses a fast refresh when the reader turns to a page of another chapter.
No trial policy does that, so the report calls the X4's own policy `default`.
To measure what that fast refresh saves, compare the `boundary` case between an empty value and `both`.

For example, build the baseline for the Metalio E-Ink 4, install it with the [board instructions](building.md#other-boards), and run the cases.
Then repeat with `-DBN_REFRESH_TRIAL=both`, a new output folder, and the same card, fonts, and delay.

```sh
tools/idf --board metalio4 -DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=OFF -DBN_BOOK_RESPONSIVENESS=ON -DBN_TRACE_LEVEL=3 -DBN_REFRESH_TRIAL=baseline build
python tools/x4-responsiveness.py run COM9 --device metalio4 --case burst advance boundary switch --delay-us 120000 --out build/metalio-control
```

Compare the refreshes, pictures, power-offs, and final times in the two reports.
Before you change a default, look at the panel for traces of the library on the page, and check the idle power of each device.
Clear the cached value with `-DBN_REFRESH_TRIAL=` when you return to ordinary firmware.

### T5 baseline

Follow the [T5 panel instructions](t5.md#the-panel), use the VCOM value of that panel, and watch the panel while this firmware runs.
Install the firmware before you run the script.

```sh
tools/idf --board t5 -DBN_T5_PANEL=ON -DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=OFF -DBN_BOOK_RESPONSIVENESS=ON -DBN_TRACE_LEVEL=3 -DBN_REFRESH_TRIAL=baseline build
python tools/x4-responsiveness.py run COM6 --device t5 --case idle advance switch burst boundary --delay-us 120000 --out build/t5-control
```

To measure the fast refresh after the choice of a book, repeat `switch` with `-DBN_REFRESH_TRIAL=books`.
The T5 cannot wait for a queued turn, so `both` equals `books`.
A fast refresh would show the chosen book about a quarter of a second sooner, but it leaves visible traces of the library on an illustrated page.
The default therefore keeps the half refresh.

The refresh task reports that a refresh is complete before it lowers the panel's voltages, so the preparation of the next page can overlap the power-down.
If the next refresh arrives during the power-down, its panel time includes the rest of the wait.
Compare the refresh and `panel_power_on` spans on the timeline to see that delay.

### PaperS3 baseline

Follow the [PaperS3 panel instructions](papers3.md#the-panel), and watch the display while this firmware runs.
Install the firmware before you run the script.

```sh
tools/idf --board papers3 -DBN_PAPERS3_PANEL=ON -DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=OFF -DBN_BOOK_RESPONSIVENESS=ON -DBN_TRACE_LEVEL=3 -DBN_REFRESH_TRIAL=baseline build
python tools/x4-responsiveness.py run COM7 --device papers3 --case idle advance switch burst boundary --delay-us 120000 --out build/papers3-control
```

As on the T5, `books` and `both` enable only the fast refresh for a chosen book.
Look for traces of the menu on the illustrated page, and compare the page with the baseline.
The PaperS3 switches off the high voltages before it reports that the refresh is complete.

## Comparing jobs

On a board with a second core, the picture and import jobs can run on a [worker](architecture.md#the-job-executor).
Build each mode in its own folder, for the same board, refresh policy, card, and books:

| Mode | `BN_PICTURE_JOBS` | `BN_IMPORT_JOBS` |
| --- | --- | --- |
| `serial` | OFF | OFF |
| `picture` | ON | OFF |
| `import` | OFF | ON |
| `both` | ON | ON |

The X4 and the X3 support only `serial`.
`--expect-jobs MODE` makes the script reject a firmware in another mode before it deletes a cache.
Change the order of the builds between repetitions, and pair cold with warm trials in each build.

The firmware rejects a trial if its worker did not start.
For each boot, the script checks that the worker had unused stack space, and that the worker ran no job of a kind that the mode disables.
A kind that the mode enables may have no jobs, for example if the picture comes from the cache.

Use the [job spans](turn-timing.md#job-spans) to see what ran on the worker and how long a cancellation took.
The report's scheduling table covers each whole boot, including the setup, but its table of actions begins after the setup.
Compare input latency, late panel rows, canceled work, and the lowest free stack together.
Compare only trials with the same pages and the same cache state.
The stream does not measure energy.

## Layout during refresh

On the T5, the PaperS3, and the Metalio E-Ink 4 Plus, the processor drives each row of the panel, and the viewer can lay out the next page during a refresh.
The report shows how much layout ran during each refresh, and how many rows were late.
Use a warm book after the baseline, and watch the screen during the test.

```sh
python tools/x4-responsiveness.py run COM7 --device papers3 --state warm --delay-us 120000 --case burst follow paced advance --out build/layout
```

A row is late if the processor passes the row's deadline before it has started the transfer of the next row and prepared the data of the row after that.
The report gives the sum and the maximum of these delays, and the number of rows in each range.
For the first row with the maximum delay, it also gives:

- the frame, counted from zero across all phases of the refresh, and the driven row, counted from zero in that frame;
- the time from the start of the refresh to the end of that row's work;
- whether the viewer was laying out a page at that moment.

The report does not show what caused a delay, or how long the electrical pulse lasted.
Compare runs of the same build, because the measurement itself can change the timing.
In `burst` and `follow`, the second refresh shows whether layout ran during the turn back.
At the end of a chapter, there may be no next page to lay out.
Check the screen for uneven shading and traces of old text.

## Workspace under pressure

On the X4 and the X3, `--pressure` tests the [reader workspace](import-memory.md) and the [flash mapping pool](fonts.md#fonts-on-a-device) with a fragmented heap:

```sh
python tools/x4-responsiveness.py run COM3 --pressure --delay-us 120000 --out build/pressure
```

After the viewer reserves its workspace, and before the first book opens, the firmware allocates 48 blocks of 20 bytes and frees every other one.
It keeps the remaining 24 until the reset.
It cannot choose the addresses of the blocks, and it does not simulate a failed reservation.

A pressure trial fails if the heap rejects any request, if the importer cannot allocate its memory, if the mapping pool refuses a request, or if the viewer did not verify the directory of each EPUB.
An ordinary trial only reports an allocation failure that the viewer recovered from.
The other devices have no mapping pool, so the script rejects `--pressure` for them.

## Reading the results

Use the [storage timings](turn-timing.md#storage-calls) to see whether a read began before or after a press.
Match the timestamp and button to the action in `summary.json` because the scheduling table includes setup presses.

The *shown marker* is the end of a `press_to_shown` span, when the page is on the panel in black and white.
It leaves out any later gray pass, and the time that the ink takes to settle.

The first table covers the first press after the setup:

- `dispatch` is the time that the press waited in the queue.
- `prepare` runs from the dispatch to the refresh, and `panel` from the refresh to the shown marker.
- `refresh` and `shown` are cumulative, from the time of the press.
- `last_shown` runs from the final press to its shown marker, and `sequence` from the first press to the last shown marker.
- `cancel` and `restore` run from the first press until the viewer cancels the import and restores its memory.

A cold trial is an `overlap` if the press arrived inside a step of the import ahead, and a `gap` otherwise.
The activity column names the shortest operation that was running.
For an abandoned import, the report counts the pieces of the last attempt.
Heap values and the timer's largest delay include the setup.
On a device with PSRAM, the importer does not always need the page memory, so the report may have no `restore` time.
The percentiles describe one sample.
They are not limits that a trial must meet.

A press inside a burst or a menu may have no refresh of its own, even though the device handled the press.
`summary.json` keeps the dispatch of every press.

For `switch`, a second table divides the time from the final choice to the new book's first page:

- Layout includes the search for the page and the loading of page counts.
- Pictures includes the check of the cache, or the decoding of a JPEG.
- Write includes the reading of cached rows from the card.
- Other is the time that no measured operation covers.

Compare only trials with the same source for the picture and the same refresh.
If the source is `unreported`, do not assume that the picture came from the cache.

For `burst`, another table divides the time of the final Up:

- Forward left is the rest of the wait for the page that the first Down requested.
- Power off, Old plane, Layout, Draw, and Write are the work before the return refresh.
  Old plane is the write of the page that the panel shows into the controller's [old-image plane](panel-and-buttons.md#the-panels-two-planes).
  On the boards whose processor drives the panel, Power off is only the part of the power-down that delays the return refresh.
- Return refresh ends at the return page's shown marker.

Both tables count each microsecond once, and give shared time to the earlier span.
The columns therefore add up to the total, before rounding.

## Sleep and resume

A sleep trial measures from the moment when the Power press counts as a hold (`core::kHoldUs`).
Leave USB connected for the whole trial.

The trial requires a saved place and a completed sleep span, and a cold trial also requires an abandoned import.
The trace ends at the sleep, so this trial has no value for the timer's largest delay.
The T5 and the PaperS3 restart after a sleep request while USB powers them.
The script checks for that restart, and decodes only the boot before it.

The script then resets the device and sends `BN-RESP warm wake 0`, which keeps the test settings and the place.
It checks that the firmware read the saved place and showed the same page of the same book.
The `wake` folder inside the trial holds this boot.
The time of the wake page comes from the firmware's clock, and includes the startup.
This trial shows that the place survives a reset over USB.
It does not test a wake by the physical button, or sleep on battery power.
