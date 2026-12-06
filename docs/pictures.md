# Pictures

`PngReader` (`draw/png.h`) reads a PNG picture.
It is the first of the pieces that will turn a book's pictures into what a panel shows: a reader of each format gives rows of 8-bit gray, the scaler (below) makes them the size the picture is shown at, and the ditherer (`draw/dither.h`, "Fewer grays", below) brings them down to the grays a panel has.
`JpegReader` (`draw/jpeg.h`, below) is the second, `GifReader` (`draw/gif.h`, below) the third, and the picture maker (below) puts them together.
The drawing viewer shows the PNG, JPEG and GIF files on its card this way ([Drawings and pictures on the panel](drawing-viewer.md)), and the book viewer a book's pictures ([The pictures of a book's pages](page-pictures.md)).
The pieces hand rows on to one another through one interface, `RowSink` (`draw/row_sink.h`).

A picture is read from a `ByteSource`, such as an entry of the ZIP file, a piece at a time, and never held whole: first its header, then its rows, top first, each given to a `RowSink` as soon as it is whole.
All it keeps of a picture is the row being read and the one above it, which PNG's filters refer back to.

- **What it reads**: every kind of picture PNG has.
  Gray at 1, 2, 4, 8 and 16 bits a sample; colour (RGB), gray with alpha and colour with alpha (RGBA) at 8 and 16; colours from a palette at 1, 2, 4 and 8.
  Transparency by an alpha sample, by a palette's alphas, or by one gray or colour that stands for none (`tRNS`).
- **What it gives**: a byte a pixel, from black (0) to white (255), as the picture looks on white paper.
  A colour is the gray it looks, by the same rule as in a drawing (`draw/gray.h`: 0.299 of its red, 0.587 of its green and 0.114 of its blue), and a pixel that is not wholly solid is that much of its gray laid over white.
  A sample of 16 bits is taken by its high byte, and one of fewer than 8 is stretched so that its largest value is white.
  A palette index past the end of the palette is black.
- **What it leaves out**: interlaced pictures, whose rows are not whole until the last of seven passes over the picture: the header is read, and the rows refused (`kInterlaced`).
  Anything about colour itself (`gAMA`, `sRGB`, `iCCP`, `cHRM`), since what comes out is gray for paper; the colour a picture asks to be put behind it (`bKGD`), since it is laid on the page; text; and every other chunk a reader may pass over.
  An animated picture is read as its first picture, which is what its `IDAT` chunks hold.
  In the books looked at, 2,823 PNG files in all, none is interlaced and none is animated.
- **Bad input**: whatever bytes it is given, it ends in a status: `kNotPng`, `kBadHeader`, `kBadChecksum`, `kBadChunk`, `kUnknownChunk`, `kNoPalette`, `kBadData`, `kTruncated`, `kNoRoom` or `kSourceFailed`.
  Every chunk's checksum is checked.
  A wrong one ends the reading if the picture needs the chunk (`IHDR`, `PLTE`, `IDAT`), and the chunk is passed over, and counted, if not.
  A chunk's checksum comes after its bytes, so the rows made from a chunk of data have been given by the time its checksum is found wrong.
  The checksum zlib puts at the end of the data is not checked: the inflater has read it by then, as it reads ahead, and its bytes have all been through a chunk's checksum.
- **Memory**: the inflater's 32 KB window and room for two rows, both the caller's.
  A row needs the longer of its bytes, with the filter byte in front of them, and its gray, which is a byte a pixel (`PngReader::RowBytesFor()`).
  The rows of the widest picture in the library need 10,202 bytes; in the public books 29,426; 16 KB holds all but 73 of the public books' 2,435.
  The object itself is 3,048 bytes on the device, most of it the inflater.
  Reading only the header needs no window and no rows, and reads 33 bytes of the file.
- **One call's work**: `Step()` reads PNG's signature, or the start of a chunk, or up to 1 KB of one; or it asks the inflater once for up to 1 KB of a row, and if that finishes the row, undoes its filter, turns it to gray and gives it out.
  What the inflater takes is bounded by its own rule.
  Between the bytes it takes lie the ends and starts of chunks: a picture's data may be cut into chunks of any length, down to a byte, and two empty ones in a row are passed over (no encoder writes one, and none of the books' pictures has one; three in a row are refused as bad data).
  So the most a call takes, whatever the file, is 284,196 bytes, for data a byte to a chunk with two empty chunks after each (`PngReader::MostInputPerStep()`).
  Encoders write chunks of 8 KB or more but the last, and a call then takes about what the inflater does.

