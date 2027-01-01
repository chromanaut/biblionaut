# Summarizing page memory

The book viewer lends its page memory to the importer, then restores it.
`bn-trace --memory-summary` compares the free memory before and after each loan, from a [level 3 device capture](memory-transitions.md):

```sh
bn-trace cycle.bin --memory-summary            # a saved capture
bn-trace --memory-summary --save cycle.bin     # a live run
```

The report replaces the list of events.
Add `--summary` for timing tables, or `--out cycle.json` for the timeline.

## Reading the report

The tool reports the internal RAM (`heap`) and the PSRAM (`psram`) separately.
It prints one line per heap for each successful restoration that has a matching release:

- `restored_us` is the time of the restoration, in microseconds since the boot.
- `free` and `largest` are the free bytes and the largest free block after the restoration.
- `free_delta` and `largest_delta` subtract the values just before the release, so a negative number means that less memory is free.

If the viewer releases the page memory and then the panel's memory, both steps share the first baseline.

The last line for each boot and heap gives the totals:

- `samples` counts the valid readings.
- `min_free` and `min_largest` are the smallest values in those readings.
  `low` is the lowest free space that the system recorded since the boot.
- `restored` counts the successful restorations, including those without a baseline.
- `allocation_failures` counts each failed attempt, so a failure and its failed retry count twice.
  The same failure can appear under both heaps.
- `restore_failures` counts the failures to restore the page memory.
- `unpaired` counts the releases without a known outcome, and the restorations without a baseline.

A new boot, a loss of trace records, or a malformed reading can break a pair.
The stream can also lose a whole message without a mark, so check the loss counters before you trust a difference.
The desktop has no heap to measure, so for a desktop capture the tool reports that it found no samples.

One negative difference does not prove a leak, because pictures allocate memory on demand.
Compare repeated visits to the same book and page, after the first few.
