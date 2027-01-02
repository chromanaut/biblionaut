# Pictures

A book stores its pictures as PNG, JPEG, GIF, and SVG files.
The code in this document turns the first three into rows of the gray levels that a panel shows ([Drawings](svg.md) describes the code for SVG files):

- **A decoder** for each format, `PngReader`, `JpegReader`, and `GifReader`, decodes a file into rows of 8-bit gray.
- **`Scaler`** resizes the rows to the size at which the page shows the picture.
- **`Ditherer`** reduces the rows to the panel's gray levels.
- **`PictureMaker`** runs the decoder, the scaler, and the ditherer.
- **`PictureSizes`** reads only a picture's size, which the importer records.

An X4 has too little memory for a whole decoded picture, so each of these classes works on a few rows at a time.
They pass rows to one another through `RowSink`, or through `RowPieceSink` for parts of a row (`draw/row_sink.h`).
The [drawing viewer](drawing-viewer.md) and the book viewer's [page pictures](page-pictures.md) both use `PictureMaker`.

## The decoders

The three decoders have the same interface.
`Begin()` names the source, and the caller then calls `Step()` until it returns false.
With a sink, the decoder reads the header and then outputs the rows, from the top.
Without a sink, the decoder stops after the header, and needs no memory from the caller.

- **Output.**
  A row has one byte per pixel, from black (0) to white (255).
  All the code that draws pictures converts a color to gray by one rule (`draw/gray.h`): 0.299 of the red, 0.587 of the green, and 0.114 of the blue.
  The decoders composite transparent pixels over white, because the page is white.
  For the same reason, they ignore the background color that a file can specify.
  They also ignore color profiles and the orientation in a JPEG's Exif data.
- **Memory.**
  The caller supplies the memory for the rows, and `RowBytesFor()` returns how much a picture needs.
- **Invalid files.**
  The decoder ends with a status for any sequence of bytes.
  The decoder may already have output the rows before the error.
- **Work per step.**
  A step does one small part of the work, and outputs at most one row.
  A step never consumes more than `MostInputPerStep()` bytes of the source, even from a file that someone built to be slow.

## PNG

`PngReader` (`draw/png.h`) reads every color type and bit depth of PNG, with transparency from an alpha channel or from a `tRNS` chunk.
It uses the high byte of a 16-bit sample.
A palette index past the end of the palette decodes as black.

**One row in memory.**
A PNG filter predicts each byte of a row from the bytes to its left, above it, and above and to the left.
`PngReader` keeps one row, and overwrites each byte of the previous row with the decoded byte below it.
One filter, Paeth, also needs the byte above and to the left, which the decoded byte there has already replaced, so `PngReader` keeps a copy of the previous pixel's bytes from that row.
A pixel can have up to eight bytes, so a PNG's row can need far more memory than the same row in gray.
`PngReader` therefore does not store a whole row of gray.
It converts a complete row in parts of up to `kRowBytesPerStep` pixels, and passes them to a `RowPieceSink`.
The caller supplies the memory for the row and one such part, and the inflater's 32 KB window.

**Not supported.**
`PngReader` rejects an interlaced picture (`kInterlaced`).
An interlaced file stores the picture in seven passes, and no row is complete before the sixth, so a decoder needs memory for the whole picture.
From an animated PNG, `PngReader` reads only the picture in the `IDAT` chunks.

**Checksums.**
`PngReader` checks the CRC of every chunk that it reads.
A wrong CRC ends the reading if the picture needs the chunk (`IHDR`, `PLTE`, or `IDAT`).
Otherwise `PngReader` skips the chunk.
The CRC of an `IDAT` chunk comes after its data, so `PngReader` has already output the rows that it decoded from the chunk when it finds that the CRC is wrong.
After the last row, it reads the rest of the data to check the remaining CRCs, so a picture can fail after all of its rows.
It does not check zlib's checksum at the end of the data, because the CRCs already cover every byte of the compressed data.

**Small chunks.**
An encoder may split the data into `IDAT` chunks of any length, and each chunk boundary costs 12 more bytes of input.
`MostInputPerStep()` allows for data in chunks of one byte, with `kMaxEmptyChunksInARow` empty chunks between them.
`PngReader` rejects a file with more consecutive empty chunks, because the input of one step would otherwise have no limit.

## JPEG

