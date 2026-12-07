# Decompression

`core/inflate.h` decompresses DEFLATE (RFC 1951), the compression used inside a ZIP file and so inside an EPUB.
`Inflater` is a `ByteSource` that reads from another `ByteSource`.
It pulls compressed bytes from its source as it needs them and returns the decompressed bytes in pieces of whatever size the caller requests, so a file is never whole in memory in either form.
It is the project's own code, the same on the desktop and the device.

- **Memory**: the caller provides the 32 KB window that the format needs.
  The object itself is 2.6 KB on the device.
  It allocates nothing.
- **Flash**: 4.7 KB, as compiled for the device.
- **Speed**: on an X4, it outputs about 2,920 KB a second including the ZIP checksum (which takes a quarter of that time), and consumes about 1,450 KB a second of input, where the SD card delivers about 970 (measured on the device).
  Three things make it that fast.
  The loop that decodes a compressed block keeps the input's state in local variables rather than in the object.
  If the state were in the object, the compiler would have to load and store it again for every symbol, because any byte the loop wrote might change it.
  The inflater writes its output once, into the window, and copies it to the caller in one piece when the call ends.
  And it copies a repeat of earlier output, or the bytes of a stored block, in runs rather than one byte at a time.
  On the desktop, the three together double its speed on the text of the books in `corpus/`, and multiply it by more than eleven on the data of their PNG pictures, which is mostly long runs.
- **The checksum** that accompanies it, over every byte an entry returns (`core/checksum.h`), is computed from a table of 256 numbers, with one lookup per byte.
  It occupies 1 KB of flash and runs at 11.7 MB a second by itself on an X4.
  It reads books the fastest of the three methods timed there: a table of 16 is slower, and four tables of 256, though faster by themselves, slow down the parsing that runs between one checksum update and the next.
- **Bad input**: whatever bytes it receives, it either produces the data they encode or stops and reports why (`kBadData`, `kTruncated`, `kSourceFailed`).
  It does not check that the data is the right data: `ZipEntryReader` checks it against the checksum that the ZIP file carries.
- **One call's work**: no stream can make a single `Read()` call run long.
  DEFLATE allows a stream in which every byte of output costs a block of its own, with its own codes to read and build, or one in which block after block holds nothing at all.
  A call that waited until it had filled its destination would stay busy for as long as a megabyte of either took to decode.
  So a call starts at most 17 blocks and then returns what it has, which may be fewer bytes than the caller requested.
  The inflater rejects as bad data a stream with more than 16 consecutive blocks that produce nothing (a compressor writes such a block where it was told to flush, and writes at most three in a row).
  So a call that requests `n` bytes consumes at most `2n + 5,632` bytes from its source, whatever the stream (`Inflater::MostInputFor`).
- **Reading ahead**: it may consume up to 260 bytes from its source that come after the end of the stream, so where what follows the stream matters, the source should end where the stream does.

Its tests build streams by hand for each rule of the format and for each way of breaking it.
They also compare it with zlib on streams that zlib compresses: 800 of them, across kinds of data, sizes, compression levels and strategies, and again with the input and output cut into pieces of many sizes.
Because the inflater copies output in runs within a window that is a ring buffer, some streams target the places where a run has to stop.
These are short and long repeats, at distances from one byte back to 32,768, each placed across the end of the window twice, and stored blocks of many lengths, some started with two of their bytes already in the bit buffer and some with none.
The tests also flip every bit of a stream, one at a time, and truncate it at every length, to check that the inflater always stops.
All of those tests check every call against the bound on what one call may consume from its source.
Some streams exist only to test that bound: a megabyte of empty blocks, and blocks of one byte each whose codes use the longest encoding the format allows, which bring a call to within a tenth of the bound.