`bn-png` (`tools/png`) runs the reader on a file, or on every PNG in an EPUB:

```
./build/host/tools/png/bn-png read picture.png --out picture.pgm
./build/host/tools/png/bn-png read picture.png --width 480 --out small.pgm
./build/host/tools/png/bn-png header picture.png
./build/host/tools/png/bn-png book book.epub
```

`read` prints how the reading ended, the CRC-32 of the rows of gray it gave, what the header says (width, height, kind, bits a sample), how many rows it gave, the memory its rows need, how many chunks it passed over, and how many of those had a wrong checksum; with `--out`, it writes the rows as a PGM file to be looked at.
`--rows` gives it less memory for rows, and `--pieces` the file in smaller pieces.
`--width` and `--height` put the rows through the scaler, as the firmware will to show the picture at another size; with one of them, the other keeps the picture's shape.
`header` reads no more than the header, as a book's importer would.
For the logo of a book from Standard Ebooks:

```
ok 0dd98f59 342 218 gray+alpha 8 218 1370 0 0
ok 342 218 gray+alpha 8 0 33
```

and with a kilobyte for its rows:

```
no-room 00000000 342 218 gray+alpha 8 0 1370 0 0
```

and made the panel's width, when the checksum and the rows are those of the new picture:

```
ok 63611f11 342 218 gray+alpha 8 306 1370 0 0 scaled 480 306
```

`book` prints the same line for every PNG in the book, with its name, and adds them up.
For *Pride and Prejudice*, in `corpus/`:

```
ok 0dd98f59 342 218 gray+alpha 8 218 1370 0 0 epub/images/logo-2x.png
ok 3cffcd3b 220 140 gray+alpha 8 140 882 0 0 epub/images/logo.png
ok 4e9b3d89 2800 880 gray+alpha 8 880 11202 0 0 epub/images/titlepage-2x.png
ok c2934a08 1400 440 gray+alpha 8 440 5602 0 0 epub/images/titlepage.png
png_files=4 png_failed=0 png_bytes=97941 png_pixels=3185356 png_most_room=11202
```

The unit tests make pictures with zlib, of every kind and depth with every filter, and set what the reader gives beside the gray each pixel should come to, worked out a pixel at a time from its samples (`tests/support/png_builder.h`); then spoil them in each way the reader looks for, and hold every step to its bound, among them a picture whose data is a byte to a chunk.
An end-to-end test (`tests/e2e/png_tool.py`) compares `bn-png` with a second reading of the same files in Python, with Python's zlib: 400 pictures made up at random, every line the same, and 600 spoiled.
`tools/check-books.py` sets the two side by side on every PNG of a folder of books ([Real books](real-books.md)).
The reader has a fuzz target ([Fuzzing](fuzzing.md)).

## JPEG

`JpegReader` (`draw/jpeg.h`) reads a JPEG picture in the same way: from a `ByteSource`, a piece at a time, its header first and then its rows, top first, each given to a `RowSink`.
What it keeps of a picture is one row of its blocks: the 8 or 16 rows of pixels that are made at once.

- **What it reads**: baseline and extended pictures coded with Huffman codes, 8 bits a sample, gray (one component) or colour as YCbCr (three), sampled in any way the standard allows, in one scan or several; restart markers; and progressive pictures by their first scan (below).
- **What it gives**: a byte a pixel, from black (0) to white (255).
  A JPEG's gray is its first component, Y, which is 0.299 of red, 0.587 of green and 0.114 of blue, the rule `draw/gray.h` has for every picture.
  So only Y is turned back from frequencies into pixels: the colour is decoded only as far as is needed to find where Y's next block begins.
- **Smaller as it is read**: at a half, a quarter or an eighth of its size each way (`JpegReduction`), for less work and less memory.
  Each pixel is then the average of those it stands for in the block at its whole size, worked out from the block's frequencies in one transform; at an eighth that is the block's average alone.
  The transform is a product of the block with a table of cosines, down and then across, and each row of the table reads the same from either end but for its sign; so a pixel and the one opposite it in its row or column are made from the same products, which halves the multiplying and changes no number.
  On the X4 the 11 JPEGs of the card's set are read 4 to 13% sooner for it, the small ones read whole the most: 12.1 s for them all where multiplying the whole table out took 12.7 s.
  `ReductionFor()` gives the most a picture can be made smaller as it is read and still be as large as it is shown, and the scaler does the rest.
  Shown on the X4's page, 480 by 800, the rows of every JPEG in the library and the public books fit in 16 KB (15,360 bytes at the most); at their whole size the widest need 71,424.
