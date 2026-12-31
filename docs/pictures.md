# Pictures

The pieces in this document turn a book's pictures into what a panel shows.
A decoder for each format produces rows of 8-bit gray, the scaler ([Scaling](#scaling)) resizes them to the size at which the picture is shown, and the ditherer (`draw/dither.h`, [Dithering](#dithering)) reduces them to the gray levels the panel has.
`PngReader` (`draw/png.h`) is the first decoder, `JpegReader` (`draw/jpeg.h`, [JPEG](#jpeg)) is the second, and `GifReader` (`draw/gif.h`, [GIF](#gif)) is the third.
The picture maker ([Making a picture](#making-a-picture)) combines them.
The drawing viewer uses these pieces to show the PNG, JPEG, and GIF files on its card ([Drawings and pictures on the panel](drawing-viewer.md)), and the book viewer uses them to show a book's pictures ([Page pictures](page-pictures.md)).
The pieces pass rows to one another through one interface, `RowSink`, except that the PNG reader, which has no room for a whole row of gray, passes a row a part at a time through another, `RowPieceSink` (both in `draw/row_sink.h`).

## PNG

`PngReader` reads a picture from a `ByteSource`, such as an entry of the ZIP file, a piece at a time, and never holds the whole picture in memory.
It reads the header first and then the rows, top first, and passes each row to a `RowPieceSink`, up to 1,024 pixels at a time, as soon as the row is complete.
It keeps one row.
PNG's filters refer back to the row above the one being decoded, and each decoded byte takes the place of the byte above it.
Only the filter of the next pixel still refers to that byte, so the PNG reader keeps the bytes of one pixel besides.

- **Supported pictures**: every kind of picture PNG has.
  Grayscale at 1, 2, 4, 8, and 16 bits per sample; truecolor (RGB), grayscale with alpha, and truecolor with alpha (RGBA) at 8 and 16 bits; indexed color from a palette at 1, 2, 4, and 8 bits.
  Transparency from an alpha sample, from a palette's alpha values, or from a single gray or color value that marks transparent pixels (`tRNS`).
- **Output**: one byte per pixel, from black (0) to white (255), as the picture looks on white paper.
  The PNG reader converts a color to the gray it looks by the same rule a drawing uses (`draw/gray.h`: 0.299 of its red, 0.587 of its green, and 0.114 of its blue).
  It composites a pixel that is not fully opaque over white, in proportion to its alpha.
  It uses the high byte of a 16-bit sample, and scales a sample of fewer than 8 bits so that its largest value is white.
  A palette index past the end of the palette decodes as black.
- **Not supported**: interlaced pictures, whose rows are complete only after the sixth or seventh of the seven Adam7 passes over the whole picture.
  The PNG reader reads their header and rejects their rows (`kInterlaced`).
  The PNG reader ignores the color-management chunks (`gAMA`, `sRGB`, `iCCP`, `cHRM`), because its output is gray for paper.
  It ignores the background color that a picture specifies (`bKGD`), because the picture is laid on the page.
  It also skips text chunks and every other chunk that a decoder is allowed to skip.
  It reads an animated picture as its first picture, which its `IDAT` chunks hold.
  Books rarely contain an interlaced or an animated PNG file.
- **Invalid input**: whatever bytes `PngReader` receives, reading ends in a status: `kNotPng`, `kBadHeader`, `kBadChecksum`, `kBadChunk`, `kUnknownChunk`, `kNoPalette`, `kBadData`, `kTruncated`, `kNoRoom`, or `kSourceFailed`.
  The PNG reader checks every chunk's CRC.
  A wrong CRC ends the reading if the picture needs the chunk (`IHDR`, `PLTE`, `IDAT`); otherwise the PNG reader skips the chunk and counts it.
  A chunk's CRC follows its data, so by the time the PNG reader finds that a data chunk's CRC is wrong, it has already passed on the rows decoded from that chunk.
  After the last row, the PNG reader reads the rest of the picture's data, to the end of its last `IDAT` chunk, so that it checks the CRC of every chunk of data.
  A wrong CRC there ends the reading in `kBadChecksum`, although every row has gone out, and the picture maker then reports the picture as unreadable.
  Where the file ends inside the data after the last row, the picture is whole, and that chunk has no CRC to check.
  The PNG reader reads nothing after the data but the start of the chunk that follows it, which tells it that the data has ended.
  The PNG reader does not check the checksum that zlib puts at the end of the compressed data.
  By then the inflater has already read it, because the inflater reads ahead, and every byte of the data has passed a chunk's CRC check.
- **Memory**: the inflater's 32 KB window, and room for a row's bytes and for 1 KB more, both supplied by the caller (`PngReader::RowBytesFor()`).
  The inflater puts the row's next bytes in that kilobyte, and once the row is complete, the PNG reader converts the row's pixels to gray there, a part at a time.
  A row shorter than 1 KB needs only as much again as its own bytes and the filter-type byte in front of them.
  The rows of the widest PNG picture in `corpus/` need 6,624 bytes ([Real books](real-books.md)).
  So 16 KB holds the rows of every PNG picture in `corpus/`.
  The object itself is 3,068 bytes on the device, most of it the inflater.
  Reading only the header needs no window and no rows, and reads 33 bytes of the file.
- **Work per call**: each call of `Step()` does one of the following things.
  It reads the PNG signature, the start of a chunk, or up to 1 KB of a chunk.
  Or it requests up to 1 KB of a row from the inflater, once, and reverses the row's filter for those bytes; if that completes the row, the PNG reader converts the row to gray and passes it on.
  Or, after the last row, it reads up to 1 KB of the rest of one data chunk, after the CRCs and starts of the chunks that end before those bytes.
  The inflater's own bound limits the compressed bytes that the inflater consumes.
  Chunk boundaries lie between those bytes: a picture's data may be split into `IDAT` chunks of any length, down to one byte, and the PNG reader skips up to two consecutive empty `IDAT` chunks.
  No encoder writes an empty `IDAT` chunk, and the PNG reader rejects three consecutive empty `IDAT` chunks as invalid data.
  So, whatever the file, one call consumes at most 284,196 bytes, for data stored one byte per chunk with two empty chunks after each (`PngReader::MostInputPerStep()`).
  Encoders write every `IDAT` chunk except the last at 8 KB or more, and for such a file a call consumes about as much as the inflater does.

`bn-png` (`tools/png`) runs `PngReader` on a file, or on every PNG in an EPUB:

```
./build/host/tools/png/bn-png read picture.png --out picture.pgm
./build/host/tools/png/bn-png read picture.png --width 480 --out small.pgm
./build/host/tools/png/bn-png header picture.png
./build/host/tools/png/bn-png book book.epub
```

`read` prints the status the reading ended with, the CRC-32 of the gray rows it produced, the header's fields (width, height, kind, bits per sample), the number of rows it produced, the memory its rows need, the number of chunks it skipped, and how many of those had a wrong CRC.
With `--out`, it writes the rows to a PGM file for viewing.
`--rows` reduces `PngReader`'s memory for rows, and `--pieces` feeds it the file in smaller pieces.
`--width` and `--height` pass the rows through the scaler, as the firmware does to show the picture at another size; when only one of them is given, the tool keeps the picture's aspect ratio.
`header` reads only the header, as a book's importer would.
`bn-png`, `bn-jpeg`, and `bn-gif` share the code of their commands, their common options, and the line they print (`tools/support/picture_tool.h`).
Each tool adds its format's reader, the fields of its header, its counts, and any options of its own.
For the logo of a book from Standard Ebooks:

```
ok 0dd98f59 342 218 gray+alpha 8 218 1369 0 0
ok 342 218 gray+alpha 8 0 33
```

With a kilobyte for its rows:

```
no-room 00000000 342 218 gray+alpha 8 0 1369 0 0
```

Scaled to the panel's width, where the checksum and the row count are those of the scaled picture:

```
ok 63611f11 342 218 gray+alpha 8 306 1369 0 0 scaled 480 306
```

`book` prints the same line for every PNG in the book, followed by its name, and then a line of totals.
For *Pride and Prejudice*, in `corpus/`:

```
ok 0dd98f59 342 218 gray+alpha 8 218 1369 0 0 epub/images/logo-2x.png
ok 3cffcd3b 220 140 gray+alpha 8 140 881 0 0 epub/images/logo.png
ok 4e9b3d89 2800 880 gray+alpha 8 880 6624 0 0 epub/images/titlepage-2x.png
ok c2934a08 1400 440 gray+alpha 8 440 3824 0 0 epub/images/titlepage.png
png_files=4 png_failed=0 png_bytes=97941 png_pixels=3185356 png_most_room=6624
```

The unit tests use zlib to build pictures of every kind and bit depth with every filter type (`tests/support/png_builder.h`).
They compare `PngReader`'s output with the gray that each pixel should have, computed one pixel at a time from its samples.
They read rows longer than 2 KB of every kind with each filter, so that the pieces in which `PngReader` decodes a row begin and end inside pixels.
They then corrupt the pictures in each way that the PNG reader checks for, and hold every step to its bound, including a picture whose data is stored one byte per chunk.
An end-to-end test (`tests/e2e/png_tool.py`) compares `bn-png` with an independent Python decoder that uses Python's zlib (`tests/e2e/reference/png.py`).
It checks 400 randomly generated pictures, on which every line must match, and 600 corrupted ones.
`tools/check-books.py` compares the two decoders on every PNG in a folder of books ([Real books](real-books.md)).
The PNG reader has a fuzz target ([Fuzzing](fuzzing.md)).

## JPEG

`JpegReader` (`draw/jpeg.h`) reads a JPEG picture in the same way: from a `ByteSource`, a piece at a time, the header first and then the rows, top first, passing each row to a `RowSink`.
It keeps one MCU row of the picture: the rows of pixels that it decodes together, 8 to 32 at full size and fewer when it decodes smaller.
It can also read the picture from a `core::ByteStore` (`core/byte_store.h`, [Storage](storage.md#file-access)), a file that it reads at any offset, which it needs to read every scan of a progressive picture (below).

- **Supported pictures**: baseline and extended sequential pictures with Huffman coding and 8 bits per sample.
  They may be grayscale (one component) or YCbCr color (three components), with any sampling factors the standard allows, in one scan or several.
  The JPEG reader also handles restart markers.
  It reads a progressive picture by every scan that holds Y from a `ByteStore`, and by its first scan from a `ByteSource` (below).
- **Output**: one byte per pixel, from black (0) to white (255).
  A JPEG's gray is its first component, Y (luma), which is 0.299 of red, 0.587 of green, and 0.114 of blue: the rule that `draw/gray.h` applies to every picture.
  So the JPEG reader turns only the Y component's coefficients back into pixels.
  It decodes the chroma components only as far as it must to find where Y's next block begins.
- **Downscaling while decoding**: the JPEG reader can decode a picture at a half, a quarter, or an eighth of its size in each dimension (`JpegReduction`), which saves work and memory.
  Each output pixel is then the average of the full-size pixels it covers in the block, computed from the block's DCT coefficients in one transform.
  At an eighth, that is the block's average alone, which the block's DC coefficient provides.
  The transform multiplies the block by a table of cosines, first down the columns and then across the rows.
  Each row of the table has the same values read from either end, apart from their sign, so a pixel and its mirror pixel in the same row or column are computed from the same products.
  This halves the multiplications and changes no result.
  With it, the X4 decodes each of 11 JPEGs 4 to 13% faster than with a transform that multiplies out the whole table, and the small pictures, which the JPEG reader decodes at full size, gain the most: 12.1 s for all of them, against 12.7 s.
  At full size, `WholeLine()` also reuses products across pairs of pixels.
  Frequencies 0 and 4 have the same weight up to sign, so the reader adds or subtracts their coefficients before multiplying.
  Frequencies 2 and 6 supply two more sums that the reader can reuse with either sign.
  This takes 22 multiplications per complete row or column, down from 32, with the same rounding and limits after each pass.
  The reader still fills a block from its average alone when all the other coefficients are zero.
  In three cold book switches per build on the X4, median reading time for the 350 by 500 JPEG fell from 280 to 218 ms.
  `ReductionFor()` returns the largest reduction at which the decoded picture is still at least as large as its displayed size, and the scaler does the rest.
  At the size of the X4's page, 480 by 800, the rows of a book's JPEGs normally fit in 16 KB.
  At full size, the rows of the widest JPEG in `corpus/` need 40,960 bytes ([Real books](real-books.md)).
  `ReductionThatFits()` returns the same reduction where the rows fit in the caller's room, and otherwise the next one at which they do.
  The decoded picture is then smaller than its displayed size, and the scaler enlarges it.
  For example, the rows of a 4:2:0 JPEG 1,040 pixels wide need 16,640 bytes at full size, so in 16 KB it is decoded at a half and enlarged from 520 pixels.
- **Progressive pictures**: a progressive JPEG is coded in scans over the whole picture, each of which adds to every block, and no pixel is final until the last scan.
  Keeping every block's coefficients between scans would need about two bytes per pixel.
  The JPEG reader keeps one block's coefficients instead, in one of two ways (`JpegScans`).
- **Every scan, from a `ByteStore`** (`JpegScans::kAll`): a scan changes a block only from the block's earlier coefficients and from what the scan itself carries from one block to the next.
  Every scan of Y visits Y's blocks in the same order, except a DC scan that also holds the chroma components, which visits them an MCU at a time.
  So the JPEG reader first reads the file from its start to its end, and records where the data of each scan that holds Y begins, with a copy of the Huffman tables that the scan uses.
  It skips a scan that holds only chroma, and never reads it again.
  Then it reads the recorded scans in step, each from its own offset in the file, through a buffer of its own.
  For each MCU row, it reads the row's DC values from the DC scans into a row of 16-bit values.
  Then, for each of Y's blocks, it applies every AC scan in the file's order, multiplies the finished coefficients by their quantization steps, and turns the block into pixels with the transform that it uses for any other picture.
  The rows are exactly those of a baseline picture with the same coefficients, at every reduction.
  At an eighth, the JPEG reader reads only the DC scans.
  For each scan in turn, it works on a block only as far as the last coefficient to which the scans before it gave a value, because every coefficient after that one is 0.
  A scan that refines carries one bit for each coefficient that already has a value, so in a run of blocks to which the scan adds no coefficient, a block with no value in the scan's range needs none of the scan's data.
- **Reads of the file**: a card delivers several sectors faster in one read than in one read each.
  On the X4, a read of one sector takes 0.78 ms and a read of eight takes 3.5 ms (measured on the device).
  So the JPEG reader reads a file whose every scan it reads up to 4,096 bytes at a time (`kFileBytes`).
  While it looks for the scans, it reads the file through the caller's room for rows, which holds no row until then, if that room holds at least two sectors.
  Once it has found the last scan, it divides what is left of the room for scans equally among the recorded scans, as their buffers: each a whole number of sectors, at least one and at most eight.
  Every read ends on a multiple of 512 bytes in the file, so a card reads whole sectors after the first read from an offset.
  Each of those buffers begins at a multiple of four bytes in memory, which is where a card's driver transfers whole sectors without copying them.
- **The memory for scans**: what the JPEG reader records is in memory that the caller supplies.
  A scan needs 92 bytes on the device, 912 bytes for each Huffman table that it uses and no earlier recorded scan uses unchanged, and a buffer of at least 512 bytes (the first two measured with the firmware's compiler).
  The DC values need two bytes for each of Y's blocks in an MCU row.
  The six scans of Y that libjpeg's encoder writes by default need about 10 KB for a picture 1,400 pixels wide, and in 32 KB each of the six has a buffer of 4,096 bytes (calculated from those sizes).
  The JPEG reader records at most 16 scans (`kMostScans`).
  It leaves out a scan that it has no room to record with a buffer of 512 bytes, and every scan of Y after it (`ScansLeftOut()`), since a later scan refines what an earlier one holds.
  The rows are then the picture as the recorded scans leave it: the whole picture, less exact.
  `ScanBytesFor()` returns the least room: the row of DC values, and one DC scan with a table for each component.
  With less, the reading ends with `kNoRoom`.
  A picture has rows only if a recorded scan holds the first bits of Y's DC values: without one, the reading ends with `kTruncated`, or with `kNoRoom` if the JPEG reader left that scan out.
- **The first scan alone, from a `ByteSource`** (`JpegScans::kFirst`), which yields its bytes only once: the first scan that holds Y's DC coefficients provides each block's average, which is the picture at an eighth of its size; the JPEG reader skips any scan before it.
  So the JPEG reader decodes a progressive picture at an eighth, whatever reduction the caller requests, from that scan alone, and where the picture is shown larger than an eighth, the scaler enlarges it: the result is soft.
  The JPEG reader treats as zero the low bits of each DC value that a later successive-approximation scan would add.
  The `jpegtran` program from libjpeg rewrites a progressive file as baseline without changing a coefficient.
  The progressive JPEGs in books have such a first scan, and few of them are covers.
- **Not supported**: arithmetic coding, lossless and hierarchical JPEG, samples of 12 or 16 bits, four components (CMYK), color coded as RGB, a picture whose Y is sampled at a lower rate than its chroma, and a picture whose header states its height only after its first scan.
  For each of these, the JPEG reader reads the header and rejects the picture (`kUnsupported`).
  The JPEG reader ignores the orientation in an Exif block.
  Books seldom contain a JPEG of these kinds, or one whose Exif orientation is not upright.
- **Invalid input**: whatever bytes `JpegReader` receives, reading ends in a status: `kNotJpeg`, `kBadMarker`, `kBadHeader`, `kBadTable`, `kBadScan`, `kUnsupported`, `kBadData`, `kTruncated`, `kNoRoom`, or `kSourceFailed`.
  The JPEG reader skips and counts bytes between segments that are not a marker, as other decoders do.
  Inside a scan, a Huffman code that no table defines, a coefficient past the end of a block, or a restart marker other than the expected one is invalid data.
  Inside a scan, the JPEG reader also accepts up to 16 fill bytes (0xFF) before a marker, and between a data byte 0xFF and the 0 that follows it, as libjpeg accepts any number of them.
  More than 16 fill bytes end the coded data, as a marker that JPEG does not define would, and data that runs into that marker is invalid.
  Coded data that runs into the end of the file, or into the picture's end marker, is truncated.
  In either case, the JPEG reader has already passed on the pixel rows of the MCU rows completed before the error.
  Reading every scan of a progressive picture, it finds such an error in a scan when it reaches the first MCU row that the scan's data does not cover, and has passed on the rows above that one.
  A file that ends before its end marker, between segments or inside a scan, is read as far as its recorded scans go.
- **Memory**: room for one MCU row, supplied by the caller (`JpegReader::RowBytesFor()`), room for a progressive picture's scans where it reads them all (above), and the object itself.
  The object holds eight Huffman tables, four quantization tables, and the coefficients and values of one block: 9,500 bytes on the device.
  Reading only the header needs no room for rows or scans.
  The JPEG reader reads its source 512 bytes at a time, and a header is in the first 512 bytes unless metadata segments come before it.
- **Work per call**: each call of `Step()` does one of the following things.
  It reads JPEG's first marker, one table, or a frame or scan header.
  Or it skips up to 1 KB of what lies between segments (while looking for a marker), of a segment that it does not use, or of a scan that it does not decode.
  Or it decodes up to eight of a scan's MCUs and turns the Y blocks among them back into pixels (by the inverse DCT at full size, and by a reduced transform or the block's average when reading smaller).
  Or, reading every scan of a progressive picture, it decodes up to 80 blocks of the scans (`kScanBlocksPerStep`), where a block counts once for each scan that the JPEG reader reads it from: blocks of one DC scan, or the AC scans' parts of as many of Y's blocks as that allows, which it turns into pixels.
  Or it passes on one row.
  So, whatever the file, one call consumes at most 301,616 bytes (`JpegReader::MostInputPerStep()`).
  That is eight MCUs of ten blocks each, in which every coefficient has the longest Huffman code and the most extra bits possible, and every byte is 0xFF and so followed by a stuffed 0, with 16 fill bytes between the two, a restart marker with its fill bytes after each MCU, and the bytes that the JPEG reader reads ahead.
  A file with no fill bytes inside its data consumes at most 34,096.
  From a `ByteStore`, one call reads at most 367,936 bytes (`JpegReader::MostFilePerStep()`): 80 such blocks, each after a restart marker, and a buffer of 4,096 bytes for each of 16 scans.

`bn-jpeg` (`tools/jpeg`) runs `JpegReader` on a file, or on every JPEG in an EPUB:

```
./build/host/tools/jpeg/bn-jpeg read picture.jpg --out picture.pgm
./build/host/tools/jpeg/bn-jpeg read picture.jpg --width 480 --out small.pgm
./build/host/tools/jpeg/bn-jpeg read picture.jpg --reduce 8
./build/host/tools/jpeg/bn-jpeg read picture.jpg --scans first
./build/host/tools/jpeg/bn-jpeg header picture.jpg
./build/host/tools/jpeg/bn-jpeg book book.epub
```

`read` prints the status the reading ended with, the CRC-32 of the gray rows it produced, the header's fields (width, height, kind), the reduction it decoded at, the number of rows it produced, and the memory its rows need.
It then prints how many segments and scans it skipped, and how many bytes between segments were not a marker.
With `--out`, it writes the rows to a PGM file for viewing.
`--reduce` decodes the picture smaller.
`--width` and `--height` pass the rows through the scaler, decoding at the reduction the firmware would choose for that size.
`--rows` and `--pieces` work as in `bn-png`.
The tool reads a progressive picture by every scan, from the whole file in memory, and the line then ends with how many scans the JPEG reader decoded and how many it left out.
`--scans first` reads such a picture by its first scan instead, as the JPEG reader reads it from a `ByteSource`, and `--scan-room` sets how many bytes the JPEG reader has for its scans (1 MB by default).
For the cover of *Pride and Prejudice* from Standard Ebooks, in `corpus/`:

```
ok 34521b35 1400 2100 4:2:0 1 2100 22528 1 0 0
ok 1400 2100 4:2:0 512
```

Scaled to the panel's width, and decoded at a half on the way:

```
ok 1194a0f2 1400 2100 4:2:0 2 720 5632 1 0 0 scaled 480 720
```

The same cover converted to progressive by `jpegtran` has the same rows, read from the six of its ten scans that hold Y; the JPEG reader skips the other four:

```
ok 34521b35 1400 2100 progressive-4:2:0 1 2100 22528 1 4 0 scans 6 0
```

With `--scans first --width 480`, decoded at an eighth from its first scan and enlarged:

```
ok 0a856cdf 1400 2100 progressive-4:2:0 8 720 352 1 0 0 scaled 480 720
```

`book` prints the same line for every JPEG in the book, followed by its name, and then a line of totals.
For *Moby Dick* from the IDPF's samples, in `corpus/`:

```
ok 65840f70 646 902 4:4:4 1 902 5184 5 0 0 OPS/images/9780316000000.jpg
ok 64de40f2 840 1380 gray 1 1380 6720 4 0 0 OPS/images/Moby-Dick_FE_title_page.jpg
jpeg_files=2 jpeg_failed=0 jpeg_bytes=453855 jpeg_pixels=1741892 jpeg_most_room=6720
```

The unit tests build pictures from their blocks' coefficients, of every kind that the JPEG reader decodes (`tests/support/jpeg_builder.h`).
They compare the JPEG reader's output with what real arithmetic computes from those coefficients: T.81's inverse DCT one pixel at a time, and, at a half and a quarter, the average of the full-size pixels that each output pixel stands for.
The output must be within one gray level of that, and exact at an eighth.
One test checks every pixel, at full size, a half, and a quarter, against the value that multiplying the block by the whole table produces, in integers rounded as the JPEG reader rounds them, with tables that the test computes from the cosines itself.
Further tests cover pictures of each kind that the JPEG reader rejects, and pictures corrupted in each way it checks for, with every step held to its bound.
The tests of progressive pictures (`tests/unit/draw/jpeg_scans_test.cpp`) write the same coefficients twice, as a progressive file and as a baseline file, and require the same rows from both, pixel for pixel, at every reduction.
They cover every sampling, scans divided by frequency and by bit in several orders, restart markers, runs of blocks with no further coefficient up to the longest kind that a scan codes, tables redefined between scans, and the largest coefficients.
They also check the scans that the JPEG reader leaves out for lack of room or past its limit, with every scan after the first one left out, files that end early, each kind of corrupted scan, a run of blocks that counts more blocks than its restart interval has, a file whose reads fail, and that each step reads no more from the file than its bound.
They check where each read of a file begins, how long it is, and what memory it reads into: whole sectors up to the most at a time, a share of the room for each scan with any room from the least up, and the room for rows used only where it holds two sectors.
An end-to-end test (`tests/e2e/jpeg_tool.py`) compares `bn-jpeg` with an independent Python decoder (`tests/e2e/reference/jpeg.py`), on random pictures from the test's own encoder.
It checks 160 pictures covering every kind that the JPEG reader decodes, which must match line for line and byte for byte at an eighth, and within one gray level at the other sizes; 12 pictures of the kinds it rejects; and 300 corrupted ones.
The Python decoder reads a progressive picture one whole scan after another, keeping every coefficient, which is not how the JPEG reader reads it; the test reads each progressive picture by every scan and by its first scan alone.
`tools/check-books.py` compares the two decoders, at an eighth and byte for byte, on every JPEG in a folder of books ([Real books](real-books.md)).
The JPEG reader has two fuzz targets, one for each way it reads a file ([Fuzzing](fuzzing.md)).

## GIF

`GifReader` (`draw/gif.h`) reads a GIF picture in the same way: from a `ByteSource`, a piece at a time, the header first and then the rows, top first, passing each row to a `RowSink`.
It keeps the row being decoded and the LZW tables that decompress the picture's data.

- **Supported pictures**: the first image of a file of either version, `GIF87a` or `GIF89a`, with its own local color table or the file's global one.
  The GIF reader handles every LZW minimum code size GIF has, 2 to 8, so codes start at 3 to 9 bits and grow to 12.
  An image that does not fill the logical screen lies where its image descriptor places it, and the GIF reader clips any part of it that extends past the screen.
  The GIF reader decodes no row of the image below the screen's last row, but it decodes every pixel of the rows above that, including the pixels past the screen's right edge, because the data holds a row's pixels in order.
  `ImagePixels()` returns how many pixels that is, once the GIF reader has read the image descriptor (`ImageKnown()`).
- **Output**: one byte per pixel, from black (0) to white (255), as from the PNG reader: a color becomes the gray it looks (`draw/gray.h`).
  The color that the image's Graphic Control Extension (the last one before the image) marks as transparent decodes as white, and so does the part of the screen that the image does not cover.
  An index past the end of the color table, or any index when there is no table, decodes as black.
- **Not supported**: interlaced images, whose rows come in four passes over the whole image.
  The GIF reader reads the header, and rejects the rows (`kInterlaced`) once the image descriptor states that the image is interlaced.
  The GIF reader ignores every image after the first: it reads an animated picture as its first image and does not read the rest of the file.
  It ignores the screen's background color and its aspect ratio, because the picture is laid on the page.
  It skips and counts comments, plain text extensions (text drawn over the picture), and application extensions.
- **Invalid input**: whatever bytes `GifReader` receives, reading ends in a status: `kNotGif`, `kBadHeader`, `kBadBlock`, `kNoImage`, `kBadData`, `kTruncated`, `kInterlaced`, `kNoRoom`, or `kSourceFailed`.
  A code that cannot appear where it does is invalid data: a code for a table entry before the table has any entries, or a code beyond the next one the table will assign.
  A code size that GIF does not have is also invalid data.
  Compressed data that ends before the image's last pixel, at its end code or at its last sub-block, is truncated, just as a file that ends early is; the GIF reader has already passed on the rows before that point.
  The GIF reader does not read what follows the image's last pixel.
- **Memory**: the LZW tables, 16 KB (`GifReader::kTableBytes`), and room for one row at one byte per pixel (`GifReader::RowBytesFor()`), both supplied by the caller.
  The object itself is 652 bytes on the device, most of it the color table converted to grays and a buffer for one sub-block of the data.
  Reading only the header needs neither the tables nor the row, and reads 13 bytes of the file.
- **Work per call**: each call of `Step()` does one of the following things.
  It reads the signature and the logical screen descriptor, a color table, the start of a block with an extension's label or an image descriptor, one sub-block of an extension, or the image's LZW code size.
  Or it passes on a row of the screen above or below the image, which is white.
  Or it decodes up to 1,024 of the image's pixels from up to 1 KB of its compressed data, and passes on the row if that completes one.
  The data is stored in sub-blocks of 1 to 255 bytes, each preceded by its length.
  So, whatever the file, one call consumes at most 2,304 bytes, for data in one-byte sub-blocks (`GifReader::MostInputPerStep()`).

`bn-gif` (`tools/gif`) runs `GifReader` on a file, or on every GIF in an EPUB:

```
./build/host/tools/gif/bn-gif read picture.gif --out picture.pgm
./build/host/tools/gif/bn-gif read picture.gif --width 480 --out large.pgm
./build/host/tools/gif/bn-gif header picture.gif
./build/host/tools/gif/bn-gif book book.epub
```

`read` prints the status the reading ended with, the CRC-32 of the gray rows it produced, and the header's fields: the logical screen's width and height, the version, and the number of entries in the global color table.
It then prints the number of rows it produced, the memory its row needs, and the number of extensions before the image that it skipped.
With `--out`, it writes the rows to a PGM file for viewing.
`--rows`, `--pieces`, `--width`, and `--height` work as in `bn-png`.
`header` reads only the header, as a book's importer would.
No book in `corpus/` has a GIF, so these examples use a drawing of rings made for the purpose, 120 by 80, with a transparent color and a comment:

```
ok 5a492e32 120 80 89a 16 80 120 1
ok 120 80 89a 16 13
```

Scaled to four times the width:

```
ok 9f595e40 120 80 89a 16 320 120 1 scaled 480 320
```

`book` prints the same line for every GIF in the book, followed by its name, and then a line of totals.
For a ZIP file that holds the drawing and a smaller `GIF87a` picture:

```
ok 5a492e32 120 80 89a 16 80 120 1 OEBPS/images/rings.gif
ok a73e49d1 32 24 87a 4 24 32 0 OEBPS/images/squares.gif
gif_files=2 gif_failed=0 gif_bytes=887 gif_pixels=10368 gif_most_room=120
```

The unit tests build pictures with their own LZW encoder, at every code size (`tests/support/gif_builder.h`).
They place clear codes where encoders put them and in other places, and also let the table fill and continue coding without a clear code.
They compare the GIF reader's output with the gray that each pixel of the screen should have, computed one pixel at a time.
The pictures cover each kind of color table, a transparent color, extensions to skip, and an image anywhere on the screen or extending past it.
For images inside the screen, past its right edge, past its bottom, and wholly outside it, the tests check the number of pixels that the GIF reader reports it decodes.
Further tests corrupt files in each way that the GIF reader checks for, and hold every step to its bound, including data in one-byte sub-blocks.
An end-to-end test (`tests/e2e/gif_tool.py`) compares `bn-gif` with an independent Python decoder whose table stores each code's whole string (`tests/e2e/reference/gif.py`).
It checks 300 random pictures from the test's own encoder, on which every line and row must match, and 500 corrupted ones.
It also scales some of the pictures, and holds every pixel within one gray level of the same computation in real arithmetic.
`tools/check-books.py` compares the two decoders on every GIF in a folder of books ([Real books](real-books.md)).
The GIF reader has a fuzz target ([Fuzzing](fuzzing.md)).

## A picture's size

When the importer imports a chapter, it records in the chapter the size of each picture the chapter shows ([Importing a chapter](chapter-import.md)).
It obtains those sizes through an interface of `core`, `core::PictureSizer` (`core/picture_size.h`), because `epub` does not use `draw`.
`draw::PictureSizes` (`draw/picture_size.h`) implements that interface with the decoders in this document.
It receives a picture's file from its first byte, and the picture's kind, and reads only as much of the file as holds the size.

- **PNG**: the header, which must be the file's first chunk, read by `PngReader` with no room for rows.
- **JPEG**: the frame header, read by `JpegReader` with no room for rows; `JpegReader` skips the segments before it, a piece per step.
  Any header that `JpegReader` accepts yields a size, whether or not `JpegReader` can decode the picture: one of 12 bits, of four components, or with arithmetic coding still has a size.
- **GIF**: the logical screen's width and height, the two numbers after the signature (`GIF87a` or `GIF89a`), low byte first, which is the size that `GifReader` assigns a picture.
  `PictureSizes` reads no more of the file.
- **SVG**: the first element's size, as the drawing viewer sizes a drawing (`SvgSize::Natural()`).
  That is its `width` and `height` in any unit other than a percentage.
  If one of them is missing, `SvgSize::Natural()` derives it from the other and the aspect ratio of the `viewBox`.
  If both are missing, the size is the `viewBox`'s.
  If the element specifies no size at all, the size is 300 by 150.
  `PictureSizes` rounds the size to the nearest pixel, with a minimum of one.
  `PictureSizes` reads only as much of the file as holds its first tag.
  It reads the tag with `SvgTagReader` and `SvgSizeReader`, which the renderer uses too, and needs nothing else of the renderer ([Drawings](svg.md)).

A file has no size if its reader does not accept it as a file of its kind, if its size is zero, or if it is of another kind.
One step consumes at most 1,540 bytes of the file (`kMostBytesPerStep`: a piece of a JPEG segment, plus what `JpegReader` buffers), and makes one call of a reader or one read.
Its memory is the object itself, 13,464 bytes on the device.
The JPEG reader takes 9,508 of them and the PNG reader 3,068, each with no room for rows.
The rest is what reads a drawing's first tag, with 512 bytes for the drawing's text.

The unit tests read each kind's size from files that the tests build, fed one byte at a time and whole.
They read past 40 KB of segments before a JPEG's frame header and 100 KB of a drawing after its first tag.
They reject a file of another kind, a truncated file, and a file whose size is zero.
The fuzz target `picture_size` reads whatever input it receives as the kind the input names, fed in two sizes of pieces, each time after it has sized another picture.
It holds the result to what the readers report for the same file read whole.

## Scaling

`Scaler` (`draw/scale.h`) resizes a picture one row at a time.
It is a `RowSink` and a `RowPieceSink`, so a decoder passes rows to it as it decodes them, whole or a part at a time, and it passes the rows of the resized picture to another `RowSink`.
It keeps only what the rows still to come need: at most two rows of the new width.

- **Downscaling**: each new pixel is the average of the old pixels it covers, each weighted by how much of it is covered (an area-weighted box filter).
  The scaler drops no old pixel, so a line one pixel wide in a large picture is still there in a small one, lighter because it is spread out.
- **Upscaling**: each new pixel is a blend of the two old pixels nearest its center, weighted by how near each is (bilinear interpolation).
  Beyond the center of the first or last old pixel, the scaler uses that pixel unchanged.
- **Each axis independently**, so a picture can be made narrower and taller at once.
  At the same size, the output is the picture unchanged.
- **Gray values as stored**: the scaler averages the stored gray values, not the linear light they represent.
  A picture's grays are already spaced so that their steps look about even, and averaging them as stored keeps the thin dark lines of diagrams and formulas darker.
- **Integer arithmetic**, rounded three times, each time to the nearest value with halves rounded up.
  A blend's weight is rounded to 4096ths of the way between two old pixels, a row resized to the new width to 256ths of a gray level, and each new pixel to a whole gray level.
  Every new pixel is within one gray level of the same computation in real arithmetic.
  The sums fit in 32 bits for sides of up to 65,535.
- **No division per pixel**: each divisor that every pixel of a row shares (the old width, the units of a new row, and twice the new size for a blend's weight) is converted once into a multiplier and two shifts (`draw/divide.h`).
  The method is Torbjörn Granlund and Peter L. Montgomery's, which produces the same quotient as division for every 32-bit dividend.
  The scaler walks the old row once, with a separate loop for each way of scaling, and does not repeat a decision for each pixel.
  On the X4, this scales twice as fast as a scaler that makes those decisions for each pixel, and produces the same output pixels.
- **Memory**: supplied by the caller, nine bytes per pixel of the new width (4,320 for the panel's 480).
- **Work per call**: `Row()` passes once over the old row and once over the new width, and outputs nothing.
  `Step()` produces one new row and outputs it.
  When a picture is enlarged vertically, one old row can feed several new ones, so the caller must call `Step()` until it has output every new row that an old row has made ready, before it passes the scaler the next old row.
  An old row passed in before then stops the scaling (`kOutOfTurn`).
  After each step of the decoder, the caller calls `Step()` until it outputs nothing.

The unit tests compare the scaler with a computation of the same picture in real arithmetic, at 300 random sizes and at the sizes that a book's pictures use, and hold it within one gray level.
They also compare it with its three roundings computed from exact fractions, at 400 more sizes, where every pixel must match.
A picture of one gray keeps that gray at any size, scaling to the same size returns the picture byte for byte, and the largest sides keep their sums within 32 bits.
The end-to-end test scales 82 of its pictures with `bn-png` and holds every pixel within one gray level of a computation in Python.
The scaler has a fuzz target ([Fuzzing](fuzzing.md)).
The tests check the multipliers against division itself, in four ways:

- for every divisor up to 70,000, at the dividends where a quotient changes;
- for eight divisors, at every dividend up to 2^22 and at a stepped sample of the rest;
- for every power of two and the numbers on either side of it;
- and for a million random divisions.

## Dithering

`Ditherer` (`draw/dither.h`) reduces rows of 256 gray levels, in place, to as many levels as a panel shows, two or more.
It uses Floyd-Steinberg error diffusion.
Each pixel becomes the level nearest to its gray plus the error diffused to it.
The ditherer diffuses the remaining error seven sixteenths to the next pixel in the row, and three, five, and one sixteenths to the three pixels below.
So a patch keeps, on average, the lightness it had, and a gray between two levels becomes a mixture of the two.
The caller passes rows from the top, as strips produce them: the ditherer carries the error diffused down from the last row of one strip into the first row of the next.
The caller supplies the memory for the error, two rows of 16-bit values.
The ditherer looks up the gray of each level in a table that it builds when it begins.
It skips a pixel that is white or black with no error diffused to it, because that pixel is already a level and leaves no error to diffuse; such pixels are most of a page of text or of a drawing.
On the X4, the drawing viewer times the ditherer, together with packing each row into bits after dithering it, at 0.91 µs per pixel over 20 photographs and engravings, against 1.11 µs for a ditherer that computes each gray by a division.
For a page of a drawing it takes 0.14 to 0.19 s, against 0.31 s for a ditherer that skips no pixels.
The unit tests check that patches come out as light as their grays, that a ramp keeps its lightness column by column, that pixels already at a level stay unchanged, that only levels come out, and that the output matches, pixel for pixel, the same sums computed the straightforward way.

## Making a picture

`PictureMaker` (`draw/picture_maker.h`) combines the pieces above, and both viewers that show pictures use it ([Drawings and pictures on the panel](drawing-viewer.md), [The book viewer](book-viewer.md)).
It decodes a PNG, JPEG, or GIF file, scales it to the size at which it is shown, dithers it to a panel's levels, and outputs its rows from the top, each as soon as it is made.

```
BeginHeader(source, kind); while (Step()) {}           // how large it is
Make(source, width, height, levels, sink); while (Step()) {}
Make(file, width, height, levels, sink); while (Step()) {}   // or from a ByteStore
```

- **Two passes from the start**: the maker reads the header alone, so that the size at which the picture is shown can depend on the picture's own size.
  It then reads the file again from its start; a caller that reads a ZIP entry reopens the entry for that.
  It decodes a JPEG as small as it can while the result is still at least as large as the shown size, or smaller where the rows do not fit in its memory otherwise (`JpegReader::ReductionThatFits()`).
  It decodes a GIF as its first image, on white, at the size of its logical screen.
- **A progressive JPEG**: from a source, the maker makes one from its first scan, at an eighth of its size, enlarged.
  Given the file as a `core::ByteStore`, it makes one from every scan that holds Y, at the reduction it would choose for any other JPEG, and keeps what the JPEG reader records of the scans in the window that a PNG would use.
  Once it has read the header, `WantsFile()` reports whether the file makes that difference: the picture is a progressive JPEG, and the window has the least room that its scans need.
  The maker makes any other picture from a `ByteStore` as it does from a source.
- **Output**: one byte per pixel, each the gray of its level, 0 for black and 255 for white.
  The sink owns the row until the next step.
  A picture is finished (`Finished()`) once the maker has output every row and the picture's reader has stopped without an error.
  After its last row, the PNG reader reads the rest of the picture's data, to check the CRC of its last chunks; the JPEG and GIF readers stop at their last row.
- **Rejected pictures**: the maker rejects a kind of file that is none of the three (`kNotMade`), and an interlaced PNG or GIF (`kInterlaced`).
  It rejects a picture whose rows, as decoded, need more than the room the caller provides (`kNoRoom`), and a JPEG only where they need more even at an eighth of its size; `RowRoom()` reports how much they need.
  It rejects a size of zero, or one wider than its memory (`kBadSize`).
  It rejects a picture of more than 16,777,216 pixels, 4096 by 4096, according to its header (`kTooLarge`, `PictureMaker::kMostPixels`).
  It rejects a picture of more than 65,535 rows with the same status (`PictureMaker::kMostRows`).
  It rejects a GIF with the same status if the GIF reader would decode more pixels than that for the image, which an image descriptor can specify on a screen of any size (`GifReader::ImagePixels()`).
  `Make()` accepts such a GIF, and its steps end with `kTooLarge` as soon as the GIF reader has read the image descriptor, before any row.
  Unlike a PNG's header, a GIF's header does not record whether its rows are interlaced.
  So `Make()` accepts an interlaced GIF, and its steps end with `kInterlaced` as soon as the image's own descriptor states that the GIF is interlaced, before any row.
  When the decoder stops on a file, the maker returns `kUnreadable`, and `ReaderStatusName()` reports why, in the decoder's words: "truncated", "not png", "unsupported".
- **Memory**: supplied by the caller (`PictureMaker::Memory`).
  It holds PNG's 32 KB window, which also holds a GIF's 16 KB of LZW tables or what the JPEG reader records of a progressive picture's scans, and the room for a picture's rows as they are decoded.
  For the widest picture to be made, it also holds the scaler's nine bytes per pixel, a row of a byte per pixel, and the ditherer's two rows of 16-bit values.
  The object holds the three decoders, the scaler, and the ditherer: 13,896 bytes on the device.
- **Work per call**: `Step()` outputs one row of the picture at its new size, scaled and dithered, if one is ready.
  Otherwise it steps the decoder once.
  That step consumes at most `MostInputPerStep()` from the decoder's source, or reads at most `MostFilePerStep()` from a file, and produces at most one row, which the scaler accepts as it comes.
  The number of steps depends on the picture: about one for each of its rows and each new row, plus the steps that read what lies between.
- **The work for a picture** grows with its number of pixels, and a few bytes of a file can produce very many.
  A GIF's screen is white where its image is not, so 35 bytes can specify a picture of 16384 by 65535.
  LZW codes for one color produce thousands of pixels each.
  A PNG's rows of one gray compress a thousand to one.
  Without a limit, such a picture would take minutes on the X4, and its page would not appear until then.
  By comparison, a cover of a few megapixels takes a second or two, and a photograph of 4 megapixels, the slowest the drawing viewer has been timed on, takes 13 s.
  So the maker rejects a picture of more than `kMostPixels` as soon as it has read the header.
  A GIF's image can also be far wider than its screen, up to 65,535 pixels, and the GIF reader decodes all of each row to reach the next.
  A file of 15 KB with a screen of 2 by 300 pixels can hold an image of 19.7 million pixels.
  So the maker applies the same limit to the pixels that the GIF reader decodes for the image, as soon as it has read the image descriptor.
  That limit is several times as many pixels as any picture in a book is likely to have.
  The work also grows with the number of rows, because every row takes a step of the decoder however narrow it is.
  A JPEG or a GIF has at most 65,535 rows, but a PNG's header can specify 16,777,216 rows of one pixel, in a file of 33 KB.
  So the maker also rejects a picture of more than `kMostRows` rows, which is as many as a JPEG or a GIF can have.
  The slowest picture at that limit, a 16-bit PNG with transparency, takes about as long on the X4 as that photograph (estimated from desktop timings and the photograph's).
  The maker applies the limit to a JPEG's full size, not the size it would be decoded at, because it decodes every block of the picture.
- **Timing**: given a clock, the maker times decoding, scaling, and dithering separately, and counts none of the sink's own time.

The unit tests check:

- that a picture made of levels comes out unchanged at its own size;
- that the output equals what the decoder, the scaler, and the ditherer produce in sequence, at three sizes;
- a JPEG decoded at a quarter, and one decoded at each reduction in turn as its rows have less room;
- a progressive JPEG made from a file, which comes out as a baseline file with the same coefficients does, and made by its first scan from a source, or from a file where the window has no room for its scans;
- that a truncated progressive JPEG made from a file is not finished, and that any other picture comes out the same from a file as from a source;
- a GIF's first image on white, of either version, and a GIF made at three sizes that comes out as a PNG of the same grays does;
- each rejection and the status it reports, including an interlaced GIF's;
- that a GIF, a PNG, and a JPEG of one pixel more than the limit are rejected once their headers are read, and ones at the limit are not;
- that a GIF with a small screen is rejected, before any row, when its image has one row more on the screen than the limit allows, and that an image wider than its screen within the limit is made as the part that lies on the screen;
- that a truncated PNG and a truncated GIF are not finished;
- one row per step and the decoder's bound, for a GIF in one-byte sub-blocks;
- and that none of the sink's time is counted in the maker's.

The maker has a fuzz target ([Fuzzing](fuzzing.md)).
The target makes pictures from the PNG and JPEG targets' seeds and from GIFs made for it, at sizes, levels, and row memory that its input chooses, from a source or, where its input chooses, from a file that the maker reads at any offset.
The target holds each step to its bound and to one row, the rows to their order, their width, and their number, and every pixel to one of the levels.

## Dithering on the second core

On an ESP32-S3 or ESP32-S31, add `-DBN_PICTURE_JOBS=ON` to a [book viewer build](building.md#other-boards) to try the worker.
The option is off by default.
On the desktop, set the environment variable `BN_PICTURE_JOBS=1` to run the same jobs on a native thread.
The X4 and X3 keep their existing single-core path and memory budget.

On a cache miss for a JPEG, PNG, or GIF, the [picture maker](../draw/src/picture_maker.cpp) decodes and scales on core 0.
It fills one of two 8 KiB buffers while [a job](../draw/src/dither_jobs.cpp) dithers the other on core 1.
Each batch holds at most 16 complete rows.
One ditherer carries the error between rows and between batches, in order.
A step delivers at most one row to the cache on core 0.
Clearing the page or stopping a failed decode cancels any pending batch before releasing the error rows.
Pictures below 8,192 output pixels, rows wider than a buffer, and builds that fail to allocate the worker or scratch take the ordinary path.
A busy executor leaves that batch to the caller, one row per step.
The device worker reserves a 4 KiB stack for pictures alone or 12 KiB when it also [parses chapter text](book-importer.md#parsing-chapter-text-on-the-second-core).
When the [executor service](architecture.md#the-job-executor) is present, `PagePictures` allocates the buffers once and keeps them until the reader closes.
It cancels outstanding work before releasing the buffers.
[Trace level 3](turn-timing.md#slices-and-jobs) records `hw/job_queue` from submission to pickup and `hw/job_run` for the batch.
The producer polls with `Advance(false)` while it can fill the other buffer.
A wait begins only when that buffer is full or the picture has ended and the producer still needs a result.
The worker's dithering time overlaps decoding and scaling, so adding those three times overstates the elapsed time.

### Standalone check

Build in a separate directory since the check enables FreeRTOS runtime statistics.
It uses the JPEG cover from `pg11-images-3.epub` and the PNG cover from `pg1012-images-3.epub` in the corpus.
Both are in the firmware image.
The check starts neither the panel nor the card.

```sh
tools/idf --board t5 -B "$PWD/app/firmware/build-t5-jobs" -DBN_PICTURE_JOB_CHECK=ON build
```

Flash and capture the console in the same [device queue](checks.md), selecting the T5 by name.
Each round makes each picture with and without the worker, reversing the order every round.
The check prints elapsed microseconds, the time each core spent in its idle task, dithering time, row count, and CRC-32.
It checks the order and width of the rows, the number of rows, successful decoding, and the checksum against the first serial run.
`jobs: passed` ends a successful comparison.

Median times on one T5 at 240 MHz, six runs per mode, 524 × 723 pixels at four gray levels, including the output checksum:

| Cover | Serial | With worker | Time saved | Core 1 busy with worker | CRC-32 |
| --- | ---: | ---: | ---: | ---: | --- |
| JPEG | 634.9 ms | 510.1 ms | 19.7% | 32.0% | `516d8228` |
| PNG | 1,882.9 ms | 1,739.7 ms | 7.6% | 9.4% | `9726ddc5` |

Core 0 was over 99% busy in both modes and core 1 was over 99% idle in the serial runs.
These timings cover picture making from memory.
Page turns also involve the card, layout, and panel refresh.
Before enabling the worker by default, compare cold and cached page turns, input latency, late panel rows, and energy per page on each panel family.
