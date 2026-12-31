# Finding slow application turns

Capture a short run at [trace level 3](turn-timing.md).
Run `bn-trace run.bin --slow-turns` to list turns longer than 5 ms.
Use `--slow-turns=20000` for turns longer than 20 ms.
The threshold is a whole number of microseconds.
A turn exactly at the threshold does not appear.
Use `--slow-turns=0` for all turns with positive duration.

## Reading one line

For example, a turn might produce this line.

```text
boot=1 start_us=5000 turn_us=6000 screen_us=5200 other_us=1200 hw/sd_read=1500 reader/viewer_page=3300
```

The application spent 6 ms in the turn.
The screen took 5.2 ms of those 6 ms.
Page layout included 1.5 ms of SD reads and another 3.3 ms of work.
The remaining 1.2 ms had no matching operation.
Add the named operations and `other_us` to recover the turn duration.
`screen_us` overlaps those times.

## How the tool assigns time

The reader records spans when they end.
Each `app_turn` closes the group of records for that turn.
The tool uses only spans on the same task that fit entirely inside the turn.
It excludes button and request latency spans, time in the job queue, and waits for job results.
It also excludes the generic [slice spans](turn-timing.md#slices-and-jobs) so the report attributes work to the operation that called the slice.
Time spent canceling a submitted job on the loop task counts as work.
For overlapping spans it assigns each interval to the shortest active span.
Ties go to the first record received.
This gives inner calls their own time and keeps the total from counting any interval twice.

A line marked `incomplete` follows a trace loss marker or more than 4,096 candidate spans since the previous turn.
The tool limits retained spans so a live stream without turn records cannot fill the host's memory.
Check the decoder warnings and stream loss counters too.
A lost turn record can hide a slow turn.

Add `--out run.json` and locate the same boot and start time to inspect the timeline.
Use that view for work on other tasks, panel refreshes spanning several turns, and time from a button press to the visible page.
The report measures elapsed time and cannot establish which operation caused a delay.
It can run alongside [timing summaries](trace-summary.md) and [page memory reports](trace-memory.md).
