# The drawing spool

The [drawing renderer](svg.md#a-whole-file) passes each shape of an SVG file to a `Canvas` (`draw/fill.h`): first the lines of the shape's outline, and then its *filling*, which states the gray and the rule with which to fill the outline.
One kind of `Canvas`, the `Filler`, draws the shape into a strip of the picture.
The device does not have enough memory to draw a large picture as one strip.
With a `Filler`, the renderer therefore has to read the whole file again for each strip.
In 30 strips, an X4 takes almost six minutes for an engraving of 3.5 MB.

`SpoolWriter` (`draw/spool.h`) is a `Canvas` that records the shapes instead.
The renderer reads the file once into a `SpoolWriter`, and the caller then draws each strip from the recording.
The X4 shows the same engraving in 14 seconds.

`DrawingMaker` makes the larger drawings in a book this way ([Making a drawing](svg.md#making-a-drawing)), and so does the [drawing viewer](drawing-viewer.md).

## The contents of a recording

`Begin()` divides the picture into *bands*, strips of equal height, except that the last band may be shorter.
The writer records each line once for every band that the line crosses.
It records each filling once for every band that has lines of the filling's outline.
It also rounds each point to 1/256 of a pixel and closes open outlines, as a `Filler` does.
To draw a band, the caller sets a `Filler` to the band, and `ReplayStep()` passes it the band's lines and fillings in the order in which the renderer drew them.
The result is the same, byte for byte, as if the renderer had drawn the file into that `Filler`.

The writer collects the records of each band in a *chunk* of 512 bytes, in memory that the caller provides.
It appends each full chunk to a `SpoolStore`, which the caller also provides, and which is a file on the card or a block of memory.
For each chunk in the store, the writer keeps the number of its band in one byte of memory.
The chunks with a band's number, in the order of the store, are the band's recording.

Nearly all the records of an engraving are lines that continue from the end of the previous line, and most of those lines are shorter than a pixel.
So the writer records such a line as a step from the previous point, and a short step needs only two or three bytes.
`draw/src/spool.cpp` describes the format.
The recording of the 3.5 MB engraving is about 0.8 MB on an X4, and the recordings of drawings made of shapes and strokes are tens of kilobytes.

## Recording in steps

One curve or dashed stroke can become thousands of lines, and one line can cross every band.
If the caller has to return to the firmware's loop in the middle of an outline, it passes the writer a `Batch` (`StageIn()`).
The writer then collects lines in the batch, and each call to `DrainStep()` records some of them, and appends at most as many chunks as the caller allows.
`FinishStep()` does the same with the last chunk of each band.
Without a batch, the writer records each line as it arrives.

## Card access

The replay of a band reads single chunks from positions throughout the file.
This costs no more than reading the chunks in order, because the X4's card takes about the same time for each read of 512 bytes, at any position.
Larger requests are faster: in reads of 8 KB, the card delivers about twice as many bytes per second.
A store on the card should therefore collect several chunks for each write, as `PagePictures` and the drawing viewer do.

## Failures

`Status()` reports a failure, and the writer stops recording or replaying:

- `kNoRoom`: the recording needs more chunks than the caller provided bytes for the numbers of their bands, or the caller did not empty a full batch.
- `kStoreFailed`: the store did not append or read a chunk.
- `kBadRecord`: a chunk contains an invalid record, because the store returned wrong bytes.
  The writer never reads past the end of a damaged chunk.
  It also checks each point, because a `Filler` can calculate only with points up to `Filler::kFurthestPlace`.

## Tool and tests

`bn-svg draw --spool` reads the file once into a recording in memory, and draws each strip from it:

```
./build/host/tools/svg/bn-svg draw drawing.svg --width 240 --rows 32 --spool --out drawing.pgm
```

```
spool: ok, 5 chunks of 512 bytes, 140 lines and 8 fillings recorded
a drawing of 60 by 40, as 240 by 160 in 5 strips of 32 rows: 6 elements, 3 shapes filled, 0 stroked, 20 commands, 138 lines in all, 15488 bytes of cells
left out, or not drawn as written: text
```

The unit tests compare the replay of many drawings with the same drawings drawn directly into each band, and replay damaged recordings:

```
./build/host/tests/draw_tests --gtest_filter='Spool.*'
```

The fuzz target `spool` replays recordings made of arbitrary bytes, and the target `svg` compares recorded drawings with the same drawings drawn directly ([Fuzzing](fuzzing.md)).
