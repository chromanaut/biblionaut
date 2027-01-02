# Measuring application turns

A turn is one call of `App::Tick()`.
The application measures the work in each turn, because a long turn delays the response to a button press.
The measurement leaves out the pause between turns and the final shutdown after the screen has gone to sleep.
The screen's time covers only its own `Tick()` call, or the test pattern's if the application shows no other screen.

## Reading a capture

[Capture the diagnostic stream](diagnostics.md) and run `bn-trace run.bin`.
The application sends metrics every five seconds.
Each report covers the turns up to the previous one, because the current turn includes the sending of the report.

- `turn_us` and `screen_us` give the last duration in microseconds, and the minimum and maximum so far.
- `turns_over_5ms` and `turns_over_20ms` count the turns that took strictly longer than each threshold.
  The first count includes the second.
  The thresholds match the time limits of the viewer's background and foreground slices (`books/work_policy.h`), but one turn may run several operations.
- `turn_yields` counts the pauses that the loop makes while work is waiting, after `WorkPolicy::kLongestRunUs` without a pause.
  A wait for input, the panel, or a job does not count.

For a short, detailed capture, build at trace level 3:

```sh
cmake --preset host-release -DBN_TRACE_LEVEL=3
tools/idf -DBN_TRACE_LEVEL=3 build
```

The application then records an `app_turn` span for each turn, with the screen's time in its `screen_us` argument.
The application records idle turns too, so the capture can hold many records.
Check `trace_dropped` and `stream_lost` for missing data.
Return to `-DBN_TRACE_LEVEL=2` for ordinary runs.

Level 3 also shows how long a press waits.
`press_to_dispatch` runs from the input port's timestamp until the application takes the press from the queue.
For a hold, `hold_to_dispatch` begins when the button has been down long enough to count as held.
To separate queueing, preparation, and panel time, match a press with `press_to_refresh` and `press_to_shown` by button and start time.
A press may have no refresh if a later press supersedes it.
These intervals can cross several turns, so the slow-turn report does not count them as work.

## Slices and jobs

The [scheduling policy](architecture.md#time-budgets) limits the work that the application does before it checks the input queue again.
A *slice* is a series of steps of one operation.
`core::RunSlice` runs the steps until the slice ends, and records one span with their number.
The span's name gives the reason for the end:

| Span | Reason |
| --- | --- |
| `core/slice_stop` | The operation finished, changed phase, or must wait. |
| `core/slice_limit` | The slice ran its last allowed step, and the operation could continue. |
| `core/slice_deadline` | The time ran out, and the operation could continue. |
| `core/slice_input` | Input arrived, and the operation could continue. |

If several reasons apply, the span has the first matching name in this table.
A check of the queue cannot interrupt a step, and a slow last step can pass the deadline even in a `slice_stop`.

Run `bn-trace run.bin --summary` to compare the number of slices and their durations.
Use the timeline or the [slow-turn report](slow-turns.md) to find the operation that ran each slice.
For a book, look for the [viewer spans](viewer-work-timing.md).
For the library, look for these:

| Span | Work measured |
| --- | --- |
| `reader/shelf_list` | Listing the books on the card |
| `reader/library_index` | Reading the library's index |
| `reader/library_save` | Saving the progress of the open book |
| `reader/library_titles`, `reader/library_covers` | Reading titles and covers |
| `reader/library_title_save` | Saving a title, including the update of the index |

The workload reports also give the longest card read, write, and sync, and the most syncs that the loop's task began in one turn.
This count includes the syncs of every file, such as a book's bundle and the saved places.
A title save can contain a sync, so do not add their durations.
A desktop run measures the host's file system, not a card.

### Storage calls

The report lists the longest read, write, sync, [path lookup, file open, close, and map construction](storage.md#file-access).
It also reports the most syncs the loop task started in one turn.

For each press, the report lists file calls on the same task that overlap the wait for dispatch.
A negative start means the call began before the input port timestamped the press.
A positive start means it began later, possibly before the port queued the event.
Overlap counts only the time between the press and dispatch.
Several presses can wait on the same call.
The JSON field `dispatch_storage` also gives each call's full duration.
A trace without these spans cannot rule out a storage delay.

### Document import steps

For each `epub/import_piece` span, the report measures how much time the same task spent in traced file calls.
These include reads, writes, syncs, path lookups, opens, closes, and directory creation.
An open includes map construction, and a write or sync can include block transfers.
It clips calls to the step and counts overlapping intervals once.
The totals cover document steps since boot, including setup, and exclude other phases such as opening the document and finishing the segment.
Compare the same work across runs because the deadline can change the step count.
Time outside traced calls includes waits and preemption.

### Job metrics

A job is work that another task can do, such as dithering a picture.
Builds that use [JobRun](../core/include/core/job_run.h) count jobs in the metrics.
The counts are cumulative, so subtract two samples to measure an interval.

| Metric | Value |
| --- | --- |
| `jobs_submitted` | Jobs that the executor accepted |
| `jobs_local` | Jobs that the executor refused, and that the caller's task ran |
| `jobs_completed`, `jobs_canceled` | Jobs that finished, and jobs that the caller canceled, both submitted and local |
| `jobs_waited` | Submitted jobs whose result the caller needed before it was ready |
| `job_start_failures` | Failed attempts to create the worker's task |
| `job_stack_free` | The fewest unused bytes on the worker's stack since it started |

A canceled job counts as canceled even if the worker had finished it.
`jobs_waited` counts each job at most once, and only if the caller has nothing else to do, such as another buffer to fill.
The device workload reports `job_stack_free`, and the standalone checks print it as `stack_free`.
Both sample it outside the operations that they measure.
`stack_headroom` is a separate metric, for the stack of the loop's task.

### Job spans

At level 3, the desktop and the firmware record the same spans:

| Span | Interval |
| --- | --- |
| `hw/job_queue` | From submission until the worker starts the job |
| `hw/job_run` | The work on the worker's task, with the number of steps |
| `core/job_wait` | From the first poll that needed the missing result until the caller collects or cancels the job |
| `core/job_cancel` | The time that the caller spent in the executor's cancellation call |

A wait can include other application work and sleep between turns, and it can overlap the other three spans.
Compare it with the worker's timeline and the input latency, and do not add the durations.
A job that the caller cancels before its first step has zero steps.
Older firmware did not report the number of steps.

In `source`, the queue, wait, and cancellation spans give the trace number of the part that submitted the job: 2 for an EPUB import, and 3 for dithering.
A `core/job_local` instant gives the same number for a refused job.
The [desktop](desktop-workloads.md#comparing-jobs) and [device](x4-responsiveness.md#comparing-jobs) reports find the source of an `hw/job_run` in the previous `hw/job_queue` on the same task, because the worker holds only one job.
They show the source as unknown if an older trace has no source, or if the capture lacks the `hw/job_queue`.
A capture can end before the last job finishes.

The `App` tests advance a fake clock separately for the screen, the checks, and the pause, to check the reported times and the trace levels.
