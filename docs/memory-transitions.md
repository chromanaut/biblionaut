# Measuring page memory on the X4

On the X4 and the X3, the book viewer lends its page memory to the importer, and restores it for the next page.
Use this procedure to check that the viewer can do so repeatedly without losing memory.

Only a device can measure its heap, because the desktop has no heap probe.
The unit tests cover the rest: they supply known values to check the reports, and make allocations fail to check the recovery.

## Capture a run

1. Build the firmware with `tools/idf -DBN_BOOK_VIEWER=ON -DBN_TRACE_LEVEL=3 build`, and follow the [X4 setup](building.md#install-the-reader-on-an-x4-or-x3).
2. Build the matching host tool with `cmake --build --preset host-release --target bn-trace`.
3. Record the device with `bn-trace --save cycle.bin`, and stop with Ctrl-C.
   Add `--no-reset` to attach to a running device.
4. Write the timeline with `bn-trace cycle.bin --out cycle.json`.
5. Compare releases with restorations with [`bn-trace cycle.bin --memory-summary`](trace-memory.md).

Keep the capture together with the firmware revision, and with a note of the device, card, fonts, settings, and books.
Set the firmware build back to `-DBN_TRACE_LEVEL=2` afterward.

Each `book: memory` line gives the point, the heap (`heap` or `psram`), and three byte counts.
`free` is the total that is free, `largest` is the largest free block, and `low` is the fewest free bytes since the boot.
Each heap has its own line.
A missing line can mean that the device lacks that heap, or that the stream lost data, so check the decoder's warnings and the `trace_dropped` and `stream_lost` metrics.

| Point | When the viewer samples |
| --- | --- |
| `before_allocate`, `allocated`, `allocate_failed` | Around the first allocation of the page buffers |
| `open_book` | When it opens a book, after it clears the previous book's pictures |
| `before_release_pages`, `after_release_pages` | Around the release of the layout, drawing, and picture memory |
| `importer_allocated`, `importer_failed` | After the first attempt to allocate the importer |
| `before_release_all`, `after_release_all` | Around the release of the panel's memory and the memory for bitmaps too |
| `retry_failed` | If the importer still did not fit |
| `before_restore`, `restored`, `restore_failed` | Around the restoration, after an import ends or is canceled |
| `before_sleep` | After it stops an import ahead, and before it saves the place and draws the sleep screen |

## Repeat the same work

1. Prepare a test card with a short text book and a large illustrated EPUB with several chapters that the viewer has not imported.
   Keep a copy of this card for another run, and note the pages and chapter boundaries that you use.
2. Open the short book, turn ten pages forward and back, then switch to the large book.
   Open a page with pictures, and wait for a metrics report.
3. Request a chapter that the viewer has not imported, and turn back while it imports.
   Check the log for the cancellation, and check that the old page still turns.
   Request the chapter again, wait until it opens, and turn another page.
4. Wait on a page until an import ahead starts, then switch books.
   Check the log to see whether the switch interrupted the import.
   Use new chapters as the bundle fills.
5. Repeat the switches and turns for twenty cycles in one boot.
   For each cycle, record the point, the heap, the three byte counts, the failures, and the page reached.
   Mark the chapters that were already imported.
6. Request sleep during an import, wake the device, and check the saved place.
   Record each boot as a separate run.

## Read the result

Compare the same page in the same cache state, after the first few cycles.

- The blocks of the [reader workspace](import-memory.md) stay allocated from startup, so a release inside them does not raise the heap's free total.
- The viewer allocates picture buffers again only when a page needs them, so compare the next illustrated page as well as `restored`.
- Investigate a largest block that keeps shrinking, even if the free total recovers.
- Within one boot, `low` can only fall.
- Check every allocation failure against the recovery that followed and the next page shown.

A sample walks the heap, which takes time.
The `viewer_memory` span includes the samples and the sending of the lines.
Allow for this time when you read [turn times](turn-timing.md), and repeat the run at level 2 for a baseline without samples.
