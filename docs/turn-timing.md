# Measuring application turns

The reader measures the work in each active `App::Tick()`.
The pause between calls and the final shutdown after the screen has gone to sleep are outside the measurement.
The time for a screen covers its `Tick()` call, including the test pattern when there is no other screen.

## Reading a capture

[Capture the diagnostic stream](diagnostics.md) and run `bn-trace run.bin`.
The application sends metrics every five seconds.
Each report includes timing through the previous completed turn, since sending the report itself takes time.

- `turn_yields` counts pauses that the loop requests while work is runnable, after 250 ms without a pause.
  Waiting for input, the panel, or a job does not increment it.
- `turn_us` and `screen_us` give the last duration in microseconds and the minimum and maximum so far.
- `turns_over_5ms` and `turns_over_20ms` count completed turns strictly longer than each threshold.
  The first count includes the second.
  Subtract them to count turns over 5 ms through 20 ms.
  The thresholds correspond to the viewer's work ahead and foreground slices.
  A turn may combine several operations.

For a short detailed capture, configure the desktop with `cmake --preset host-release -DBN_TRACE_LEVEL=3` or build firmware with `tools/idf -DBN_TRACE_LEVEL=3 build`.
The reader adds an `app_turn` span with the screen time in its `screen_us` argument.
This includes idle polls and can produce many records.
Watch `trace_dropped` and `stream_lost` for missing data.
At level 3, `press_to_dispatch` measures from the input port's timestamp until the application takes the press from the queue.
For a hold, `hold_to_dispatch` starts when the button became held.
Match the button and start time with `press_to_refresh` and `press_to_shown` to separate queueing, preparation, and panel time.
A superseded press may have no refresh.
These intervals can cross application turns and do not count as work in the slow-turn breakdown.
Return to `-DBN_TRACE_LEVEL=2` for ordinary runs.

## Slices and jobs

The [scheduling policy](architecture.md#the-job-executor) limits work between visits to the input queue.
Use `bn-trace run.bin --summary` on a level 3 capture to compare the number of slices and their durations.
The timeline shows which operation ran each slice.
Each `core::RunSlice` records one span with its step count, even for a single step.

| Span | Why the slice ended |
| --- | --- |
| `core/slice_stop` | The operation finished, changed phase, or needed to wait. |
| `core/slice_limit` | The last allowed step requested more work. |
| `core/slice_deadline` | The operation could continue, but its time ran out. |

The operation's result takes precedence over the step limit, then the clock.
A slow last step can run past the deadline even in a `slice_stop`.
For the library, look for `reader/shelf_list`, `reader/library_index`, `reader/library_save`, `reader/library_titles`, and `reader/library_covers`.
For a book, use the [viewer spans](viewer-work-timing.md).
The [slow-turn report](slow-turns.md) keeps the operation names.

Builds that use [JobRun](../core/include/core/job_run.h) report cumulative counts in the ordinary metrics stream.
Subtract two samples to measure an interval.
`jobs_submitted` counts accepted submissions and `jobs_local` counts refusals that the caller handles locally.
`jobs_completed` and `jobs_canceled` count both paths.
Cancellation discards the result even if the worker has already finished.
`jobs_waited` counts each submitted job at most once, when the producer first needs its result and finds it outstanding.
Repeated polls and polls while another buffer can still be filled add nothing.
Serial work that never asks for a slot adds nothing either.

At level 3, the desktop and firmware use the same spans.

| Span | Interval |
| --- | --- |
| `hw/job_queue` | Submission to pickup by the worker |
| `hw/job_run` | Work on the worker task, with the number of steps it ran |
| `core/job_wait` | First poll that needed the result and found it pending, through collection or cancellation |
| `core/job_cancel` | Time the producer spent in the executor's cancellation call |

A wait can include other application work and time asleep between turns.
It can overlap all three other spans.
Compare it with the worker's timeline and input latency instead of adding the durations.
A job canceled before its first step has a step count of zero.
Older firmware did not report the step count for `hw/job_run`.

The `App` tests advance a fake clock separately for the screen, checks, and the pause.
They verify the reported times and which trace levels emit turn spans.