`JpegReader` (`draw/jpeg.h`) reads baseline, extended, and progressive JPEGs with Huffman coding and 8 bits per sample.
They can be grayscale or YCbCr, with any sampling factors, restart markers, and one or more scans.

A JPEG divides each color component into blocks of 8 by 8 samples.
It stores a block as 64 coefficients, the amplitudes of the block's horizontal and vertical frequencies.
The first, the *DC coefficient*, gives the block's average, and the code calls it the average.
The remaining 63 are the *AC coefficients*, and the code calls them the other coefficients.
The blocks of all components for one area of the picture form an *MCU*, the unit in which a scan of several components stores them.
`JpegReader` keeps the pixels of one row of MCUs, which is 8 to 32 rows of pixels at full size.

**Only Y becomes pixels.**
The first component, Y, already is the gray that `draw/gray.h` defines.
`JpegReader` decodes the codes of the color components only to find where the next block of Y begins.

**Not supported.**
`JpegReader` reads the header of these kinds, and then stops with `kUnsupported`:

- arithmetic coding, and lossless JPEGs;
- 12 or 16 bits per sample;
- RGB, which an Adobe segment before the frame header or components named R, G, and B indicate;
- any number of components except one and three, such as CMYK;
- a picture whose Y has a lower resolution than its color;
- a picture that states its height only after the first scan.

`JpegReader` does not detect a hierarchical JPEG, which stores a picture as several frames.
If the first frame is baseline, `JpegReader` decodes only that frame, which is usually a smaller version of the picture.

**Damaged data.**
Between segments, `JpegReader` skips bytes that are not a marker, as other decoders do.
In a scan's data, it stops at a code that the Huffman table does not define, a coefficient past the end of the block, or a wrong restart marker (`kBadData`).
It stops with `kTruncated` if the data runs into the end of the file or the end-of-image marker.
JPEG allows any number of fill bytes (0xFF) before a marker.
In the data that it decodes, `JpegReader` accepts only `kMostFillBytes`, because the input of one step would otherwise have no limit.

### Decoding a smaller picture

A book's JPEG is often much larger than the page.
`JpegReader` can decode it at a half, a quarter, or an eighth of its width and height (`JpegReduction`), which takes less work and less memory.
Each output pixel is the average of the full-size pixels that it covers.
`JpegReader` computes it directly from the coefficients, with a smaller transform.
At an eighth, a block becomes one pixel, which needs only the DC coefficient.

`ReductionFor()` returns the largest reduction at which the decoded picture is still at least as large as the page shows it, and the scaler does the rest.
`ReductionThatFits()` also considers the memory for the rows.
If they do not fit at that reduction, it returns a larger reduction, and the scaler enlarges the picture, which then looks softer.

The transforms use integers.
A pixel and its mirror image in the block need the same products, with some signs reversed, so the transforms compute each product once for both.
At full size, `WholeLine()` also shares products between two pixels in the same half of a row or column.
Most blocks have only low frequencies, so the transforms leave out the products of the other frequencies, which are all 0.
These shortcuts do not change any pixel.

### Progressive pictures

A progressive JPEG has several scans, and each of them covers the whole picture.
A scan holds some of the coefficients of each block, often without their low bits, and later scans can add those bits one at a time.
No pixel is final until the last scan, and the coefficients of a whole picture need about two bytes per pixel, which an X4 does not have.
So `JpegReader` keeps the coefficients of only one block, and offers two ways to read the file (`JpegScans`):

- **`kFirst`** works from a `ByteSource`, which supplies the file's bytes only once.
  `JpegReader` decodes only the first scan with Y's DC coefficients, which gives the picture at an eighth of its size.
  It treats the low bits that later scans hold as zero.
  The picture looks soft when the scaler enlarges it to the page.