- **Progressive pictures**: a progressive picture is coded in scans over the whole of it, each adding to every block, and none of its pixels is whole until the last; keeping every block's coefficients between scans would take about two bytes a pixel.
  Its first scan holds each block's average, which is the picture at an eighth of its size.
  So a progressive picture is read at an eighth, whatever is asked, from that scan alone, and made larger by the scaler: soft.
  The low bit of an average that a later scan would add is taken as nothing. libjpeg's `jpegtran` rewrites a progressive file as baseline without changing a coefficient.
  Of the 608 progressive JPEGs in the library and the public books, every one has such a first scan; only 27 are covers.
- **What it leaves out**: arithmetic coding, lossless and hierarchical JPEG, samples of 12 or 16 bits, four components (CMYK), colour coded as RGB, a picture whose Y is sampled less than its colour, and one whose height comes after its first scan.
  Each has its header read and is refused (`kUnsupported`).
  The orientation an Exif block gives is not looked at.
  Of the 10,008 JPEGs in the library and the public books, the two that are CMYK are the only ones refused, and every Exif orientation is upright.
- **Bad input**: whatever bytes it is given, it ends in a status: `kNotJpeg`, `kBadMarker`, `kBadHeader`, `kBadTable`, `kBadScan`, `kUnsupported`, `kBadData`, `kTruncated`, `kNoRoom` or `kSourceFailed`.
  Bytes between segments that are not a marker are passed over and counted, as other readers do.
  Inside a scan, a code that no table has, a coefficient past a block's end, or a restart marker other than the one due is bad data; coded data that runs into the end of the file, or into the picture's end marker, is cut short.
  The rows of the blocks finished before either have been given.
- **Memory**: room for one row of blocks, the caller's (`JpegReader::RowBytesFor()`), and the object itself, which holds eight tables of Huffman codes, four of quantization and a block's numbers: 9,052 bytes on the device.
  Reading only the header needs no room; the source is read 512 bytes at a time, and a header is in the first 512 bytes unless segments of metadata come before it.
- **One call's work**: `Step()` reads JPEG's first marker; or passes over up to 1 KB between segments, finding a marker; or reads one table, a frame or scan header, or up to 1 KB of a segment that is passed over; or passes over up to 1 KB of a scan that is not read; or decodes up to eight of a scan's units of blocks and turns Y's blocks among them into pixels; or gives one row.
  So the most a call takes, whatever the file, is 34,096 bytes: eight units of ten blocks, each of whose coefficients has the longest code and the most bits there can be, every byte of it 0xFF and so followed by a 0, and what is read ahead (`JpegReader::MostInputPerStep()`).

`bn-jpeg` (`tools/jpeg`) runs the reader on a file, or on every JPEG in an EPUB:

```
./build/host/tools/jpeg/bn-jpeg read picture.jpg --out picture.pgm
./build/host/tools/jpeg/bn-jpeg read picture.jpg --width 480 --out small.pgm
./build/host/tools/jpeg/bn-jpeg read picture.jpg --reduce 8
./build/host/tools/jpeg/bn-jpeg header picture.jpg
./build/host/tools/jpeg/bn-jpeg book book.epub
```

`read` prints how the reading ended, the CRC-32 of the rows of gray it gave, what the header says (width, height, kind), how many times smaller it was read, how many rows it gave, the memory its rows need, and how many segments and scans it passed over and bytes between segments that were not a marker; with `--out`, it writes the rows as a PGM file to be looked at.
`--reduce` reads it smaller; `--width` and `--height` put the rows through the scaler, read at the reduction the firmware would take for that size.
`--rows` and `--pieces` are as `bn-png`'s.
For the cover of *Pride and Prejudice* from Standard Ebooks, in `corpus/`:

```
ok 34521b35 1400 2100 4:2:0 1 2100 22528 1 0 0
ok 1400 2100 4:2:0 512
```

and made the panel's width, read at a half on the way:

```
ok 1194a0f2 1400 2100 4:2:0 2 720 5632 1 0 0 scaled 480 720
```

and the same cover made progressive by `jpegtran`, read at an eighth from its first scan:

