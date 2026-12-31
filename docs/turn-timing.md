# Measuring application turns

The reader measures the work in each active `App::Tick()`.
The pause between calls and the final shutdown after the screen has gone to sleep are outside the measurement.
The time for a screen covers its `Tick()` call, including the test pattern when there is no other screen.

## Reading a capture

[Capture the diagnostic stream](diagnostics.md) and run `bn-trace run.bin`.
The application sends metrics every five seconds.
Each report includes timing through the previous completed turn, since sending the report itself takes time.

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

The `App` tests advance a fake clock separately for the screen, checks, and the pause.
They verify the reported times and which trace levels emit turn spans.
