# Summarizing trace timings

Run `bn-trace run.bin --summary` to print one tab-separated table for each boot with spans.
Use `bn-trace --seconds 30 --save run.bin --summary` for a short live capture.
Add `--out run.json` to inspect the same events on a timeline.

Each row covers one span ID across all tasks in that boot.
`count` includes spans lasting zero microseconds.
The median, 95th, and 99th percentiles use the nearest rank.
For example, with 100 observations, `p95_us` is the 95th shortest time.
`max_us` gives the longest time.
The final columns count durations strictly over 5 ms and 20 ms.
Both counts include durations over 20 ms.

At [trace level 3](turn-timing.md), compare `reader/app_turn` with `reader/screen_tick`, derived from its screen time.
Check the [viewer spans](viewer-work-timing.md) for long operations.
A turn can include several spans, and the longest screen time and longest turn can occur on different turns.
Use [`--slow-turns`](slow-turns.md) or the timeline to match them up.

The summary replaces the event listing, even with `--quiet`.
It ignores instants, text, and metrics and retains a count for each distinct duration until the boot ends.
Boot 0 covers spans received before the first hello.
Check the decoder's warnings and the capture's loss counters before drawing conclusions.
A gap can hide the longest turn.
