# Summarizing trace timings

`bn-trace run.bin --summary` prints one tab-separated table of span durations for each boot that has spans.
For a short live capture, use `bn-trace --seconds 30 --save run.bin --summary`.
Add `--out run.json` to see the same events on a timeline.

Each row covers one span ID across all tasks in that boot:

- `count` includes spans of zero microseconds.
- The median, 95th, and 99th percentiles use the nearest rank: of 100 durations, `p95_us` is the 95th shortest.
- `max_us` is the longest duration.
- The last two columns count the durations strictly over 5 ms and strictly over 20 ms, so the first count includes the second.

At [trace level 3](turn-timing.md), compare `reader/app_turn` with `reader/screen_tick`, which the tool derives from the turn's screen time.
The longest turn and the longest screen time may belong to different turns.
Use [`--slow-turns`](slow-turns.md) or the timeline to match them, and the [viewer spans](viewer-work-timing.md) to find long operations.

The summary replaces the list of events, even with `--quiet`.
It ignores instants, text, and metrics.
Boot 0 covers the spans that arrived before the first hello.
Before you draw a conclusion, check the decoder's warnings and the capture's loss counters, because a gap can hide the longest turn.
