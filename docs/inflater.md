# Decompression

`core/inflate.h` decompresses DEFLATE (RFC 1951), the compression used inside a ZIP file and so inside an EPUB.
`Inflater` is a `ByteSource` that reads from another `ByteSource`.
It reads compressed bytes as it needs them, and returns the decompressed bytes in pieces of any size.
So memory never holds a whole file, compressed or decompressed.
The desktop and the devices use the same code.

## Memory

The caller provides the 32 KB window that the format requires, because a compressed block can repeat output from that far back.
The object itself is under 3 KB, and the inflater allocates nothing.

The inflater can read up to 260 bytes past the end of the stream.
If the caller needs those bytes, the source must end where the stream ends.

## Speed

On an X4, the inflater consumes compressed bytes faster than the SD card delivers them, including the time for the ZIP checksum (measured on the device).
Four design choices matter most:

- **The loop that decodes a compressed block keeps the input's state in local variables.**
  If the state were in the object, the compiler would have to load and store it for every symbol, because any byte that the loop writes might change it.
- **One lookup decodes most symbols.**
  Each code has a table for its short patterns, and an entry contains everything that the loop needs: the byte of a literal, or the base and the number of extra bits of a length or a distance.
- **The inflater writes its output once, into the window**, and copies it to the caller in contiguous pieces.
- **The inflater copies repeats and stored blocks several bytes at a time.**
  Most repeats in text are a few bytes long, so the loop copies them without a call, which would take longer than the copy.
  The data of a PNG picture also contains long repeats that overlap their own source.
  The inflater builds such a repeat from copies, each twice as long as the one before.

## Invalid input

For any input, the inflater either produces the data that the input encodes, or stops and reports why (`kBadData`, `kTruncated`, `kSourceFailed`).
It does not check that the data is correct.
`ZipEntryReader` compares it with the checksum in the ZIP file.

No stream can make a single `Read()` call run for long.
DEFLATE allows a stream in which every byte of output needs a separate block with its own codes, or in which many consecutive blocks contain nothing.
If a call always filled its destination, a megabyte of such input could keep it busy until the input ended.
Two limits prevent this:

- A call starts at most `kMaxBlocksPerRead` blocks, and then returns the output so far, which may be less than the caller requested.
- The inflater rejects a stream with more than `kMaxEmptyBlocksInARow` consecutive blocks without output.
  A compressor writes an empty block to flush its output, and writes at most three in a row.

`Inflater::MostInputFor()` returns the most bytes that one call can read from its source.

## The checksum

`core/checksum.h` computes the CRC-32 of the ZIP format, which the entry reader updates for every byte that it returns.
It uses one table of 256 numbers, which occupies 1 KB of flash, and one lookup per byte.
In a comparison of three methods on an X4, this method read whole books fastest.
A table of 16 numbers is slower.
Four tables of 256 numbers compute the checksum almost twice as fast, but they slow down the code that runs between two updates, so reading the books took longer.

## Tests

```
./build/host/tests/core_tests --gtest_filter='Inflater.*:Crc32*'
```

The tests build streams for each rule of the format and for each way to break it, and compare the inflater with zlib on generated data.
They check every call against `MostInputFor()`.
The `inflate` fuzz target covers arbitrary input ([Fuzzing](fuzzing.md)).
