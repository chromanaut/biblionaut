# Measuring responsiveness on the X4

Use a dedicated test card.
The test expects the first two visible EPUBs in `/books` to be `01a.epub` and `01b.epub`, copies of `corpus/gutenberg/pg11-images-3.epub` and `corpus/gutenberg/pg28885-images-3.epub` respectively.
The 20-cycle card also works.
Use the default Noto fonts and an 8 px margin.
The firmware checks both filenames and sizes before preparing the card.
It uses `/.biblionaut/test-places` and `/.biblionaut/test-settings` for reading positions and settings.

Follow the [X4 installation instructions](building.md#install-the-reader-on-an-x4-or-x3) for the toolchain and fonts.
This command replaces the application on the registered X4.

```sh
tools/idf --device x4 -DBN_BOOK_VIEWER=ON -DBN_BOOK_TOUR=OFF -DBN_BOOK_RESPONSIVENESS=ON -DBN_TRACE_LEVEL=3 build flash
```

## What runs on the device

Only this build replaces physical input with timed events.
A USB reset opens a command window before the reader starts.
After `BN-RESP ready`, the host sends a line such as `BN-RESP cold reverse 50000` ending in LF.
No command leaves the device idle.
A cold request clears the first book's bundle, counts and pictures, plus the second book's for a switch.
Identical copies share pictures.
A warm request reuses existing caches.
Both start with fresh test settings and positions.

The reader opens the cover and turns to the start of the first text chapter.
An ESP timer task checks deadlines every millisecond and timestamps events when it generates them, independently of the application loop.
The delay in microseconds selects a point up to 250,000 microseconds after arming.
Cold interruption scenarios arm when the background importer is active.
Warm scenarios and the idle baseline arm when the page is ready and the reader is idle.
Each tap lasts 20 ms.
The firmware reports its largest timer delay separately from [application dispatch](turn-timing.md).

| Scenario | Action and expected result |
| --- | --- |
| `idle` | Turn forward from the settled text page. |
| `forward` | Turn forward while importing, then wait for the importer to return page memory. |
| `reverse` | Advance once more before arming, then return to the first text page. |
| `burst` | Press Down twice and Up twice at 40 ms intervals, ending where the burst began. |
| `switch` | Open the menu, select Books, then choose the second book. |
| `reflow` | Open Text through the menu, decrease the size and return to the same text. |

For menu scenarios the opening press is the interruption.
Subsequent choices wait for the screen to settle.
The test does not include the physical button's debounce time.
