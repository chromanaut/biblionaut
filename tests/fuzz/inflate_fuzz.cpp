// The fuzz target for the inflater (core/inflate.h).
//
// The input:
//
//   byte 0   bits 0 to 2: how many bytes the target requests in each call
//            bits 3 to 5: how many bytes the source returns in each call
//   the rest a DEFLATE stream, or bytes that look like one
//
// The inflater reads the stream twice: once in pieces of 1 KB from a source
// that returns all that is requested, and once in the pieces that byte 0
// chooses. zlib reads it too. What must hold, whatever the bytes are:
//
//   - no call reads more from the source than MostInputFor() allows a call
//     of its size;
//   - a call returns no more than was requested, and returns nothing
//     only when the stream has ended correctly;
//   - once the stream has ended or failed, it stays so;
//   - the two readings return the same bytes and end the same way, however
//     the stream and the output were cut up (except for how a reading ended
//     when the target stopped it for having run long enough: see
//     kMostOutput);
//   - the output is what zlib produces from the same stream, as far as both
//     go; the inflater reports a stream as complete only if zlib does; and
//     a stream that zlib reports as complete, the inflater reports as
//     complete too, unless more than kMaxEmptyBlocksInARow blocks in a row of
//     it produce nothing. The inflater rejects such a stream as bad data, and
//     zlib does not. The target has zlib stop at the end of each block, and
//     counts them.

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/inflate.h"
#include "fuzz_support.h"