```
ok 0a856cdf 1400 2100 progressive-4:2:0 8 720 352 1 0 0 scaled 480 720
```

`book` prints the same line for every JPEG in the book, with its name, and adds them up.
For *Moby Dick* from the IDPF's samples, in `corpus/`:

```
ok 65840f70 646 902 4:4:4 1 902 5184 5 0 0 OPS/images/9780316000000.jpg
ok 64de40f2 840 1380 gray 1 1380 6720 4 0 0 OPS/images/Moby-Dick_FE_title_page.jpg
jpeg_files=2 jpeg_failed=0 jpeg_bytes=453855 jpeg_pixels=1741892 jpeg_most_room=6720
```

The unit tests make pictures from the coefficients of their blocks, of every kind the reader reads, and set what it gives beside what those coefficients come to in real numbers: T.81's inverse transform a pixel at a time, and at a half and a quarter the average of the whole block's pixels (`tests/support/jpeg_builder.h`); within a gray, and at an eighth exactly.
One test holds every pixel, at the whole size, a half and a quarter, to the number that multiplying the block by the whole of a table comes to, in whole numbers rounded as the reader rounds them, with tables the test makes from the cosines for itself.
Then pictures of each kind it refuses, and pictures spoiled in each way it looks for, every step held to its bound.
An end-to-end test (`tests/e2e/jpeg_tool.py`) compares `bn-jpeg` with a second reading of the same files in Python, of pictures made up at random by an encoder of its own: 160 of every kind the reader reads, each the same line for line and byte for byte at an eighth and within a gray at the other sizes; 12 of the kinds it refuses; and 300 spoiled.
`tools/check-books.py` sets the two side by side, at an eighth and byte for byte, on every JPEG of a folder of books ([Real books](real-books.md)).
The reader has a fuzz target ([Fuzzing](fuzzing.md)).

## GIF

`GifReader` (`draw/gif.h`) reads a GIF picture in the same way: from a `ByteSource`, a piece at a time, its header first and then its rows, top first, each given to a `RowSink`.
What it keeps of a picture is the row being read, and the tables its compressed data is undone with.

- **What it reads**: the first image of a file of either version, `GIF87a` or `GIF89a`, in its own colour table or the file's global one, at every code size GIF has (2 to 8 bits a code to begin with, growing to 12).
  An image that does not fill the screen lies where its descriptor puts it, and what of it reaches past the screen is left out.
- **What it gives**: a byte a pixel, from black (0) to white (255), as PNG's reader gives them: a colour as the gray it looks (`draw/gray.h`).
  The colour that the image's Graphic Control Extension, the last before it, says stands for none is white, and so is the screen where the image does not lie.
  An index past the end of the colour table, or where there is no table, is black.
- **What it leaves out**: interlaced images, whose rows come in four passes over the whole of the image: the header is read, and the rows refused (`kInterlaced`) once the image's descriptor says it is one.
  Every image after the first: an animated picture is read as its first, and the rest of the file is not read.
  The screen's background colour and its aspect ratio, since the picture is laid on the page; and comments, text drawn over the picture and applications' extensions, which are passed over and counted.
