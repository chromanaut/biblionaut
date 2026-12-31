# Timing work in the book viewer

Build with [trace level 3](turn-timing.md) and capture a short run.
Open the timeline from `bn-trace run.bin --out run.json` and find a long `reader/app_turn`.
Look inside it for these spans.

| Span | Work measured |
| --- | --- |
| `viewer_open`, `viewer_seek`, `viewer_page` | Opening, finding a place, and laying out a page |
| `viewer_draw`, `viewer_pictures` | Drawing the page and decoding its pictures |
| `viewer_panel` | A call to advance the panel, including a poll that finds it busy |
| `viewer_layout_ahead`, `viewer_layout_before`, `viewer_draw_ahead`, `viewer_count` | Preparing nearby pages and counting pages |
| `viewer_load_count`, `viewer_save_count` | One step of a chapter count lookup or save |
| `viewer_import`, `viewer_import_ahead` | Foreground and background import work |
| `viewer_save`, `viewer_sleep`, `viewer_contents` | Saving a place, preparing for sleep, and reading the contents |

A span covers one visit, including any work to finish that phase.
For example, several calls to lay out the page can fit into one visit.
Some spans include others and a turn can also spend time outside these spans.
Compare their positions on the timeline before adding times together.

A panel poll can return quickly even when the display takes a long time to refresh.
Use `press_to_refresh` and `press_to_shown` to measure what a reader experiences across turns.
Compare a first visit and a return to the same chapter under the same reading choices.
A one-sector hit takes three `viewer_load_count` visits to open the file, read the directory pair, and read the record.
A dense hit needs no `viewer_count` or `viewer_save_count` work.
A sparse hit can still use `viewer_count` to find nearby starts.
When a press interrupts a save, follow its remaining `viewer_save_count` spans across the screen change.
They can appear in the library or after the new page appears, before the next `viewer_load_count`.
The levels below 3 omit the extra scopes.

## Timing a page count save

Look inside the first `viewer_save_count` step.
At trace level 3 the [page index](page-index.md) records the following spans.

| Span | Work measured |
| --- | --- |
| `page_index_validate` | Check that the count is complete, belongs to the chapter, and has valid starts |
| `page_index_open_update` | Try to open the index for update |
| `page_index_make_directories` | Ensure the index folder exists, including any missing parents |
| `page_index_create` | Create the index file |
| `page_index_open_read` | Open the index for a lookup, inside `viewer_load_count` |

Each file open includes the size query on success.
An existing index needs only validation and the update open on the first save step.
When that open reports a missing file, the viewer checks or creates the directory and creates the file in the same step.
The directory span alone does not tell you whether the directory already existed.
Use a known initial state to distinguish the two cases.
The enclosing step also includes work such as building the path.

Later steps can contain `sd_read`, `sd_write`, or `sd_sync`.
Sum the `viewer_save_count` durations to measure save work.
Adding the nested durations again would count the same work twice.
Check the enclosing `app_turn` for how long the loop went without another input poll.

### X4 measurements

Creating the missing page count folder dominated the first save on the test card.
Opening another book or changing the layout reuses that folder.

These are median times in milliseconds from ten rounds on one X4, with a 20 MHz SD clock and 32 KiB clusters.
The last column gives the range of first turns.
The first turn includes the nested operations, path construction, and other work in `app_turn`.
Validation took a median of 21 microseconds in each case.

| Starting state | Open for update | Ensure folder | Create file | First turn | First turn range |
| --- | ---: | ---: | ---: | ---: | ---: |
| Missing index folder | 2.24 | 119.09 | 3.60 | 125.59 | 104.04–127.34 |
| Existing folder, new layout | 3.58 | 1.85 | 2.93 | 9.14 | 8.07–9.46 |
| Existing file, new chapter | 3.60 | — | — | 4.30 | 4.05–4.43 |

A temporary device check ran all three cases in order in one optimized (`-O2`) trace level 3 build.
It used `PageIndex` with a separate folder under the existing `/.biblionaut` directory.
Each round started without that folder, saved one chapter, saved the same chapter under another layout key, and then saved the next chapter under the second key.
Each count had 13 page starts in a 51-chapter spine.
The check looked up each missing count, saved it one step per turn, reloaded it, and checked the total.
It removed both test files and the test folder after each round.
All 30 counts reloaded and the trace reported no losses.

The directory call alone took 97.64–120.66 ms when the folder was missing.
Putting the other operations in separate turns would still leave that call in one turn.
With the folder already present, no turn of any save exceeded 13.44 ms.
These measurements describe storage and application turns on one card.
They do not measure button latency.

### Repeating the comparison

Use a scratch card with the reader folder already present, a font image with a [layout checksum](fonts.md), and a book with several short chapters.
Keep the firmware, book, card, and text settings fixed except for the layout change below.
Let each chapter finish counting and saving before moving on.

1. Start with no `/.biblionaut/page-counts` folder on the scratch card and open a chapter.
2. Choose a text size that has no index for this book and let the same chapter finish in that size.
3. Open another chapter with no saved count in the same size.
4. Return to the previous chapter and check for a restore with no save.

The first two saves should show the directory and file creation spans.
The third should open the existing index for update.
Check the [loss counters](turn-timing.md) and the viewer log before treating a missing span as evidence that the operation was skipped.
