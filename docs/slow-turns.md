# Finding slow application turns

`bn-trace --slow-turns` lists the turns that took too long, and divides each turn's time among the operations inside it.
Capture a short run at [trace level 3](turn-timing.md), then choose a threshold:

```sh
bn-trace run.bin --slow-turns          # turns longer than 5 ms
bn-trace run.bin --slow-turns=20000    # turns longer than 20 ms
bn-trace run.bin --slow-turns=0        # every turn with a positive duration
```

The threshold is a whole number of microseconds, and a turn of exactly that length does not appear.

## Reading one line

```text
boot=1 start_us=5000 turn_us=6000 screen_us=5200 other_us=1200 hw/sd_read=1500 reader/viewer_page=3300
```

This turn took 6 ms, of which the screen used 5.2 ms.
The layout of a page took 3.3 ms, and the card reads inside it took another 1.5 ms.
No span covers the remaining 1.2 ms.
The named operations and `other_us` add up to the turn's duration.
`screen_us` overlaps them, so leave it out of the sum.

## How the tool assigns time

The application records a span when it ends, so each `app_turn` follows the spans of its turn.
The tool uses only the spans on the same task that lie entirely inside the turn.
It assigns each interval to the shortest active span, or to the first span that it received if two are equally long.
An inner call therefore gets its own time, and no interval counts twice.

The tool leaves out spans that do not show what occupied the loop:

- the latency of buttons and requests;
- the time that a job spends in the queue, and the wait for its result;
- the generic [slice spans](turn-timing.md#slices-and-jobs), which overlap the operation that ran the slice.

The time that the loop's task spends canceling a job counts as work.

The tool marks a line `incomplete` if the trace lost records, or if more spans arrived since the previous turn than the tool keeps.
That limit protects the host's memory when a live stream has no turn records.
Check the decoder's warnings and the loss counters too, because a lost turn record can hide a slow turn.

The report measures elapsed time, and cannot prove which operation caused a delay.
To investigate further, add `--out run.json`, and find the same boot and start time on the timeline.
The timeline also shows the work on other tasks, the refreshes that span several turns, and the time from a press to the page shown.
You can combine the report with [timing summaries](trace-summary.md) and [page memory reports](trace-memory.md).
