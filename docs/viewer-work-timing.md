# Timing work in the book viewer

At [trace level 3](turn-timing.md), the book viewer records a span for each kind of work in a turn.
Capture a short run, open the timeline from `bn-trace run.bin --out run.json`, and look inside a long `reader/app_turn` for these spans:

| Span | Work measured |
| --- | --- |
| `viewer_open`, `viewer_seek`, `viewer_page` | Opening a book, finding a place, and laying out a page |
| `viewer_draw`, `viewer_pictures` | Drawing the page, and decoding its pictures |
| `viewer_panel` | A call to advance the panel, including a poll that finds it busy |
| `viewer_layout_ahead`, `viewer_layout_before`, `viewer_draw_ahead`, `viewer_count` | Preparing nearby pages, and counting pages |
| `viewer_load_count`, `viewer_save_count` | One step of loading or saving a chapter's page count |
| `viewer_import`, `viewer_import_ahead` | Importing in the foreground and in the background |
| `viewer_save`, `viewer_sleep`, `viewer_contents` | Saving a place, preparing for sleep, and reading the table of contents |

A span covers one visit to that work, which may make several calls.
Some spans contain others, and a turn can spend time outside all of them.
Compare their positions on the timeline before you add times together.

A panel poll can return quickly even if the refresh takes a long time.
To measure what the reader experiences, use `press_to_refresh` and `press_to_shown`, which run across turns.

To measure the benefit of a saved page count, compare a first visit to a chapter with a return to it, with the same text settings.
If the saved count keeps the start of every page, the return needs no `viewer_count` or `viewer_save_count` work.
If it keeps only some of the starts, `viewer_count` can still run to find the other starts near the page.
A press can interrupt a save.
The rest of its `viewer_save_count` spans then follow in the library or after the next page appears, before the next `viewer_load_count`.

## Timing a page count save

The first `viewer_save_count` step opens the [page index](page-index.md), and contains these spans:

| Span | Work measured |
| --- | --- |
| `page_index_validate` | Checking that the count is complete, belongs to the chapter, and has valid starts |
| `page_index_open_update` | Trying to open the index for an update |
| `page_index_make_directories` | Making the index folder and its parents, if they are missing |
| `page_index_create` | Creating the index file |

A lookup records `page_index_open_read` instead, inside `viewer_load_count`.

If the index exists, the first step only validates the count and opens the file.
Otherwise, the same step also makes the folder and creates the file.
The span for the folder does not show whether the folder already existed, so begin from a known state.

The creation of a missing folder can take about a tenth of a second on an X4, far longer than any other turn of the save.
A single call makes the folder, so moving the other operations to separate turns would hardly shorten this turn.
It happens only once on a card, because every book and layout uses the same folder.

Later steps can contain `sd_read`, `sd_write`, or `sd_sync`.
To measure the whole save, add the `viewer_save_count` durations, and do not add the spans inside them.
To see how long the loop went without checking the input, look at the enclosing `app_turn`.

### Comparing the cases

Use a scratch card that already has the `/.biblionaut` folder, a font image with a [layout checksum](fonts.md), and a book with several short chapters.
Keep the firmware, book, card, and text settings the same, except for the text size in step 2.
Let each chapter finish counting and saving before the next step.

1. Delete `/.biblionaut/page-counts` from the scratch card, and open a chapter.
   The save makes the folder and creates a file.
2. Choose a text size that has no index for this book, and wait for the same chapter.
   The save finds the folder and creates a file.
3. Open another chapter that has no saved count in that size.
   The save opens the existing file for an update.
4. Return to the previous chapter.
   The viewer loads its count and saves nothing.

Check the [loss counters](turn-timing.md) and the viewer's log before you treat a missing span as proof that an operation did not run.