- **Bad input**: whatever bytes it is given, it ends in a status: `kNotGif`, `kBadHeader`, `kBadBlock`, `kNoImage`, `kBadData`, `kTruncated`, `kInterlaced`, `kNoRoom` or `kSourceFailed`.
  A code that cannot come where it does (a code of the table's before the table has any, or one past the next it will give) and a code size GIF has not are bad data.
  Compressed data that ends before the image's last pixel, by its end code or by its last block, is cut short, as a file that ends is; the rows before were given.
  What comes after the image's last pixel is not read.
- **Memory**: the tables its compressed data is undone with, 16 KB (`GifReader::kTableBytes`), and room for one row, a byte a pixel (`GifReader::RowBytesFor()`), both the caller's.
  The object itself is 648 bytes on the device, most of it the colour table as grays and a block of the data.
  Reading only the header needs neither, and reads 13 bytes of the file.
- **One call's work**: `Step()` reads the signature and the screen's descriptor; or a colour table; or the start of a block, with an extension's label or an image's descriptor; or one block of an extension; or the image's code size; or gives a row of the screen above or below the image, which is white; or undoes up to 1,024 of the image's pixels from up to 1 KB of its compressed data, and gives the row if that completes one.
  The data is in blocks of 1 to 255 bytes, each after its length, so the most a call takes, whatever the file, is 2,304 bytes, for data in blocks of one byte (`GifReader::MostInputPerStep()`).

`bn-gif` (`tools/gif`) runs the reader on a file, or on every GIF in an EPUB:

```
./build/host/tools/gif/bn-gif read picture.gif --out picture.pgm
./build/host/tools/gif/bn-gif read picture.gif --width 480 --out large.pgm
./build/host/tools/gif/bn-gif header picture.gif
./build/host/tools/gif/bn-gif book book.epub
```

`read` prints how the reading ended, the CRC-32 of the rows of gray it gave, what the header says (the screen's width and height, its version, and the entries of its global colour table), how many rows it gave, the memory its row needs, and how many extensions before the image it passed over; with `--out`, it writes the rows as a PGM file to be looked at.
`--rows`, `--pieces`, `--width` and `--height` are as `bn-png`'s.
`header` reads no more than the header, as a book's importer would.
No book in `corpus/` has a GIF, so these are of a drawing of rings made for the purpose, 120 by 80, with a colour that stands for none and a comment:

```
ok 5a492e32 120 80 89a 16 80 120 1
ok 120 80 89a 16 13
```

and made four times as wide:

```
ok 9f595e40 120 80 89a 16 320 120 1 scaled 480 320
```

`book` prints the same line for every GIF in the book, with its name, and adds them up; for a ZIP file of the drawing and a smaller picture of `GIF87a`:

```
ok 5a492e32 120 80 89a 16 80 120 1 OEBPS/images/rings.gif
ok a73e49d1 32 24 87a 4 24 32 0 OEBPS/images/squares.gif
gif_files=2 gif_failed=0 gif_bytes=887 gif_pixels=10368 gif_most_room=120
```

The unit tests make pictures with an LZW encoder of their own, at every code size, with clear codes where encoders put them and elsewhere and with the table left to go on full, and set what the reader gives beside the gray each pixel of the screen should come to, worked out a pixel at a time (`tests/support/gif_builder.h`): with tables of each kind, a colour for none, extensions to pass over, and an image anywhere on the screen or past it.
Then files spoiled in each way the reader looks for, every step held to its bound, among them data in blocks of a byte.
An end-to-end test (`tests/e2e/gif_tool.py`) compares `bn-gif` with a second reading of the same files in Python, whose table keeps each code's whole string: 300 pictures made up at random by an encoder of its own, every line and row the same, and 500 spoiled; and scales some of them, every pixel within a gray of a working-out in real numbers.
`tools/check-books.py` sets the two side by side on every GIF of a folder of books ([Real books](real-books.md)).
The reader has a fuzz target ([Fuzzing](fuzzing.md)).

## A picture's size

Importing a chapter writes in it how large each picture it shows is ([Importing a chapter](chapter-import.md)), and asks for that through an interface of `core`, `core::PictureSizer` (`core/picture_size.h`), since `epub` does not use `draw`.
`draw::PictureSizes` (`draw/picture_size.h`) is that interface over the readers here: it is given a picture's file from its first byte and its kind, and reads no more of it than says how large it is.

- **PNG**: the header, which has to be the file's first chunk, as `PngReader` reads it with no room for rows.
- **JPEG**: the frame header, as `JpegReader` reads it with no room for rows; the segments before it are passed over a piece at a step.
  A header the reader takes is a size whether or not the picture is one it draws: of 12 bits, of four components, coded arithmetically.
- **GIF**: the logical screen's width and height, the two numbers after the signature (`GIF87a` or `GIF89a`), low byte first, which is the size `GifReader` gives a picture.
  Nothing else of the file is read.
- **SVG**: the first element's size as the drawing viewer sizes a drawing (`SvgSize::Natural()`): its `width` and `height` in something other than a percentage, one that is missing taken from the other and the shape of its `viewBox`, the box's where both are missing, and 300 by 150 where it says nothing.
  Rounded to the nearest pixel, and one at the least.
  Only as much of the file is read as holds its first tag.

A file its reader does not take for one of its kind, a size of nothing, or another kind, has no size.
A step takes 1,540 bytes of the file at the most (`kMostBytesPerStep`: a JPEG segment's piece and what the reader holds back), and does one call of a reader or reads once.
Its memory is itself, the readers of PNG and JPEG with no room for rows, one of SVG, and 512 bytes of a drawing's text.

The unit tests read each kind's size from files the tests make, a byte at a time and whole, past 40 KB of segments before a JPEG's frame and 100 KB of a drawing after its first tag, and refuse a file of another kind, cut short, or of a size of nothing.
The fuzz target `picture_size` reads whatever it is given as the kind it says, in two kinds of pieces and each time after a picture of a size, and holds it to what the readers say of the file read whole.

## Scaling

`Scaler` (`draw/scale.h`) makes a picture larger or smaller a row at a time.
It is a `RowSink`, so a reader of pictures gives it its rows as it reads them, and it gives the rows of the picture at the new size to another `RowSink`.
It keeps nothing of the picture but what the rows still to come need: two rows of the new width at the most.

- **Smaller**: each new pixel is the average of the old pixels it covers, each counted by how much of it is covered.
  No old pixel is left out, so a line one pixel wide in a large picture is still there in a small one, lighter for being spread.
- **Larger**: each new pixel is a blend of the two old pixels nearest its middle, by how near each is (bilinear).
  Past the middle of the first or last old pixel, that pixel is used as it is.
- **Each direction by itself**, so a picture can be made narrower and taller at once; the same size is the picture as it is.
- **The grays as they are stored** are averaged, not the light they stand for: a picture's grays are already spaced so that their steps look about even, and averaging them as they are keeps the thin dark lines of diagrams and formulas darker.
- **Whole numbers**, rounded three times, each to the nearest with a half up: a blend's weight to 4096ths of the way, a row made the new width to 256ths of a gray, and each new pixel to a gray.
  Every new pixel is within a gray of the same working-out in real numbers.
  The sums stay inside 32 bits for sides of up to 65,535.
- **No division for each pixel**: each number that every pixel of a row is divided by (the old width, the units of a new row, twice the new size for a blend's weight) is made once into a multiplier and two shifts (`draw/divide.h`), by Torbjörn Granlund and Peter L. Montgomery's method, which gives the quotient division gives for every 32-bit number.
  The old row is walked once, by a loop for each way of scaling, with nothing decided again for each pixel.
  On the X4 that made scaling twice as fast, every pixel coming out as before.
- **Memory**: the caller's, nine bytes for each pixel of the new width (4,320 for the panel's 480).
- **One call's work**: `Row()` goes over the old row once and the new width once, and gives nothing out; `Step()` makes one new row and gives it out.
  One old row can be needed by several new ones when a picture is made taller, so all the new rows an old row has made ready are given out before the next old row is taken; one given before then stops the scaling (`kOutOfTurn`).
  After each step of the reader, the caller calls `Step()` until it gives nothing.

Its unit tests set it beside a working-out of the same picture in real numbers, at 300 sizes made up at random and at the sizes a book's pictures meet, and hold it within a gray of it; and beside its three roundings worked out from exact fractions, at 400 more, where every pixel has to be the same.
A picture of one gray stays that gray at any size, the same size is the picture byte for byte, and the largest sides keep their sums inside 32 bits.
The end-to-end test scales 82 of its pictures with `bn-png` and holds every pixel within a gray of a working-out in Python.
The scaler has a fuzz target ([Fuzzing](fuzzing.md)).
The divisions' multipliers are held to division itself: for every divisor up to 70,000 at the numbers where a quotient changes, for every number up to 2^22 and a step through the rest by eight divisors, for every power of two and the numbers either side of it, and for a million divisions at random.

## Fewer grays

`Ditherer` (`draw/dither.h`) turns rows of 256 grays into as many levels as a panel shows, from two up, in place.
Each pixel becomes the nearest level to its gray and what was carried to it, and what is left over is carried on as Floyd and Steinberg did it: seven sixteenths to the next in the row, and three, five and one to the three below.
So a patch comes out, on the whole, as light as it was, and a gray between two levels as a mixture of them.
Rows are given from the top, as strips make them: what is carried down from the last row of one strip goes into the first of the next.
The memory it carries in is the caller's, two rows of 16-bit numbers.
The gray of each level is looked up, in a table made when it begins.
A pixel that is white or black with nothing carried to it is passed over, being a level already and leaving nothing to carry on: most of a page of text or of a drawing.
On the X4, as the viewer times it, with a row's packing into bits after it: 0.91 µs a pixel over 20 photographs and engravings, where working each gray out by a division took 1.11; and 0.14 to 0.19 s for a page of a drawing, where passing over nothing took 0.31.
The unit tests hold it to patches as light as their grays, a ramp as light as it was column by column, levels already levels left alone, only levels coming out, and pixel for pixel to the same sums done the plain way.

## Making a picture

`PictureMaker` (`draw/picture_maker.h`) is the pieces above put together, as both viewers that show a picture use them ([Drawings and pictures on the panel](drawing-viewer.md), [A book on the panel](book-viewer.md)): a PNG, JPEG or GIF file read, made the size it is shown and dithered to a panel's levels, its rows given out from the top, each as it is made.

```
BeginHeader(source, kind); while (Step()) {}           // how large it is
Make(source, width, height, levels, sink); while (Step()) {}
```

- **Twice from its start**: the header is read alone, so that the size a picture is shown can depend on how large it is, and then the file is read through again from its start, which a caller reading a ZIP entry opens again.
  A JPEG is read as small as it can be and still be as large as it is shown (`JpegReader::ReductionFor()`).
  A GIF is read as its first image, on white, the size of its screen.
- **What it gives**: a byte a pixel, each the gray of its level, 0 for black and 255 for white; the row stays the sink's until the next step.
  A picture is finished (`Finished()`) once every row is given and the file has been read to its end, so that what comes after its rows is checked as well.
- **What it refuses**: a kind of file that is none of the three (`kNotMade`), an interlaced PNG or GIF (`kInterlaced`), one whose rows as they are read need more than the room given (`kNoRoom`, and `RowRoom()` says how much they need), a size of nothing or wider than its memory (`kBadSize`), and a picture of more than 16,777,216 pixels, 4096 by 4096, as its header says (`kTooLarge`, `PictureMaker::kMostPixels`).
  A GIF's header does not say whether its rows are interlaced, as a PNG's does: `Make()` takes an interlaced GIF, and its steps end with `kInterlaced` once the image's own descriptor says so, before any row.
  A file its reader stops on is `kUnreadable`, and `ReaderStatusName()` says why, in the reader's words: "truncated", "not png", "unsupported".
- **Memory**: the caller's (`PictureMaker::Memory`): PNG's 32 KB window, in which a GIF's 16 KB of tables are undone, the room for a picture's rows as it is read, and for the widest picture made the scaler's nine bytes a pixel and two more rows, a byte a pixel and two 16-bit numbers.
  The object holds the three readers, the scaler and the ditherer: 13,344 bytes on the device.
- **One call's work**: `Step()` gives out one row of the picture at its new size, made and dithered, if one is ready; else it takes one step of the reader, which takes at most `MostInputPerStep()` from its source and gives one row at the most, which the scaler takes as it comes.
  How many steps there are is the picture's: about one for each of its rows and each new one, and the steps of reading what lies between.
- **The work of a picture** grows with its pixels, and a few bytes of a file can make very many: a GIF's screen is white where its image is not, so 35 bytes can ask for 16384 by 65535; LZW's codes for one colour give thousands of pixels each; and a PNG's rows of one gray compress a thousand to a byte.
  Without a limit, such a picture would take minutes on the X4, its page not shown until then, where a cover of a few megapixels takes a second or two and a photograph of 4 megapixels, the slowest the drawing viewer has been timed on, 13 s.
  So a picture of more than `kMostPixels` is refused as soon as its header is read: several times as many pixels as any picture in a book is likely to have, and the slowest of them, a 16-bit PNG with transparency, about as long on the X4 as that photograph (worked out from desktop timings and the photograph's).
  A JPEG is refused at its whole size, not the size it would be read at, since every block of it is decoded.
- **Timed**, given a clock: reading, scaling and dithering, each by itself, and none of the sink's own time.

The unit tests hold it to a picture of levels made its own size coming out as it is; to what the reader, the scaler and the ditherer give one after another, at three sizes; to a JPEG read at a quarter; to a GIF's first image on white, of either version, and a GIF made at three sizes as a PNG of the same grays is; to each refusal and what it says, an interlaced GIF's among them, and a GIF, PNG and JPEG of a pixel more than the most refused once their headers are read and of the most not; to a PNG and a GIF cut short not finished; to one row a step and the reader's bound, for a GIF in blocks of a byte; and to none of the sink's time in its own.
It has a fuzz target ([Fuzzing](fuzzing.md)), which makes the PNG and JPEG targets' seeds and GIFs of its own at sizes, levels and rooms of its own and holds each step to its bound and one row, the rows to their order, their width and their number, and every pixel to one of the levels.
