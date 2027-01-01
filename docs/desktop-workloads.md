# Measuring desktop reading workloads

`tools/reader-workloads.py` runs scripted reading sessions on [real books](real-books.md), to find slow work that is worth measuring on a device.
It runs the desktop application without a window, decodes each diagnostic stream with `bn-trace`, and checks what the application showed.

The desktop's file system and simulated panel have different costs from a device's, and the desktop has no [heap probe](memory-transitions.md).
Confirm a suspected delay or lack of memory with a capture from a device.

## Running the suite

Use the [release host build](building.md#host-build) with the default fonts and [trace level 3](turn-timing.md):

```sh
cmake --preset host-release -DBN_TRACE_LEVEL=3
cmake --build --preset host-release --target biblionaut-desktop bn-trace raster-fonts
python tools/reader-workloads.py --repeat 3 --out build/workloads-baseline
```

- `--out` names a new folder.
  Without it, the script makes a folder in the build folder.
  The script prints the path of the report when it ends.
- `--tools` selects another build folder.
- `--scenario` runs only the named case, and you can give it several times.
  Repeat `burst` and `ahead` most often, because their results depend most on the time at which a press arrives.

Return to `-DBN_TRACE_LEVEL=2` before you use this build for anything else.

At level 3, the desktop keeps more trace records than the firmware does (`kTraceRecordCount`), because a fast file system produces bursts of title and cover lookups.
Lost records invalidate a run.

## Comparing jobs

```sh
python tools/reader-workloads.py --jobs all --repeat 4 --out build/jobs
```

`--jobs` selects which work runs on the optional worker: `serial` (none, the default), `picture`, `import`, or `both`.
`all` runs the four modes, and changes their order in each repetition so that each mode takes each position.
Each mode gets a new card.

The worker is a host thread.
A real X4 has no worker: the simulated X4 supplies the screen's size and the memory settings.
The desktop does not model a card's latency, contention with the panel's task, or energy use.

Compare the same case and boot across runs, and check the number of samples before you compare percentiles.
The [scheduling table](turn-timing.md#slices-and-jobs) shows the work that the worker did, and `results.json` shows the mode that you requested.
An enabled worker may have nothing to do, for example if a picture comes from the cache.
The script fails a run if the worker did a kind of work that is unknown or that the mode disables.
The cold picture run and the `ahead` case always have work for the worker.
The script therefore also fails them if their kind of work is enabled and the worker did none of it.

## The cases

The script runs one case at a time, on a simulated X4 whose panel runs ten times as fast as a real one.
It removes any `BN_*` setting from the environment.
Each run uses a temporary card with copies of the books and empty caches, except for the warm picture run.

| Scenario | Book | Actions in the run |
| --- | --- | --- |
| `library` | Twelve pairs of the two *Alice* editions | List the books, read every title, move to the second row and back, and open the first book. |
| `reading` | Gutenberg *Alice* | Turn two pages forward and two back in the second chapter, and save the starting place. |
| `burst` | The same *Alice* | Reverse direction with presses 40 ms apart, return to the starting page, and save it. |
| `ahead` | Standard Ebooks *Moby-Dick* | Start an import ahead, and go to the next chapter and back. |
| `pictures` | Rackham's illustrated *Alice* | Open the same page twice, first from the JPEG and then from the picture cache. |
| `reflow` | Gutenberg *Alice* | Change the face, size, and margin in the menu, and show the page again. |
| `switch` | Both editions of *Alice* | Return to the library, select the other book, and show its first page. |
| `sleep` | Gutenberg *Alice* | Sleep on simulated battery power, and wake at the saved place. |

The warm picture run starts with the cold run's bundles, picture cache, and page counts.
The difference between the two runs therefore includes all three, and the host's own file cache, so it does not measure the decoding of the JPEG alone.

In `library`, compare `library_title_save` separately from `library_save`, which saves the open book's progress.
The library saves each title in a separate turn, which limits the syncs in one turn.
Other files, such as covers and imported chapters, can still add syncs to a turn.

## Reading the results

The [file timings](turn-timing.md#storage-calls) show when the desktop opens files and which calls overlap a queued press.

`report.md` has a [timing summary](trace-summary.md) for each boot, with links to the captures:

- The turn percentiles include idle turns and startup.
- The two press medians include the opening of a book and the use of menus.
  For `reading` and `burst`, a separate table lists only the responses within the chapter.
- The viewer can skip a page during a burst, and a skipped page has no timing.

The table of work counts the pages shown, the pages drawn ahead, the imports, and the pictures from the cache.
It also names the operation that took the most time in the [longest slow turn](slow-turns.md).
For `ahead`, it also shows whether the press interrupted an import.
For the details, read `slow.txt`, and find the same boot and start time in `timeline.json`.
Each run also keeps `trace.bin`, `summary.tsv`, `desktop.log`, and `decoder.log`.
`results.json` holds all of the results, with the checksums of the books and fonts.

A run fails if the application does not reach the expected result, if the trace lost records, or if the timing data is inconsistent.
The script keeps the other results, and exits with status 1.
It never fails a run for being slow.
Compare repeated runs on the same host, with the same build settings and books.

The input scripts use wall time, so a busy host can change what happens.
If a case misses its result, look on the timeline for a press that arrived before the previous action finished.

The CTest check `e2e.ReaderWorkloads` tests the analysis on made-up data, and does not time the application.