namespace {

using bn::core::Inflater;
using Status = bn::core::Inflater::Status;

// A stream of a few KB can stand for hundreds of times as much output. Past
// this much output, the target stops a reading: the engine looks for faults
// in what the stream holds, not in how long a reading can be made to run.
// The target stops two readings of one stream at slightly different points,
// each at the end of a call, so one may have reached a fault that lies just
// past this limit and the other not: the target checks how a reading ended
// only if it did not stop the reading.
constexpr std::size_t kMostOutput = 1048576;
// In the reading in pieces, how many calls the target makes with the chosen
// size before it makes the rest with a large one. A megabyte read a byte at
// a time would take most of the engine's time.
constexpr std::size_t kCallsInSmallPieces = 4096;
constexpr std::size_t kLargePiece = 4096;

constexpr std::array<std::size_t, 8> kOutputPieces = {1, 2, 3, 7, 64, 257, 1024, 4096};
constexpr std::array<std::size_t, 8> kSourcePieces = {1, 2, 3, 17, 100, 255, 256, 256};

struct Reading {
  std::vector<std::uint8_t> out;
  Status status = Status::kRunning;
  bool leftOff = false;  // It reached kMostOutput, and the target stopped it before the end.
};

Reading Inflate(std::span<const std::uint8_t> stream, std::size_t outputPiece, std::size_t sourcePiece) {
  bn::fuzz::PiecewiseSource source(stream, sourcePiece);
  // The window starts each reading filled with bytes that are not output:
  // nothing already in it may ever reach the output.
  static std::vector<std::uint8_t> window(Inflater::kWindowBytes);
  std::fill(window.begin(), window.end(), std::uint8_t{0xA5});
  Inflater inflater(source, window);

  Reading reading;
  std::vector<std::uint8_t> piece(std::max(outputPiece, kLargePiece));
  std::size_t calls = 0;
  for (;;) {
    const std::size_t wanted = calls < kCallsInSmallPieces ? outputPiece : kLargePiece;
    ++calls;
    const std::size_t takenBefore = source.Taken();
    const std::ptrdiff_t read = inflater.Read(std::span(piece).first(wanted));
    BN_FUZZ_CHECK(source.Taken() - takenBefore <= Inflater::MostInputFor(wanted),
                  "a call took more from its source than a call of its size may");
    if (read <= 0) {
      BN_FUZZ_CHECK(read == 0 || read == bn::core::ByteSource::kError, "a call gave back a count below zero");
      if (read == 0) {
        BN_FUZZ_CHECK(inflater.CurrentStatus() == Status::kDone, "a call gave nothing though the stream had not ended");
      } else {
        BN_FUZZ_CHECK(inflater.CurrentStatus() == Status::kBadData || inflater.CurrentStatus() == Status::kTruncated,
                      "a stream from a source that works failed with something other than bad data or truncated");
      }
      // And it stays ended.
      const Status ended = inflater.CurrentStatus();
      BN_FUZZ_CHECK(inflater.Read(std::span(piece).first(wanted)) == read && inflater.CurrentStatus() == ended,
                    "a stream that had ended went on");
      break;
    }
    BN_FUZZ_CHECK(static_cast<std::size_t>(read) <= wanted, "a call gave more than it was asked for");
    reading.out.insert(reading.out.end(), piece.begin(), piece.begin() + read);
    if (reading.out.size() >= kMostOutput) {
      reading.leftOff = true;
      break;
    }
  }
  reading.status = inflater.CurrentStatus();
  BN_FUZZ_CHECK(inflater.BytesOut() == reading.out.size(), "the count of bytes produced is not what was produced");
  return reading;
}

// What zlib produces from the same stream.
struct Reference {
  enum class End : std::uint8_t { kWhole, kBad, kCutShort, kLeftOff, kUnknown };
  std::vector<std::uint8_t> out;
  End end = End::kUnknown;
  unsigned mostEmptyInARow = 0;  // Of the blocks that zlib finished, the most in a row that produced nothing.
};

Reference InflateWithZlib(std::span<const std::uint8_t> stream) {
  Reference reference;
  z_stream z = {};
  // Fifteen bits of window, and the minus sign for a raw stream, with no
  // zlib header or trailer around it.
  if (inflateInit2(&z, -15) != Z_OK) {
    return reference;
  }
  std::vector<std::uint8_t> input(stream.begin(), stream.end());  // zlib's interface is not const about its input.
  z.next_in = input.data();
  z.avail_in = static_cast<uInt>(input.size());
  static std::vector<std::uint8_t> chunk(65536);
  unsigned emptyInARow = 0;
  uLong madeBefore = 0;  // By the end of the last block.
  for (;;) {
    z.next_out = chunk.data();
    z.avail_out = static_cast<uInt>(chunk.size());
    const int result = inflate(&z, Z_BLOCK);
    if (result == Z_OK && (static_cast<unsigned>(z.data_type) & 128U) != 0) {  // It stopped at the end of a block.
      emptyInARow = z.total_out == madeBefore ? emptyInARow + 1 : 0;
      madeBefore = z.total_out;
      reference.mostEmptyInARow = std::max(reference.mostEmptyInARow, emptyInARow);
    }
    reference.out.insert(reference.out.end(), chunk.begin(),
                         chunk.begin() + static_cast<std::ptrdiff_t>(chunk.size() - z.avail_out));
    if (result == Z_STREAM_END) {
      reference.end = Reference::End::kWhole;
    } else if (result == Z_DATA_ERROR) {
      reference.end = Reference::End::kBad;
    } else if (result == Z_BUF_ERROR) {
      reference.end = Reference::End::kCutShort;  // It can do no more without more input, and there is none.
    } else if (result != Z_OK) {
      reference.end = Reference::End::kUnknown;
    } else if (reference.out.size() > kMostOutput + kLargePiece) {
      reference.end = Reference::End::kLeftOff;
    } else {
      continue;
    }
    break;
  }
  inflateEnd(&z);
  return reference;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  const std::span<const std::uint8_t> stream = input.Rest();

  const Reading plain = Inflate(stream, 1024, 256);
  const Reading pieces = Inflate(stream, kOutputPieces[choices & 7U], kSourcePieces[(choices >> 3U) & 7U]);
  BN_FUZZ_CHECK(pieces.leftOff == plain.leftOff, "a stream was left off read in large pieces and not in small ones");
  BN_FUZZ_CHECK(plain.leftOff || pieces.status == plain.status,
                "a stream ended one way read in large pieces and another way read in small ones");
  // When the target stopped them, the two readings went past the limit by
  // different amounts.
  const std::size_t both = std::min(plain.out.size(), pieces.out.size());
  BN_FUZZ_CHECK(
      (plain.leftOff || plain.out.size() == pieces.out.size()) &&
          std::equal(plain.out.begin(), plain.out.begin() + static_cast<std::ptrdiff_t>(both), pieces.out.begin()),
      "a stream gave different bytes read in large pieces and in small ones");

  const Reference reference = InflateWithZlib(stream);
  const std::size_t common = std::min(plain.out.size(), reference.out.size());
  BN_FUZZ_CHECK(
      std::equal(plain.out.begin(), plain.out.begin() + static_cast<std::ptrdiff_t>(common), reference.out.begin()),
      "the bytes that came out are not the bytes zlib gets from the same stream");
  if (plain.leftOff || reference.end == Reference::End::kLeftOff || reference.end == Reference::End::kUnknown) {
    return 0;
  }
  if (plain.status == Status::kDone) {
    BN_FUZZ_CHECK(reference.end == Reference::End::kWhole && reference.out.size() == plain.out.size(),
                  "a stream was called whole that zlib does not call whole, or not at that length");
  }
  if (reference.end == Reference::End::kWhole) {
    const bool refused = reference.mostEmptyInARow > Inflater::kMaxEmptyBlocksInARow;
    BN_FUZZ_CHECK(plain.status == (refused ? Status::kBadData : Status::kDone),
                  "a stream that zlib calls whole was refused, or one with too many empty blocks in a row was not");
  }
  return 0;
}
