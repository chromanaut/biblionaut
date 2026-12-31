# Summarizing page memory

Use `bn-trace cycle.bin --memory-summary` on a [level 3 device capture](memory-transitions.md).
For a live run, use `bn-trace --memory-summary --save cycle.bin`.
Add `--summary` for timing tables or `--out cycle.json` for the timeline.
The report replaces the event listing.

## Reading the report

Each successful restoration with a matching release produces one line per heap.
`restored_us` gives the time since boot in microseconds.
`free` and `largest` give the bytes free and the largest free block after the viewer restores its page buffers.
`free_delta` and `largest_delta` subtract the values just before the release.
A negative delta means less space remains.
If the viewer releases the panel after releasing the pages, both steps share the first baseline.

For each boot and heap the last line reports the following values.

- `samples` counts valid readings.
- `min_free` and `min_largest` are the smallest values the viewer sampled.
  `low` is the lowest free space the system recorded since boot.
- `restored` counts successful restorations, including those without a baseline.
- `allocation_failures` counts failed attempts, so an initial failure and a failed retry count twice.
  `restore_failures` counts failures to reclaim the page buffers.
- `unpaired` counts releases without a known outcome and successful restorations without a baseline.

The tool keeps internal RAM and PSRAM separate.
The same failure can appear for both heaps.
A new boot, a trace loss marker, or a malformed reading can break a pair.
Check the loss counters before trusting the differences because the stream can lose whole messages.
The desktop reports that it has no samples when the capture has no readings.

Compare repeated visits to the same book and page after warm-up.
Pictures allocate storage on demand, so a single negative difference cannot establish a leak.
