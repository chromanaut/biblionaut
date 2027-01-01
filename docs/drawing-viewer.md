# Drawings and pictures on the panel

The drawing viewer (`trials/drawing_viewer.h`) shows the files in the card's `/drawings` folder, one at a time.
Use it to see on a panel what the [SVG renderer](svg.md) and the [picture decoders](pictures.md) produce, and to measure how long they take.
It replaces the [test pattern](panel-and-buttons.md#the-test-pattern), and is not part of the firmware for reading books.

A *drawing* is an SVG file, and a *picture* is a PNG, JPEG, or GIF file.
The viewer shows each file as large as fits on the page, centered, in the orientation in which a person holds the device to read.

## Running the viewer

On the desktop, `BN_STORAGE` names the folder that represents the card:

```
BN_STORAGE=card BN_DRAWINGS=1 ./build/window/app/desktop/biblionaut-desktop --window
```

On a device, build the firmware with `-DBN_DRAWING_VIEWER=ON`.
The build fails if you combine that switch with the storage, book, layout, pages, or import check, because the check and the viewer would both use the card.

| Button | What it does |
|---|---|
| Down, Right | Shows the next file with a half refresh, and the first file after the last |
| Up, Left | Shows the previous file with a half refresh |
| Confirm | Shows the same file again with a half refresh |
| Back | Shows the same file again with a full refresh |

The first file that the viewer shows after it starts always gets a full refresh.

On a touch screen, tap the left third for the previous file and anywhere else for the next.
Swipe down from the top edge and tap **Half refresh** or **Full refresh** to show the same file again.
To close this menu without choosing, tap **Back** at the top right, or swipe right from the left edge.
The menu has built-in lettering, so it works without a fonts image.

If a press selects another file while the viewer draws, the viewer abandons the current file.
If the panel is already refreshing, the refresh finishes, but the viewer skips the [grays](#grays) that would follow.

### The tour

On a tour, the viewer shows every file twice without a press, the second time from its [cache](#the-cache).
Use it to time the files while nobody is at the buttons.
Set `BN_DRAWING_TOUR` on the desktop, or build with both switches:

```
tools/idf --device x4 -DBN_DRAWING_VIEWER=ON -DBN_DRAWING_TOUR=ON build flash
./build/host/tools/trace/bn-trace --seconds 600 --save tour.bin
```

The viewer begins each file when the panel has finished with the previous one.
It skips a file that it cannot show, and logs the reason.
It logs a line at the end of the tour.

## Listing the folder

The viewer lists the folder at startup, and continues in later turns of the loop if the folder has many entries.
It keeps the first `kMostDrawings` matching files that the card returns, and then sorts them by name.
It ignores hidden files.
If someone presses a button before the list is complete, the viewer counts the steps and applies them to the sorted list.

If the folder is missing or has no matching file, the viewer leaves the panel unchanged and logs `drawings: /drawings holds no drawing or picture`.
If the card fails, the viewer discards the partial list and logs the error, for example `drawings: cannot list /drawings (failed)`.

## Showing a drawing

The viewer has no memory for a whole page, so it draws a drawing in bands of `kBandRows` rows of the panel.
It dithers each band to the panel's levels, and the panel reads the band immediately, so the next band can use the same memory.

Reading a large file again for every band would take minutes on an X4.
So the viewer reads the file once, and records what each band needs in a file on the card, `/.biblionaut/drawing-spool` ([The drawing spool](drawing-spool.md)).
It then draws each band from its part of the recording.
If the card cannot store the recording, or the recording needs more than `kSpoolChunks` chunks, the viewer reads the drawing again for every band, and logs the reason.

- **Work per turn.**
  In each turn of the loop, the viewer draws for about `kSliceUs`, so the buttons work while it draws a large file.
  The renderer turns curves and the edges of strokes into short straight lines, and one arc or one dashed stroke can become hundreds of thousands of them.
  The viewer therefore draws an outline a few lines at a time, and reads the clock between them.
- **Too many lines.**
  A file of a few kilobytes can produce billions of these lines.
  The viewer stops after `kMostLines`, the limit for a [drawing in a book](svg.md#making-a-drawing), and shows what it has drawn.
  If it reads the file for every band, the limit applies to each reading.
- **Errors in the file.**
  The viewer stops reading at an error in the file, or if the card fails, and shows what it has drawn.
  A file that is not an SVG leaves the page white.
- **Thin strokes.**
  The viewer makes the renderer draw every stroke at least a pixel wide ([Thin strokes](svg.md#thin-strokes)).
  A thinner stroke would be light gray, and dithering would turn it into a broken line.
- **Extreme proportions.**
  If a drawing is so long and thin that its short side is almost zero on the page, the viewer shows a white page.

## Showing a picture

The [picture maker](pictures.md#making-a-picture) decodes, scales, and dithers a picture, as it does for the book viewer.
It outputs the rows from the top of the page, and the viewer passes them to the panel in strips of eight.
People read on the X4 with its panel turned a quarter turn, so there, eight rows of the page are eight columns of the panel.
The panel writes them as one [window](panel-and-buttons.md#windows-of-a-plane).
The viewer therefore reads the header, then reads the file once, and holds only one strip of the page.

To read a [progressive JPEG](pictures.md#jpeg) at its full detail, the decoder must read every scan that holds luminance (Y) in parallel, each from its own position in the file.
The viewer opens the file a second time for these reads.
If the second open fails, the picture maker uses only the first scan, which has an eighth of the picture's width and height.

The viewer does not show a picture that the picture maker rejects, or whose rows need more than `kPictureRowBytes` of memory during decoding.
It logs the reason and leaves the panel unchanged.
An interlaced GIF is an exception, because its header does not record that it is interlaced.
The decoder finds out only after the viewer has begun the page, so the viewer shows a white page and logs the reason.

## Grays

The viewer dithers to four levels if the panel has four, and otherwise to black and white.

A panel such as the X4's shows the grays in a separate [gray pass](panel-and-buttons.md#grays).
It first shows the page with a half or full refresh, in which every gray is black.
It then requests all the strips again for the gray pass, and may request them once more, to prepare for a later refresh.
The viewer does not keep the strips in memory, so it reads them from the cache.
If it could not store the page in the cache, the page stays black and white.

The panel switches its drive voltages off as soon as the page is complete.
Leaving them on would only help a fast refresh, which the viewer does not use.

## The cache

The viewer stores each page that it shows in `/.biblionaut/drawing-pictures` ([The picture cache](picture-cache.md)), at the size shown and in the panel's levels.
If the size and the last-modified time of the file are unchanged the next time, the viewer reads the page from the cache and does not draw.
It stores a drawing in the panel's orientation and a picture in the page's orientation, because it makes their rows in those orders.

The viewer draws a file again if its copy in the cache is damaged.
It stores no copy if it abandoned the page, if the card failed while it read the file, or if a picture's decoder stopped at an error.
It does store a drawing that stopped at an error in its file or at `kMostLines`, because the next attempt would have the same result.

## Memory

The viewer allocates about 100 KB when it starts.
The largest parts are the cells in which the renderer fills shapes and the definitions of a drawing, such as its gradients.
For its first picture, it allocates about 46 KB more, and keeps that memory for later pictures.

The viewer shows one file at a time, so several buffers have two uses:

| Memory | For a drawing | Other use |
|---|---|---|
| Definitions | Gradients and reusable shapes | A picture's rows during decoding, and the scaler's sums |
| File buffer | The file, and the chunks of the recording that the viewer draws from | A picture's file |
| Gray band | A band before and after dithering | A picture's row, and, during the recording, the chunks that the viewer has not written yet |
| Cells | Filling shapes | During the recording, the unfinished chunk of each band |

The viewer gathers the chunks because the card writes a few kilobytes in one write faster than one chunk at a time.
If the longer side of the panel is over 1,024 pixels, the scaler's sums do not fit after the picture's rows, and the viewer allocates them separately.

## What the viewer logs

For a drawing, the viewer logs these lines.
The first two appear when the refresh begins, and the others after the panel has finished.

```
drawing 2 of 3: lewis-carroll-illustration-7.svg, ok, 17 shapes, 0 strokes, 37 ms
drawing 2 cache: stored, 45 KB in 1 ms
drawing 2 timed: 30 bands, 918 KB read in 0 ms; rendering 19 ms, dithering 8 ms, writing 0 ms, waiting 6 ms, other 0 ms, between turns 0 ms, refreshing 1571 ms
drawing 2 timed: spool 623 KB written in 0 ms (78 writes), 623 KB read in 1 ms; replaying 4 ms
drawing 2 timed: gray planes 1 ms, gray pass 218 ms
```

- **The result**: how the file ended, the numbers of shapes that the renderer filled and stroked, and the time from the press to the refresh.
  The line also lists what the renderer left out, and `the viewer stopped at 4000000 lines` if the drawing reached the limit.
- **The cache**: whether the viewer stored the page, or the reason if it did not.
- **The times of each stage**:
  - "writing": the panel reads the bands.
  - "waiting": from the start of the turn that finishes a band until the viewer passes the band to the panel.
  - "other": the rest of the viewer's turns.
  - "between turns": the loop does other work.
- **The recording**: its size and its times, or the reason that there is none.
- **The gray pass**: its times, or the reason that the grays are missing.
  The viewer logs no such line if the page has no grays.

If the page comes from the cache, the first two lines are shorter:

```
drawing 2 of 3: lewis-carroll-illustration-7.svg, from the cache, 3 ms
drawing 2 cache: read 45 KB in 0 ms
```

For a picture, the first line has the picture's size in pixels, the size shown, and the time of each stage.
The last line has the refresh and the gray pass:

```
picture 3 of 3: c-gutenberg.png, ok, 332x500 palette shown 480x723: reading 1 ms, scaling 0 ms, dithering 6 ms, writing 0 ms; 10 ms
picture 3 timed: refreshing 1577 ms; gray planes 4 ms, gray pass 209 ms
```

These lines come from the optimized desktop application, which simulates the duration of the X4's refreshes.

The viewer adds up these times itself, because it reads the card more often during a long drawing than a trace capture can hold spans for.
The trace has one span for each file, from the press to the refresh, and the metric `drawing_ms` has the duration of the last one.

## Tests

`tests/unit/reader/drawing_viewer_test.cpp` tests the viewer with a simulated card and panel.
`e2e.DrawingViewer` runs the desktop application, and compares what the panel shows with the output of `bn-svg`, `bn-png`, `bn-jpeg`, and `bn-gif`.
