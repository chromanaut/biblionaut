# Timing work in the book viewer

Build with [trace level 3](turn-timing.md) and capture a short run.
Open the timeline from `bn-trace run.bin --out run.json` and find a long `reader/app_turn`.
Look inside it for these spans.

| Span | Work measured |
| --- | --- |
| `viewer_open`, `viewer_seek`, `viewer_page` | Opening, finding a place and laying out a page |
| `viewer_draw`, `viewer_pictures` | Drawing the page and decoding its pictures |
| `viewer_panel` | A call to advance the panel, including a poll that finds it busy |
| `viewer_layout_ahead`, `viewer_layout_before`, `viewer_draw_ahead`, `viewer_count` | Preparing nearby pages and counting pages |
| `viewer_load_count`, `viewer_save_count` | One step of a chapter count lookup or save |
| `viewer_import`, `viewer_import_ahead` | Foreground and background import work |
| `viewer_save`, `viewer_sleep`, `viewer_contents` | Saving a place, preparing for sleep and reading the contents |

A span covers one visit, including any work to finish that phase.
For example, several calls to lay out the page can fit into one visit.
Some spans include others and a turn can also spend time outside these spans.
Compare their positions on the timeline before adding times together.

A panel poll can return quickly even when the display takes a long time to refresh.
Use `press_to_refresh` and `press_to_shown` to measure what a reader experiences across turns.
Compare a first visit and a return to the same chapter under the same reading choices.
A one-sector hit takes three `viewer_load_count` visits to open the file, read the directory pair and read the record.
A dense hit needs no `viewer_count` or `viewer_save_count` work.
A sparse hit can still use `viewer_count` to find nearby starts.
When a press interrupts a save, follow its remaining `viewer_save_count` spans across the screen change.
They can appear in the library or after the new page appears, before the next `viewer_load_count`.
The levels below 3 omit the extra scopes.
