# Measuring page memory on the X4

Use this procedure to check whether the viewer can repeatedly lend memory to the importer and get back to a usable page.
It requires a device for heap measurements.
The desktop port has no heap probe.
The unit tests supply known values to check the reports and force allocation failure to check recovery.
The viewer tests also leave the drawer stopped after the finder restarts.
They check that a failed restore closes the book, preserves chapter commits, and prevents further drawing or a switch to the library.
Only host builds with tests include this failure control.

## Capture a run

Follow the [X4 setup](building.md#install-the-reader-on-an-x4-or-x3) with `tools/idf -DBN_BOOK_VIEWER=ON -DBN_TRACE_LEVEL=3 build`.
Build the matching host tool with `cmake --build --preset host-release --target bn-trace`.
Use `bn-trace --save cycle.bin` to record the device, then stop with Ctrl-C.
Use `--no-reset` to attach to a running device.
Decode with `bn-trace cycle.bin --out cycle.json`.
Run [`bn-trace cycle.bin --memory-summary`](trace-memory.md) to compare releases with restorations.
Keep the original capture with the firmware revision, device, card, fonts, settings, and book versions.

Each `book: memory` line identifies the point, the heap (`heap` or `psram`) and three byte counts.
`free` is the total now, `largest` the largest available block, and `low` the least free since boot.
Each available heap has its own line.
A missing line can mean that the port lacks that heap or the stream lost data.
Check the decoder warnings and the `trace_dropped` and `stream_lost` metrics.

| Point | When to compare |
| --- | --- |
| `before_allocate`, `allocated`, `allocate_failed` | Initial allocation of the page buffers after starting the desk |
| `open_book` | Opening a book after clearing pictures from the previous one |
| `before_release_pages`, `after_release_pages` | Lending the layout, drawing, and picture memory |
| `importer_allocated`, `importer_failed` | First attempt to allocate the importer |
| `before_release_all`, `after_release_all` | Giving up the panel storage and the memory for bitmaps too |
| `retry_failed` | The importer still did not fit |
| `before_restore`, `restored`, `restore_failed` | Taking back page memory after import or cancellation |
| `before_sleep` | After abandoning work ahead, before saving the place and drawing the sleep screen |

## Repeat the same work

1. Prepare a test card with a short text book and a large illustrated EPUB with several unimported chapters.
   Keep a copy of this starting card for another run.
   Record the pages and chapter boundaries used.
2. Open the short book, turn ten pages forward and back, then switch to the large book.
   Visit a page with pictures and wait for a metrics report.
3. Request an unimported chapter and reverse direction while it imports.
   Check the log for cancellation and verify that the old page can still turn.
   Request it again, wait for completion, and turn another page.
4. Leave the page still long enough for an import ahead to start, then switch books.
   Check the log to see whether the device actually interrupted an import.
   Use fresh chapters as the bundle fills.
5. Repeat the book switches and turns for twenty cycles in one boot.
   Record the cycle number, point, heap, free bytes, largest block, low-water mark, failures, and page reached.
   Mark cached chapters separately.
   Then request sleep during an import, wake the device, and check the saved place.
   Record each reboot as a new run.

Compare the same page and cache state after warm-up.
With the [reader workspace](import-memory.md), the three blocks stay allocated from startup through the import and restoration.
Releasing a buffer inside them makes room for another use of the block without increasing the heap's free total.
Picture buffers return on demand, so compare the next illustrated page as well as `restored`.
Investigate a shrinking largest block even if the total free recovers.
A low-water mark can only fall during one boot.
Check every allocation failure against the recovery path and the next page shown.

Walking a heap takes time.
The `viewer_memory` span includes the reads and sending the reports.
Inspect it when interpreting [turn times](turn-timing.md) and repeat the run at level 2 for a baseline without these probes.
Return the firmware build to `-DBN_TRACE_LEVEL=2` afterward.
