# Measuring desktop reading workloads

Use `tools/reader-workloads.py` to exercise the reader on [real books](real-books.md) and find work worth investigating on a device.
It runs the desktop application headlessly, decodes each diagnostic stream with `bn-trace`, and checks what the reader actually showed.

## Run the suite

From the repository root, use the [release host build](building.md#host-build) with the default fonts and [trace level 3](turn-timing.md).

```sh
cmake --preset host-release -DBN_TRACE_LEVEL=3
cmake --build --preset host-release --target biblionaut-desktop bn-trace raster-fonts
python tools/reader-workloads.py --repeat 3 --out build/workloads-baseline
```

Use `--tools` to select another configured build directory.
At level 3 the desktop trace buffer holds 1,024 records to cover bursts of title and cover lookups on a fast filesystem.
The firmware retains its 256 records.
Lost records invalidate a run on either platform.
Return to `-DBN_TRACE_LEVEL=2` when configuring this build for ordinary use.
The output directory must be new.
Without `--out`, the script makes a unique directory under the build.
It prints each run name and the path to the finished report.

One pass takes about half a minute plus startup and decoding.
To repeat just the two workloads that depend most on when a press arrives, run this command.

```sh
python tools/reader-workloads.py --scenario burst --scenario ahead --repeat 3
```

## Comparing jobs

Run `python tools/reader-workloads.py --jobs all --repeat 4 --out build/jobs` to rotate the serial, picture, import, and combined modes through each position in the order.
Use `--jobs serial` (the default), `picture`, `import`, or `both` to select one mode.
Each mode gets a new card, including its own pair of cold and warm picture runs.
The simulated X4 supplies screen geometry and memory settings.
The optional worker runs on a host thread, which a physical X4 cannot do.

Compare the same case and boot across runs.
The [scheduling table](turn-timing.md#slices-and-jobs) shows observed work separately from the mode requested in `results.json`.
A worker can be enabled without an eligible batch, for example on a cache hit.
The script rejects work by a disabled or unidentified client.
When the corresponding client is enabled, it requires worker steps for the cold picture and for the import in the ahead case.
The script records timings, counts, and available memory samples by boot.
Check the sample counts before comparing percentiles.
The host does not model a device's card latency, contention with the panel task, or energy use.

### Library storage

The library workload requires all 24 titles to be read, a move down and back, and the first book to open.
Check `library_title_save` separately from the open book's required progress save.
A turn can also sync other files, including covers and imported chapters.

An optimized desktop pass in all four job modes recorded 39 syncs per run, both before and after giving each title update a turn.
The busiest turn went from 17 syncs to two or three across all files.
Each new run contained 24 title saves.
The log reported 21–22 ms for all titles before and 21–23 ms after, including time spent on covers.
These single passes on a local filesystem demonstrate the change in batching.
They do not predict elapsed time on a card.

## What each pass does

The script runs the cases one at a time on a simulated X4 with the display sped up tenfold.
It clears inherited `BN_*` settings for the child processes.
Each run uses a private temporary card with copies of the selected EPUBs.
A new pass starts over with empty caches.

| Scenario | Book | What the script checks |
| --- | --- | --- |
| `library` | Twelve pairs of the two *Alice* editions | List 24 books, move to the second row and back, and open the first book. |
| `reading` | Gutenberg *Alice* | Turn two pages forward and two back in the second chapter and save the starting place. |
| `burst` | The same *Alice* | Reverse direction with presses 40 ms apart, see forward movement and return to the starting page, and save it. |
| `ahead` | Standard Ebooks *Moby-Dick* | Observe background import and navigate to the next chapter and back. |
| `pictures` | Rackham's illustrated *Alice* | Open the same page twice, first decoding the JPEG and then reading a cached picture. |
| `reflow` | Gutenberg *Alice* | Change the face, size, and margin through the menu and redraw at the same place. |
| `switch` | Both editions of *Alice* | Return to the library, select the other book, and show its first page. |
| `sleep` | Gutenberg *Alice* | On simulated battery power, sleep and check the first page after wake against the saved place. |

The warm picture run copies the cold run's bundles, picture cache, and page counts to a fresh card.
Both runs open the book from the library without a saved position.
The difference includes all those caches and any host filesystem caching.
It cannot isolate JPEG decoding time.

## Reading the results

`report.md` lists [timing summaries](trace-summary.md) by boot, with links to each capture.
The turn percentiles include idle polling and startup.
The two press medians include opening a book and using menus.
For `reading` and `burst` a separate table lists just the responses within the chapter.
The viewer can skip an intermediate redraw during a burst.
A missing response contributes no timing sample.

The work table shows page counts, reuse of pages drawn ahead, imports, picture cache hits, and the largest exclusive contribution to the [longest slow turn](slow-turns.md).
For `ahead` it distinguishes an observed interruption from a run where the press missed the import.
Inspect `slow.txt` for the full breakdown and match its boot and start time to `timeline.json`.
Each run also keeps `trace.bin`, `summary.tsv`, `desktop.log`, and `decoder.log`.
`results.json` includes the scripts, host, book, and font checksums, version per boot, page positions, span statistics, and individual slow turns.

A missing expected outcome, trace loss, or inconsistent timing data fails the run.
The suite keeps the other results and exits with status 1 if any run failed.
If a script missed its target, inspect the timeline for a press that arrived before the preceding action finished.
The scripts use wall time and can behave differently on a busy host.
The synthetic CTest check `e2e.ReaderWorkloads` exercises the analysis without timing the application.

Compare repeated runs on the same host with the same build settings and inputs.
Timing values never set pass or fail thresholds.
The host filesystem and simulated panel have different costs from the device, and the desktop has no [device heap probe](memory-transitions.md).
Confirm suspected delays and memory pressure with a device capture.
