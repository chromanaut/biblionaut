# The drawing spool

Reading a drawing's file again for each strip costs the whole file each time: on the X4, the largest drawing in the public books, 3.5 MB, took 354 s in 30 bands, about 5 s of card reads and 5 s of rendering per pass.
Instead, a caller can read a drawing once, record it, and draw each strip from the recording.
Recorded this way, with the recording written 8 KB at a time and the file read 8 KB at a time, the same drawing takes 14 s from the button press to the refresh.

The X4's card reads faster the more each read asks for; reading 2 MB sequentially, it reaches 0.73 MB/s at 512 bytes per read, 0.89 MB/s at a kilobyte, 1.38 MB/s at 4 KB, 1.52 MB/s at 8 KB and 1.64 MB/s at 32 KB.
Reads of 512 bytes scattered over the file reached the same rate as sequential reads of 512 bytes: what costs time is the number of reads.
While a drawing is being recorded, the file's reads alternate with the writes of the recording, and reach less than these rates.

A renderer draws into a `Canvas` (`draw/fill.h`): it gives the lines of each shape's outline, in pixels, and then the shape's filling.
A `Filler` is one kind of `Canvas`, and draws into its strip as the lines arrive.
`SpoolWriter` (`draw/spool.h`) is another, which records them:

- **What it records**: each line, placed as a filler would place it, at 1/256 of a pixel, including the line that closes an outline that was left open; and each line once for every band of the picture whose rows it crosses, because a filler ignores a line that lies wholly above or below its strip.
  Finding those bands takes two divisions per line.
  The writer does them in 32 bits, which are wide enough for a place: the X4 divides 64-bit numbers with a software routine that is many times slower, and avoiding that routine cuts the time to record the card's nine drawings from 13.6 s to 12.5 s.
  The writer records each filling for every band that holds lines that the filling consumes.
  When `BeginBand()` and `ReplayStep()` give a band's lines and fillings back, in the order they arrived, to a filler set to that band, the filler draws the band byte for byte as it would if the drawing had been drawn into it directly.
- **Where**: each band has a 512-byte chunk in progress, in memory the caller gives.
  When a chunk is full, the writer appends it to a store that the caller supplies (`SpoolStore`: a file on a card, or memory), and records which band the chunk belongs to, in one byte for each chunk the store may hold, also in memory the caller gives.
  A band's chunks are those with its number, in the order they were appended: the writer needs nothing more to find them again.
- **Record length**: nearly all of what a drawing records is lines that continue from where the band's previous line ended, and in an engraving most of them are shorter than a pixel.
  So such a line has no type byte: the top bits of the record's first byte say that it is a continuing line and how long its steps are.
  It takes 2 bytes if it goes less than a quarter of a pixel across and half a pixel down, 3 bytes if less than four pixels each way, and 5 or 9 bytes beyond that.
  A line that starts elsewhere is preceded by a move to its start: 4 bytes if that is within eight pixels of where the previous line ended, as it is where an outline comes back into a band it left, and 7 or 9 bytes otherwise.
  A filling takes 4 to 94 bytes.
- **Sizes**: drawn 480 pixels wide in bands of 16 rows, the 3.5 MB engraving records 315,112 lines in 0.86 MB, the 1.8 MB one records 0.52 MB, and the Alice engraving 0.32 MB; the drawings of shapes and strokes record tens of kilobytes.
  That is about 2.8 bytes per line.
  On the X4, where the page is rotated onto the panel, the largest records 827 KB, written in 1.0 s and read back in 1.3 s.
- **Cost of a call**: `ReplayStep()` reads at most one chunk, searches the chunks' band bytes for the band's next chunk, passing each byte once while it gives a band back, and fills at most once.
- **Bad input**: the bytes given for the chunks' bands can be too few (`kNoRoom`), the store can fail (`kStoreFailed`), and what is read back can be damaged (`kBadRecord`); each of these is a status, and the writer never reads a damaged chunk past its end.
  The object is about a kilobyte.

`bn-svg draw --spool` reads the file once into a recording in memory, and draws each strip from it:

```
./build/host/tools/svg/bn-svg draw drawing.svg --width 240 --rows 32 --spool --out drawing.pgm
```

```
spool: ok, 5 chunks of 512 bytes, 140 lines and 8 fillings kept
a drawing of 60 by 40, as 240 by 160 in 5 strips of 32 rows: 6 elements, 3 shapes filled, 0 stroked, 20 commands, 138 lines in all, 15488 bytes of cells
left out, or not drawn as written: text
```

The unit tests record drawings and replay them in bands of 1, 7 and 16 rows and of the whole picture, and compare the result byte for byte with the same drawings drawn directly into those bands.
The drawings cover fillings of every kind, boxes, gradients, strokes and dashes, content beyond the picture's edges, elements drawn again through `<use>`, and drawings generated at random.
The tests also replay a recording damaged at random.
The renderer's fuzz target records and replays every file it is given that stays within its work cap, and compares the result in the same way.
The nine drawings timed on the X4 come out the same, byte for byte, with and without `--spool`.