- **`kAll`** needs a [`core::ByteStore`](storage.md#file-access), which reads a file at any offset.
  `JpegReader` decodes every scan that holds Y, and outputs the same rows as for a baseline JPEG with the same coefficients, at any reduction.

`kAll` works because a scan changes a block using only the block's earlier coefficients and a little state that the scan carries from block to block.
The AC scans of Y also visit the blocks in the same order.
So `JpegReader` can advance through all the scans together:

1. It reads the file once from start to end.
   For each scan that holds Y, it records the scan's offset and parameters, and a copy of the Huffman tables that it uses.
   It skips the scans that hold only color.
2. For each row of MCUs, it reads Y's DC coefficients from the DC scans into a buffer.
   A DC scan can also hold the color components and then has another block order, so `JpegReader` cannot read it block by block with the others.
3. For each block of Y, it applies the AC scans in the file's order, and then transforms the block into pixels.
   At an eighth of the size, it ignores the AC scans.

**Memory for the scans.**
The caller supplies the memory for these records, and `ScanBytesFor()` returns the minimum.
Each scan needs a record, about 1 KB for each new Huffman table, and a buffer for its part of the file.
The six scans of Y that libjpeg's encoder writes by default need about 10 KB with the smallest buffers, for a picture 1,400 pixels wide.
`JpegReader` records at most `kMostScans` scans.
If a scan does not fit, `JpegReader` leaves out that scan and every later scan of Y, because a later scan can refine the missing coefficients (`ScansLeftOut()`).
The picture is then complete, but less exact.

**Reads from the card.**
A card returns several sectors faster in one read than in several: on an X4, one sector takes about 0.8 ms, and eight sectors take about 3.5 ms.
So `JpegReader` divides the rest of the memory equally among the scans, as buffers of whole sectors.
A buffer has at least one sector, and at most `kFileBytes`.
During the first pass, the memory for the rows is free, and `JpegReader` uses it as the read buffer if it holds at least two sectors.
One step reads at most `MostFilePerStep()` bytes.
The reads end at sector boundaries, and the buffers begin at addresses that are multiples of four, so that the card's driver can transfer whole sectors without a copy.

**Files that end early.**
If a progressive file ends between two segments or in a scan's data, `JpegReader` still decodes the scans that it recorded.
It stops with `kTruncated` at the first row of MCUs for which one of these scans has no data.
It outputs rows only if one of the recorded scans holds the first bits of Y's DC coefficients.

## GIF

`GifReader` (`draw/gif.h`) reads the first image of a `GIF87a` or `GIF89a` file, and ignores the other images of an animation.
The picture has the size of the GIF's *logical screen*, on which the file places the image.
`GifReader` outputs white where the image does not cover the screen, and for the color that the file marks as transparent.
An index past the end of the color table decodes as black.

An image can extend past the screen, and can be up to 65,535 pixels wide.
`GifReader` decodes every pixel of the image's rows that are on the screen, because the data stores a row's pixels in order.
So a GIF with a small screen can still need a lot of work.
`ImagePixels()` returns the number of pixels that `GifReader` decodes, once it has read the image descriptor.

`GifReader` rejects an interlaced image (`kInterlaced`), whose rows come in four passes.
The image descriptor records the interlacing, and the file's header does not, so `GifReader` rejects the image only after it has accepted the header.

The caller supplies memory for one row and for the tables that decompress the LZW data (`kTableBytes`).

## A picture's size

While the importer imports a chapter, it records the size of each picture that the chapter shows ([Importing a chapter](chapter-import.md)).
`epub` does not use `draw`, so the importer gets the sizes through an interface in `core`, `core::PictureSizer`.
`PictureSizes` (`draw/picture_size.h`) implements it, and reads only the start of a file:

- **PNG**: the header.
- **JPEG**: the frame header, after any segments that come first.
  A JPEG that `JpegReader` cannot decode, such as one in CMYK, still has a size.
- **GIF**: the size of the logical screen.
- **SVG**: the size in the first element's `width`, `height`, and `viewBox` attributes, as the drawing viewer computes it (`SvgSize::Natural()`).
  `PictureSizes` rounds it to whole pixels, with a minimum of one.

A file has no size if its reader rejects the header, or if a side is zero.

## Scaling

`Scaler` (`draw/scale.h`) resizes a picture one row at a time, in each direction independently.
It keeps at most two rows of the new width.

- **To make a picture smaller**, it averages the old pixels that each new pixel covers, weighted by the covered area.
  Every old pixel contributes, so a line one pixel wide becomes lighter but does not disappear.
- **To enlarge a picture**, it interpolates between the two nearest old pixels in each direction (bilinear interpolation).

The scaler averages the gray values as the file stores them, and does not convert them to linear light.
This keeps the thin dark lines of diagrams and formulas darker.

The scaler uses integers, and every new pixel is within one gray level of the exact value.
A division is slow on a device, so the scaler converts each divisor once into a multiplier and two shifts (`draw/divide.h`).

One old row can complete several new rows when the scaler enlarges a picture.
So the caller must call `Step()` until it returns false before it passes the next old row, or the scaler stops with `kOutOfTurn`.

## Dithering

`Ditherer` (`draw/dither.h`) reduces rows of 256 grays to the panel's levels, in place, with Floyd-Steinberg error diffusion.
Each pixel becomes the nearest level.
The ditherer adds the difference to the neighbors: 7/16 to the next pixel in the row, and 3/16, 5/16, and 1/16 to the three pixels below.
An area therefore keeps its average lightness, and a gray between two levels becomes a mixture of both.

The caller supplies the memory for the differences, two rows of 16-bit values.
The ditherer skips a white or black pixel that has received no difference, and most pixels of a drawing are of this kind.

## Making a picture

`PictureMaker` (`draw/picture_maker.h`) makes a PNG, JPEG, or GIF at a given size and in a given number of levels:

```
BeginHeader(source, kind); while (Step()) {}                  // Reads the size.
Make(source, width, height, levels, sink); while (Step()) {}  // Outputs the rows.
```

`PictureMaker` reads the header first, so that the caller can choose the size after it knows the picture's own size.
`Make()` then reads the file again from its start, so a caller whose source is a ZIP entry must open the entry again.

`Make()` also accepts a `core::ByteStore`.
`PictureMaker` then decodes a progressive JPEG from all of its scans, and not only from the first.
`WantsFile()` returns true for such a picture after the header, if the memory has the minimum size for the scans (`JpegReader::ScanBytesFor()`).
For any other picture, a `ByteStore` makes no difference, so the caller does not need to copy the file.

The caller supplies all the memory (`PictureMaker::Memory`), and the three decoders share it.
PNG's window also serves as the tables for a GIF and as the memory for a JPEG's scans.

`PictureMaker` reports an error in the file as `kUnreadable`, and `ReaderStatusName()` returns the decoder's status.
If the caller provides a clock, `Timing()` returns the time for decoding, scaling, and dithering, without the time that the sink takes.

### Limits on the work

A small file can describe a huge picture.
A GIF of a few dozen bytes can specify a screen of a billion white pixels, and a PNG compresses rows of one gray about a thousand to one.
An X4 would need minutes for such a picture, and would show the page only afterward.
For comparison, an X4 takes 13 seconds for a photograph of 4 megapixels in a PNG.
So `PictureMaker` rejects these pictures with `kTooLarge`:

- **A picture of more than `kMostPixels` pixels**, after reading the header.
  The limit applies to the full size of a JPEG, because `JpegReader` reads every block at any reduction.
- **A picture of more than `kMostRows` rows**, after reading the header.
  Every row takes at least one step, even a row of one pixel, and a PNG can specify millions of rows.
- **A GIF whose image has more than `kMostPixels` pixels to decode** (`GifReader::ImagePixels()`), after reading the image descriptor.
  `Make()` has then already returned true, but `PictureMaker` has output no row.

`PictureMaker` also finds an interlaced GIF only after `Make()` has returned true.

## Dithering on the second core

On an ESP32-S3 or an ESP32-S31, a worker on core 1 can dither a picture while core 0 decodes and scales it.
Add `-DBN_PICTURE_JOBS=ON` to a [book viewer build](building.md#other-boards) to use the worker.
On the desktop, set the environment variable `BN_PICTURE_JOBS=1`, which runs the same jobs on a second thread.

`DitherJobs` (`draw/dither_jobs.h`) has two buffers.
`PictureMaker` fills one buffer with up to 16 scaled rows while a job dithers the other buffer.
The jobs run one after another and share one `Ditherer`, so the output is the same as without the worker.
Core 0 passes the finished rows to the cache, at most one per step.
Core 0 waits for the worker only if the second buffer is full or the picture has ended.

`PictureMaker` dithers on core 0 without `DitherJobs` if the picture has fewer pixels than one buffer holds, if a row does not fit in a buffer, or if `PagePictures` could not allocate the buffers.
If another client's job occupies the [executor](architecture.md#the-job-executor), `DitherJobs` runs its job on core 0, one row per step.
If `PagePictures` abandons the picture or the decoder fails, `PictureMaker::Stop()` cancels the job before anything else uses the memory.

[Trace level 3](turn-timing.md#slices-and-jobs) records when each job waits and runs.
The time for dithering overlaps the time for decoding and scaling, so the sum of the three is more than the elapsed time.

### The timing check

The firmware of this check makes the JPEG cover of `pg11-images-3.epub` and the PNG cover of `pg1012-images-3.epub`, both from `corpus/`, with and without the worker.
It contains both pictures, and starts neither the panel nor the card.
Build it in its own directory, because it enables FreeRTOS's runtime statistics:

```sh
tools/idf --board t5 -B "$PWD/app/firmware/build-t5-jobs" -DBN_PICTURE_JOB_CHECK=ON build
```

Flash it and capture the console in one turn of the device's [queue](checks.md).
For each run, the check prints the elapsed time, the time that each core was idle, the time for dithering, and the CRC-32 of the rows.
It prints `jobs: passed` if every run produced the same rows.

On a T5, the worker saves about a fifth of the time for the JPEG, and less than a tenth for the PNG, which takes about three times as long to make.
The option is off by default, and the check does not measure the card, the layout, or the panel.
Before you enable the option by default, compare page turns, input latency, late panel rows, and energy per page on each kind of panel.

## The tools

`bn-png`, `bn-jpeg`, and `bn-gif` run the decoders on a file, or on every picture of their format in an EPUB:

```
./build/host/tools/png/bn-png header picture.png
./build/host/tools/png/bn-png read picture.png --out picture.pgm
./build/host/tools/png/bn-png read picture.png --width 480 --out small.pgm
./build/host/tools/png/bn-png book book.epub
```

- `header` reads only the header, and prints its fields and the number of bytes that the decoder read.
- `read` reads the whole picture, and prints one line.
  `--out` writes the rows to a PGM file.
- `book` prints the same line for each picture in the EPUB, and then the totals.

`--width` and `--height` scale the picture with `Scaler`.
`--rows` limits the memory for the rows, and `--pieces` supplies the file in smaller pieces.
`bn-jpeg` also has `--reduce`, which sets the reduction, and `--scans first`, which reads a progressive JPEG from its first scan.
Each tool's help lists its options and the fields of its lines.

`bn-png read` prints this line for the logo of a book from Standard Ebooks: the status, the CRC-32 of the rows, the header's fields, the number of rows, the memory for the rows, the number of skipped chunks, and how many of those had a wrong CRC.

```
ok 0dd98f59 342 218 gray+alpha 8 218 1369 0 0
```

`bn-jpeg book` prints these lines for *Moby Dick* from the IDPF's samples, in `corpus/`.
After the kind come the reduction, the number of rows, the memory for the rows, the numbers of skipped segments and skipped scans, and the number of bytes between segments that were not a marker.

```
ok 65840f70 646 902 4:4:4 1 902 5184 5 0 0 OPS/images/9780316000000.jpg
...
jpeg_files=2 jpeg_failed=0 jpeg_bytes=453855 jpeg_pixels=1741892 jpeg_most_room=6720
```

The line of a progressive JPEG ends with the numbers of scans that `JpegReader` decoded and left out.
The line of a scaled picture ends with the new size:

```
ok 34521b35 1400 2100 progressive-4:2:0 1 2100 22528 1 4 0 scans 6 0
ok 1194a0f2 1400 2100 4:2:0 2 720 5632 1 0 0 scaled 480 720
```

## Tests

```
./build/host/tests/draw_tests --gtest_filter='Png.*:Jpeg*:Gif.*:Scaler.*:Dither.*:PictureMaker.*:PictureSizes.*'
ctest --preset host -R 'e2e.(Png|Jpeg|Gif)Tool'
```

The unit tests (`tests/unit/draw/`) build their files from known pixels or coefficients, damage them in many ways, and check each step against its bound.
`jpeg_scans_test.cpp` writes the same coefficients as a progressive and as a baseline file, and requires the same rows.

The end-to-end tests compare each tool with a second decoder in Python (`tests/e2e/reference/`), which shares no code with the firmware, on random and damaged files.
`tools/check-books.py` makes the same comparison for every picture in a folder of books ([Real books](real-books.md)).
It compares JPEGs at an eighth of their size, where both decoders use the same integer arithmetic.
At other sizes, the end-to-end test allows a difference of one gray level.

The three decoders, `Scaler`, `PictureSizes`, and `PictureMaker` have [fuzz targets](fuzzing.md).
