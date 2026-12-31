# The drawing spool

Reading a drawing's file again for each strip costs the whole file each time: on the X4, a drawing of 3.5 MB takes 354 s in 30 bands, about 5 s of card reads and 5 s of rendering per pass.
Instead, a caller can read a drawing once, record it, and draw each strip from the recording.
With a recording, which the caller writes 8 KB at a time while it reads the file 8 KB at a time, the same drawing takes 14 s from the button press to the refresh.

The X4's card reads faster the more bytes each read requests.
Reading 2 MB sequentially, it reaches 0.73 MB/s at 512 bytes per read, 0.89 MB/s at a kilobyte, 1.38 MB/s at 4 KB, 1.52 MB/s at 8 KB, and 1.64 MB/s at 32 KB.
Reads of 512 bytes scattered over the file reached the same rate as sequential reads of 512 bytes: the number of reads sets the time.
While the caller records a drawing, its reads of the file alternate with its writes of the recording, and reach less than these rates.

A renderer draws into a `Canvas` (`draw/fill.h`): it passes the canvas the lines of each shape's outline, in pixels, and then the shape's filling.
A `Filler` is one kind of `Canvas`, and draws into its strip as the lines arrive.
`SpoolWriter` (`draw/spool.h`) is another, which records them:

- **What it records**: each line at 1/256 of a pixel, placed as a filler would place it, including the line that closes an open outline.
  It records each line once for every band of the picture whose rows the line crosses, because a filler ignores a line that lies wholly above or below its strip.
  Finding those bands needs two divisions per line.
  The writer does them in 32 bits, which are wide enough for a place: the X4 divides 64-bit numbers with a software routine that is many times slower, and avoiding that routine cuts the time the X4 takes to record nine drawings from 13.6 s to 12.5 s.
  The writer records each filling for every band that holds lines that the filling consumes.
  When `BeginBand()` and `ReplayStep()` replay a band's lines and fillings, in the order they arrived, into a filler set to that band, the filler draws the band byte for byte as it would if the renderer had drawn the drawing into it directly.
- **Where**: each band has a 512-byte chunk in progress, in memory that the caller provides.
  When a chunk is full, the writer appends it to a store that the caller supplies (`SpoolStore`: a file on a card, or memory).
  It records which band the chunk belongs to in one byte for each chunk the store may hold, also in memory that the caller provides.
  A band's chunks are those with its number, in the order the writer appended them: the writer needs nothing more to find them again.
- **Record length**: nearly all of what a drawing records is lines that continue from where the band's previous line ended, and in an engraving most of them are shorter than a pixel.
  So such a line has no type byte: the top bits of the record's first byte mark it as a continuing line and select the size of its steps.
  Its record occupies 2 bytes if the line goes less than a quarter of a pixel across and half a pixel down, 3 bytes if less than four pixels each way, and 5 or 9 bytes beyond that.
  The writer precedes a line that starts elsewhere with a move to its start.
  The move occupies 4 bytes if the start is within eight pixels of where the previous line ended, as it is where an outline comes back into a band it left, and 7 or 9 bytes otherwise.
  A filling occupies 4 to 94 bytes.
- **Sizes**: for a drawing 480 pixels wide in bands of 16 rows, the writer records the 315,112 lines of the 3.5 MB engraving in 0.86 MB, an engraving of 1.8 MB in 0.52 MB, and an engraving of 932 KB in 0.32 MB.
  It records the drawings of shapes and strokes in tens of kilobytes.
  That is about 2.8 bytes per line.
  On the X4, where the page is rotated onto the panel, the 3.5 MB engraving's recording occupies 827 KB, which the viewer writes in 1.0 s and reads back in 1.3 s.
- **Recording in steps** lets the book viewer pause during an outline.
  The drawing maker stages up to 192 lines and one filling in a `Batch`.
  `DrainStep()` records part of that batch and remembers the next line and band.
  `FinishStep()` also writes the last chunk of each band.
  Both calls stop at the caller's limit on the number of chunks appended to the store.
  The drawing viewer continues to record directly without a batch.
- **Cost of a call**: `ReplayStep()` reads at most one chunk, searches the chunks' band bytes for the band's next chunk, and fills at most once; it examines each band byte once while it replays a band.
- **Bad input**: the memory that the caller provides for the chunks' bands can be too small (`kNoRoom`), the store can fail (`kStoreFailed`), and what the writer reads back can be damaged (`kBadRecord`).
  Each of these is a status, and the writer never reads a damaged chunk past its end.
  A move or a line in a damaged chunk can add up to a place that is further from the picture than any that the writer records.
  The replay ends there with `kBadRecord`, before it passes the line to the filler, whose arithmetic has room only for the places that a drawing can have (`Filler::kFurthestPlace`).
  The writer occupies about a kilobyte.

`bn-svg draw --spool` reads the file once into a recording in memory, and draws each strip from it:

```
./build/host/tools/svg/bn-svg draw drawing.svg --width 240 --rows 32 --spool --out drawing.pgm
```

```
spool: ok, 5 chunks of 512 bytes, 140 lines and 8 fillings recorded
a drawing of 60 by 40, as 240 by 160 in 5 strips of 32 rows: 6 elements, 3 shapes filled, 0 stroked, 20 commands, 138 lines in all, 15488 bytes of cells
left out, or not drawn as written: text
```

The unit tests record drawings and replay them in bands of 1, 7, and 16 rows and of the whole picture, and compare the result byte for byte with the same drawings drawn directly into those bands.
The drawings cover fillings of every kind, boxes, gradients, strokes and dashes, content beyond the picture's edges, elements drawn again through `<use>`, and drawings generated at random.
The tests also replay a recording damaged at random, and recordings of lines that end further away than any that the writer records.
The fuzz target `spool` replays recordings whose chunks are the input's bytes ([Fuzzing](fuzzing.md)).
The renderer's fuzz target records and replays every file it receives that stays within its work cap, and compares the result in the same way.
The nine drawings timed on the X4 come out the same, byte for byte, with and without `--spool`.
