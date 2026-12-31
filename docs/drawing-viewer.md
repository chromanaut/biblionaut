# Drawings and pictures on the panel

In place of the test pattern ([The panel and the buttons](panel-and-buttons.md)), the application can show the SVG, PNG, JPEG, and GIF files in the card's `drawings` folder (`reader/drawing_viewer.h`).
It draws a drawing with the SVG renderer (`draw/svg_render.h`, [Drawings](svg.md)), and it reads a picture (`draw/png.h`, `draw/jpeg.h`, `draw/gif.h`) and scales it (`draw/scale.h`).
It decodes a JPEG at the smallest size that is still at least as large as the size at which the viewer shows it.
It reads a progressive JPEG by every scan that holds Y, each through its own place in the file, for which it opens the file a second time ([JPEG](pictures.md#jpeg)).
It fits each one to the page in the orientation in which the device is held for reading, as large as fits and centered, turns it into the panel's rows, and dithers its grays to the panel's levels (`draw/dither.h`).
A drawing so long and thin that its short side comes to almost nothing on the page leaves the page white.
The viewer is for seeing the work of the renderer and the picture readers on a panel, and it is the first place they run in the application's loop.
On the desktop, with `BN_STORAGE` naming the folder that stands for the card:

```
BN_STORAGE=card BN_DRAWINGS=1 ./build/window/app/desktop/biblionaut-desktop --window
```

| Button | What it does |
|---|---|
| Down, Right | The next drawing or picture, with a half refresh, wrapping from the last to the first |
| Up, Left | The previous one |
| Confirm | The same one again, with a half refresh |
| Back | The same one again, with a full refresh |

On a touch screen, tap the left third for the previous picture and anywhere else for the next.
Swipe down from the top edge and tap **Half refresh** or **Full refresh** to redraw the same picture.
The menu uses built-in lettering so it works even without a fonts image.
Tap **Back** at the top right or swipe right from the left edge to return to the picture.

The viewer lists the folder at startup and continues on later turns if needed.
Each turn reads at most 16 entries, including hidden files, folders, and files the viewer skips.
The viewer checks its 20 ms budget after opening the folder and between reads.
A single storage call can take longer.
The viewer sorts the first 256 matching files the card lists by name.
While the list is incomplete, the viewer counts presses for the next or previous file and applies the net movement to the sorted list before the first full refresh.
Sleep closes the directory and discards the incomplete list.

A missing folder or a folder with no matching files leaves the panel blank and logs `drawings: /drawings holds no drawing or picture`.
If storage fails to open or read the folder, the viewer discards any partial list and logs the storage error, for example `drawings: cannot list /drawings (failed)`.

A firmware built with `-DBN_DRAWING_VIEWER=ON` does the same with `/drawings` on its card.
In that firmware nothing else drives the panel, and the build fails if any of the checks is combined with it.
With `-DBN_DRAWING_TOUR=ON` as well, or `BN_DRAWING_TOUR` set on the desktop, the viewer shows the drawings twice by itself, the second time from the cache (below).
It begins each one as the previous one's last refresh ends, as if Down had been pressed then, and logs a line when the tour is over.
On the tour, the viewer also skips a file that it cannot show, as if Down had been pressed, once it has logged a line that states why.
The tour is for timing the drawings with nobody at the buttons.

```
tools/idf --device x4 -DBN_DRAWING_VIEWER=ON -DBN_DRAWING_TOUR=ON build flash
./build/host/tools/trace/bn-trace --seconds 600 --save tour.bin
```

The viewer draws a drawing one band of 16 panel rows at a time.
It reads the drawing's file once and records what it draws (below), dithers each band to the panel's levels, and passes the band to the panel as a strip of what it shows, which the panel accepts at once ([The panel and the buttons](panel-and-buttons.md)).
It shows the drawing with a half or full refresh, and requests that the panel switch the drive voltages off as soon as the drawing is shown.
On a panel with grays, such as the X4's, it shows the drawing first in black and white, with each gray as black, and then a gray pass brings out the grays, as it does for a picture (below).
A turn of the loop draws for about 20 ms and returns, so a drawing of megabytes takes many turns and the viewer responds to the buttons throughout.
The viewer draws an outline a few lines at a time and reads the clock in between, so even a file that makes one arc or one dashed line into hundreds of thousands of lines cannot make a turn much longer than that.

A drawing's curves and the edges of its strokes become short straight lines, and a file of a few kilobytes can demand billions of them.
So the viewer draws at most four million lines in one reading of a file (`kMostLines`), more than six times as many as an engraving of 3.5 MB makes, and the limit for a book's drawings too ([Drawings](svg.md#making-a-drawing)).
When a drawing reaches that limit, the viewer leaves out the outline that it was drawing and everything after it, shows the rest, and adds `the viewer stopped at 4000000 lines` to the drawing's line.
Where the viewer reads the file again for each band (below), the limit applies to each band's reading.

The viewer reads no further once the file has an error, or once a read of the file fails, and shows what it drew before that.
A file with no tags in it leaves the page white, and the viewer reads it once.

A press while the viewer draws a drawing abandons it for the one the press selects, and a press while the panel shows a drawing abandons it: its refresh finishes, and the viewer skips its grays if it has not shown them yet.
For each drawing the viewer logs a line that states what it was, how it ended, how many shapes it filled and stroked, how long it took from the press to its refresh, and what the renderer left out:

```
drawing 2 of 3: lewis-carroll-illustration-7.svg, ok, 17 shapes, 0 strokes, 37 ms
```

That is an engraving of 932 KB, drawn by the optimized desktop application.
The viewer sets the renderer to draw no stroke thinner than a pixel (`SetThinnestStroke()`, in [Drawings](svg.md#a-whole-file)): a much thinner one would come out as a light gray, which the panel's levels show as a broken line.

While the viewer shows a drawing, it reads the drawing's file once and records what it draws for each band of the panel ([The drawing spool](drawing-spool.md)) in a file in Biblionaut's hidden folder on the card (`/.biblionaut/drawing-spool`, which it rebuilds for each drawing).
It then draws each band from the recording, that band's own part and nothing more.
If the card cannot store the recording, or the recording would be more than 2 MB, the viewer reads the drawing again for each band instead, and logs a line that states why.
That limit is about two and a half times the 827 KB that the X4 records for a drawing of 3.5 MB ([The drawing spool](drawing-spool.md)).
The viewer allocates about 100 KB when it starts:

- 26 KB for the filler's cells, which also hold each band's chunk in progress while the file is read;
- 24 KB for what a drawing defines;
- 4 KB to record which band each chunk of the recording belongs to;
- 13 KB for a band of grays, which also gathers the recording into writes of up to 8 KB while the file is read, because the card writes a few kilobytes at once faster than one chunk at a time;
- 9 KB for the renderer, and 3 KB for what it needs to pause within an outline;
- a kilobyte for the recorder;
- 6 KB for what the ditherer carries and for a strip in the panel's levels;
- 8 KB for the file, which the viewer reads 8 KB at a time;
- 3 KB for a band going to or coming from the cache, at two bits per pixel;
- 4 KB for the cache to gather such bands into whole sectors of the card.

The viewer also stores what it shows in the picture cache on the card (`/.biblionaut/drawing-pictures`, [The picture cache](picture-cache.md)), at the size shown and in the panel's levels, two bits per pixel for the X4's four levels.
It stores a drawing in the panel's orientation, and a picture in the page's orientation, with the picture's rows in the order they came.
When the viewer shows one again, and its file still has the same size and last-modified time, it reads it from the cache a strip at a time as the panel requests it, and draws nothing.
It draws what the cache does not have, and stores it as it passes the strips to the panel.
It draws and stores again a drawing or picture that the cache finds damaged, or half written because a press abandoned it.
It does not store a drawing if any read of its file failed, for its size, for the recording, or for any band, or a picture that it did not read in full.

The viewer passes a dithered row to the panel and to the cache as levels (`reader/gray_rows.h`).
Most of a page is white, and much of the rest is black, so each conversion handles four or eight pixels at once and skips groups that are all white or all black without examining each pixel; the result is the same as examining every pixel.

A line reports what the cache did:

```
drawing 2 cache: stored, 45 KB in 1 ms
drawing 2 of 3: lewis-carroll-illustration-7.svg, from the cache, 3 ms
drawing 2 cache: read 45 KB in 0 ms
```

That is the same engraving, drawn the first time and then shown again, on the optimized desktop application.
The trace records a span for each drawing or picture, from the press to the refresh, and the metrics record the time the last one took (`drawing_ms`).

Once a drawing's refresh is over, a second line reports where its time went.
The viewer adds these times up itself, because for a long drawing it reads the card more times than a capture can keep spans for.
The line reports the number of bands in which the viewer drew the drawing, how much of the file it read in total, and the time it spent reading the file, rendering, dithering, passing the bands to the panel, waiting for the panel to accept a band, in the rest of its turns (`other`), in the loop between its turns, and in the refresh.
A third line reports how much the viewer recorded and read back, how long each took (and in how many writes to the card), and how long drawing the bands from the recording took, or why the viewer did not record the drawing.
A last line reports how long the panel took to write the grays into its planes, and how long the gray pass took, or why there was none.
For a picture, the second line reports how long its refresh took, and then the same about its gray pass.

```
drawing 2 timed: 30 bands, 918 KB read in 0 ms; rendering 19 ms, dithering 8 ms, writing 0 ms, waiting 6 ms, other 0 ms, between turns 0 ms, refreshing 1571 ms
drawing 2 timed: spool 623 KB written in 0 ms (78 writes), 623 KB read in 1 ms; replaying 4 ms
drawing 2 timed: gray planes 1 ms, gray pass 218 ms
```

That is the same engraving as above, on the optimized desktop application, where the panel's refresh takes as long as the X4's.
The viewer read the first 8 KB of the file's 932 KB to find the drawing's size, and the whole file once to record it.

A picture's file holds its rows in reading order, which is not the panel's order when the panel is rotated for reading, as the X4's is.
The viewer reads the file through once: it reads the rows, scales them to the size shown, dithers them, and passes them to the panel as they come, a strip at a time.
A strip is eight of the page's rows.
On a panel rotated a quarter turn, that is eight of the panel's columns over the panel's full height, which the X4's panel writes as one window a byte wide ([Windows of a plane](panel-and-buttons.md#windows-of-a-plane)); otherwise it is eight of the panel's rows.
The strips above and below the picture are white.
So the viewer keeps none of what the panel shows except the strip it is filling.
The viewer does not show a picture whose rows would need more than 16 KB of the PNG, JPEG, or GIF reader's memory (for a JPEG, at an eighth of its size), one with more pixels than the picture maker accepts ([Making a picture](pictures.md#making-a-picture)), an interlaced PNG, a JPEG of a kind it does not read, or a file that is not a picture; for each, it logs a line that states why.
A GIF's header does not record whether the GIF is interlaced: the viewer finds an interlaced one only when its rows begin, and then shows the page white and logs a line that states why.

The viewer dithers a picture to as many levels as the panel shows (`core::Display::Levels()`): four on the X4 and on the desktop's X4, with the grays shown by a gray pass ([Grays](panel-and-buttons.md#grays)).
It shows the picture first with a half or full refresh in black and white, with each of its grays as black, and stores it in the cache at two bits per pixel; the drive voltages stay on.
Then the panel requests its strips again, which the viewer reads back from the cache, and the gray pass brings out the grays.
The panel requests the strips once more after that, which the viewer again reads from the cache, to write the picture into the old-image plane ([The panel's two planes](panel-and-buttons.md#the-panels-two-planes)).
A picture with no grays has no gray pass, and a drawing or picture that the viewer could not store stays black and white.
A press for another drawing or picture during the first refresh does not wait for the grays.

For each picture shown, the viewer logs a line that states what it was, the size it was shown at, how long the reading, the scaling, the dithering (including setting the strips' levels), and passing the strips to the panel took, and then the time from the press to its refresh.
Once the panel is done, a second line reports how long the refresh took, and the gray pass: writing its planes and the pass itself, or why there was none:

```
picture 3 of 3: c-gutenberg.png, ok, 332x500 palette shown 480x723: reading 1 ms, scaling 0 ms, dithering 6 ms, writing 0 ms; 10 ms
picture 3 timed: refreshing 1577 ms; gray planes 4 ms, gray pass 209 ms
```

That is an illustration from a Project Gutenberg book in `corpus/`, scaled up to fill the page, on the optimized desktop application, where the refresh and the gray pass take as long as on the X4.
The picture maker ([Making a picture](pictures.md#making-a-picture)) reads, scales, and dithers a picture, and it makes the book viewer's pictures too.
The first time the viewer shows a picture, it allocates about 46 KB for pictures, and keeps it:

- 32 KB for PNG's window, which also holds the tables the GIF reader decodes with, and what the JPEG reader records of a progressive picture's scans;
- 13.6 KB for the maker, which holds the JPEG, PNG, and GIF readers, the scaler, and the ditherer;
- 0.8 KB for a row at the size shown.

The viewer needs the rest of a picture's memory only while it reads the picture.
For that, it uses memory that belongs to the drawings and that a picture leaves idle, because the viewer shows one thing at a time and keeps nothing from the previous one when it begins the next:

- the picture reader's rows, 16 KB, and the scaler's sums, 6 KB, lie in the 24 KB for what a drawing defines;
- a row being dithered lies in a band's grays;
- the 4 KB buffer that the picture's file is read through lies in the 8 KB that a drawing's file is read into.

On a panel longer than 1,024 pixels the sums would not fit there, and the viewer allocates them.
