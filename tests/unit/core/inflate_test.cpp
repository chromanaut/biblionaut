#include "core/inflate.h"

#include <gtest/gtest.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <ostream>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "core/byte_source.h"
#include "source_fakes.h"

namespace bn::core {

// Makes a failed test print the name of a status. GoogleTest finds this function
// through the status's namespace. It would not find the function in an unnamed
// namespace, so the function is static.
// NOLINTNEXTLINE(misc-use-anonymous-namespace)
static void PrintTo(Inflater::Status status, std::ostream* out) { *out << InflaterStatusName(status); }

}  // namespace bn::core

namespace {

using bn::core::ByteSource;
using bn::core::Inflater;
using bn::test::PieceSource;
using Status = bn::core::Inflater::Status;
using Bytes = std::vector<std::uint8_t>;

Bytes BytesOf(std::string_view text) { return {text.begin(), text.end()}; }

struct Result {
  Bytes out;
  Status status = Status::kRunning;
  std::size_t taken = 0;             // All bytes that were read from the source.
  std::size_t mostTakenByACall = 0;  // The most bytes that one call read.
};

// Inflates `compressed`. The source returns `sourcePiece` bytes at a time, and
// the caller requests `outputPiece` bytes at a time. Stops at `limit` bytes of
// output, so that a damaged stream cannot make a test run forever.
//
// Checks that no call reads more than MostInputFor() allows, for any stream.
Result Inflate(const Bytes& compressed, std::size_t sourcePiece = SIZE_MAX, std::size_t outputPiece = 4096,
               std::size_t limit = 8U << 20U) {
  PieceSource source(compressed, sourcePiece);
  // All calls share one window, and do not clear it. Allocating a new window
  // each time takes longer than inflating most of these streams. The old
  // contents also make the test harder, because the inflater must never return
  // them.
  static Bytes window(Inflater::kWindowBytes);
  Inflater inflater(source, window);
  Result result;
  // Read directly into the output, which doubles in size when it is full. This
  // is much faster than appending pieces of one byte.
  std::size_t used = 0;
  while (used < limit) {
    if (result.out.size() - used < outputPiece) {
      result.out.resize(std::max({result.out.size() * 2, used + outputPiece, std::size_t{4096}}));
    }
    const std::size_t takenBefore = source.Taken();
    const std::ptrdiff_t read = inflater.Read(std::span<std::uint8_t>(result.out.data() + used, outputPiece));
    const std::size_t taken = source.Taken() - takenBefore;
    EXPECT_LE(taken, Inflater::MostInputFor(outputPiece)) << "in one call, after " << used << " bytes of output";
    result.mostTakenByACall = std::max(result.mostTakenByACall, taken);
    if (read <= 0) {
      break;
    }
    used += static_cast<std::size_t>(read);
  }
  result.out.resize(used);
  result.status = inflater.CurrentStatus();
  result.taken = source.Taken();
  EXPECT_EQ(inflater.BytesOut(), result.out.size());
  return result;
}

// Writes a DEFLATE stream one field at a time, so that a test can define a
// valid or an invalid stream exactly.
class StreamWriter {
 public:
  // Writes the lowest `count` bits of `value`, lowest bit first, as the format
  // stores every field except a prefix code.
  StreamWriter& Bits(std::uint32_t value, unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
      Bit((value >> i) & 1U);
    }
    return *this;
  }
  // Writes a pattern of a prefix code, highest bit first.
  StreamWriter& Pattern(std::uint32_t pattern, unsigned count) {
    for (unsigned i = count; i > 0; --i) {
      Bit((pattern >> (i - 1)) & 1U);
    }
    return *this;
  }
  StreamWriter& BlockHeader(bool last, unsigned kind) { return Bits(last ? 1 : 0, 1).Bits(kind, 2); }
  // Writes a literal or length symbol in the fixed code.
  StreamWriter& Fixed(unsigned symbol) {
    if (symbol < 144) {
      return Pattern(0x30 + symbol, 8);
    }
    if (symbol < 256) {
      return Pattern(0x190 + (symbol - 144), 9);
    }
    if (symbol < 280) {
      return Pattern(symbol - 256, 7);
    }
    return Pattern(0xC0 + (symbol - 280), 8);
  }
  StreamWriter& FixedText(std::string_view text) {
    for (const char ch : text) {
      Fixed(static_cast<unsigned char>(ch));
    }
    return *this;
  }
  // Writes a distance symbol in the fixed code, in which each has five bits.
  StreamWriter& FixedDistance(unsigned symbol) { return Pattern(symbol, 5); }
  StreamWriter& ToByteBoundary() {
    while (used_ % 8 != 0) {
      Bit(0);
    }
    return *this;
  }
  StreamWriter& Byte(std::uint8_t byte) { return Bits(byte, 8); }
  StreamWriter& Raw(std::string_view text) {
    for (const char ch : text) {
      Byte(static_cast<std::uint8_t>(ch));
    }
    return *this;
  }
  // Writes the lengths of a stored block, which follow the three bits that
  // begin every block.
  StreamWriter& StoredLength(std::uint16_t length) {
    return ToByteBoundary().Bits(length, 16).Bits(static_cast<std::uint16_t>(~length), 16);
  }

  Bytes Done() {
    ToByteBoundary();
    return bytes_;
  }

 private:
  void Bit(std::uint32_t bit) {
    if (used_ % 8 == 0) {
      bytes_.push_back(0);
    }
    bytes_.back() = static_cast<std::uint8_t>(bytes_.back() | (bit << (used_ % 8)));
    ++used_;
  }

  Bytes bytes_;
  std::size_t used_ = 0;
};

// Begins a block that defines its own codes, with `literals` literal and length
// codes, `distances` distance codes, and the lengths of the code-length code in
// the format's order.
StreamWriter DynamicHeader(unsigned literals, unsigned distances, std::initializer_list<unsigned> codeLengthLengths) {
  StreamWriter writer;
  writer.BlockHeader(true, 2).Bits(literals - 257, 5).Bits(distances - 1, 5);
  writer.Bits(static_cast<std::uint32_t>(codeLengthLengths.size()) - 4, 4);
  for (const unsigned length : codeLengthLengths) {
    writer.Bits(length, 3);
  }
  return writer;
}

// ---- Valid streams ----

TEST(Inflater, ReadsAStoredBlock) {
  const Bytes stream = StreamWriter().BlockHeader(true, 0).StoredLength(5).Raw("hello").Done();
  const Result result = Inflate(stream);
  EXPECT_EQ(result.out, BytesOf("hello"));
  EXPECT_EQ(result.status, Status::kDone);
}

TEST(Inflater, ReadsAnEmptyStream) {
  // The shortest possible stream is a fixed-code block that contains only the
  // end-of-block symbol.
  const Result fixed = Inflate(StreamWriter().BlockHeader(true, 1).Fixed(256).Done());
  EXPECT_TRUE(fixed.out.empty());
  EXPECT_EQ(fixed.status, Status::kDone);

  const Result stored = Inflate(StreamWriter().BlockHeader(true, 0).StoredLength(0).Done());
  EXPECT_TRUE(stored.out.empty());
  EXPECT_EQ(stored.status, Status::kDone);
}

TEST(Inflater, ReadsLiteralsInTheFixedCode) {
  // Use one literal from each of the four ranges of symbols in the fixed code.
  const Bytes expected = {'a', 0x00, 0x8F, 0x90, 0xFF, 'z'};
  StreamWriter writer;
  writer.BlockHeader(true, 1);
  for (const std::uint8_t byte : expected) {
    writer.Fixed(byte);
  }
  const Result result = Inflate(writer.Fixed(256).Done());
  EXPECT_EQ(result.out, expected);
  EXPECT_EQ(result.status, Status::kDone);
}

TEST(Inflater, RepeatsEarlierOutput) {
  // After "abc" come three repeats: length 3 from distance 3, length 4 from
  // distance 1, which overlaps its own output, and the maximum length, 258,
  // from distance 2.
  StreamWriter writer;
  writer.BlockHeader(true, 1).FixedText("abc");
  writer.Fixed(257).FixedDistance(2);  // Length 3, distance 3.
  writer.Fixed(258).FixedDistance(0);  // Length 4, distance 1.
  writer.Fixed(285).FixedDistance(1);  // Length 258, distance 2.
  const Result result = Inflate(writer.Fixed(256).Done());
  std::string expected = "abcabccccc";
  for (int i = 0; i < 258; ++i) {
    expected.push_back('c');
  }
  EXPECT_EQ(result.out, BytesOf(expected));
  EXPECT_EQ(result.status, Status::kDone);
}

TEST(Inflater, AddsTheExtraBitsOfLengthsAndDistances) {
  // A repeat follows twenty bytes. Its length is 11 + 1 (symbol 265, with its
  // one extra bit set), and its distance is 13 + 3 (symbol 7, with its two
  // extra bits set).
  const std::string start = "0123456789abcdefghij";
  StreamWriter writer;
  writer.BlockHeader(true, 1).FixedText(start);
  writer.Fixed(265).Bits(1, 1).FixedDistance(7).Bits(3, 2);
  const Result result = Inflate(writer.Fixed(256).Done());
  EXPECT_EQ(result.out, BytesOf(start + start.substr(4, 12)));
}

TEST(Inflater, ReachesBackAsFarAsTheWindowAndNoFurther) {
  // The largest distance is 32,768 bytes: symbol 29 with all thirteen extra
  // bits set. zlib never writes such a distance, so the comparison with zlib
  // does not cover it.
  const auto plain = [](std::size_t count) {
    Bytes bytes(count);
    for (std::size_t i = 0; i < count; ++i) {
      bytes[i] = static_cast<std::uint8_t>((i * 31) ^ (i >> 8U));
    }
    return bytes;
  };
  // Returns a stream of `before` stored bytes, and then a repeat of length 258
  // from distance 32,768.
  const auto stream = [&](std::size_t before) {
    StreamWriter writer;
    writer.BlockHeader(false, 0).StoredLength(static_cast<std::uint16_t>(before));
    for (const std::uint8_t byte : plain(before)) {
      writer.Byte(byte);
    }
    return writer.BlockHeader(true, 1).Fixed(285).FixedDistance(29).Bits(8191, 13).Fixed(256).Done();
  };
  const auto expected = [&](std::size_t before) {
    Bytes bytes = plain(before);
    for (std::size_t i = 0; i < 258; ++i) {
      bytes.push_back(bytes[before - 32768 + i]);
    }
    return bytes;
  };

  // The repeat starts at the very first byte.
  const Result first = Inflate(stream(32768));
  EXPECT_EQ(first.status, Status::kDone);
  EXPECT_TRUE(first.out == expected(32768));

  // The output is longer than the window, so the window has wrapped around.
  const Result wrapped = Inflate(stream(40000), 100, 333);
  EXPECT_EQ(wrapped.status, Status::kDone);
  EXPECT_TRUE(wrapped.out == expected(40000));

  // The distance reaches one byte before the start of the output.
  const Result tooFar = Inflate(stream(32767));
  EXPECT_EQ(tooFar.status, Status::kBadData);
  EXPECT_TRUE(tooFar.out == plain(32767));
}

// Writes a repeat in the fixed code: the length's symbol and extra bits, and
// then the distance's. The tables are those of RFC 1951, section 3.2.5.
void FixedRepeat(StreamWriter& writer, unsigned length, unsigned distance) {
  static constexpr std::array<unsigned, 29> kLengths = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                                        31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
  static constexpr std::array<unsigned, 29> kLengthBits = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                           2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
  static constexpr std::array<unsigned, 30> kDistances = {
      1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
      193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
  static constexpr std::array<unsigned, 30> kDistanceBits = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                                             6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
  // Find the last symbol whose base value is not above the requested value.
  std::size_t lengthSymbol = kLengths.size() - 1;
  while (kLengths[lengthSymbol] > length) {
    --lengthSymbol;
  }
  std::size_t distanceSymbol = kDistances.size() - 1;
  while (kDistances[distanceSymbol] > distance) {
    --distanceSymbol;
  }
  writer.Fixed(257 + static_cast<unsigned>(lengthSymbol))
      .Bits(length - kLengths[lengthSymbol], kLengthBits[lengthSymbol]);
  writer.FixedDistance(static_cast<unsigned>(distanceSymbol))
      .Bits(distance - kDistances[distanceSymbol], kDistanceBits[distanceSymbol]);
}

TEST(Inflater, CopiesRepeatsOfEveryShapeAcrossTheWindowsEnd) {
  // The window is a ring buffer, so the source and the destination of a repeat
  // can each wrap around its end, where the inflater has to split the copy. The
  // test covers short and long repeats, at distances from one byte to the whole
  // window, including repeats that overlap their own output. It places each
  // repeat across the end of the window twice: first with only one byte before
  // the end, and then with only one byte after it.
  Bytes expected;
  StreamWriter writer;
  writer.BlockHeader(true, 1);
  const auto repeat = [&](unsigned length, unsigned distance) {
    FixedRepeat(writer, length, distance);
    for (unsigned i = 0; i < length; ++i) {
      expected.push_back(expected[expected.size() - distance]);
    }
  };
  // Extends the output to `target` bytes with long repeats and a few literals,
  // which need far fewer bits than literals alone.
  const auto advanceTo = [&](std::size_t target) {
    while (expected.size() < target) {
      const std::size_t left = target - expected.size();
      if (left < 3) {
        const auto byte = static_cast<std::uint8_t>(expected.size() * 7);
        writer.Fixed(byte);
        expected.push_back(byte);
      } else {
        // Do not leave one or two bytes, which would be too short for a repeat.
        repeat(static_cast<unsigned>(left <= 258 ? left : std::min<std::size_t>(left - 3, 258)), 30011);
      }
    }
  };

  // Start with more than a window of random bytes, which the repeats copy.
  // NOLINTNEXTLINE(bugprone-random-generator-seed): a fixed seed makes a failure reproducible.
  std::mt19937 random(1951);
  for (int i = 0; i < 33000; ++i) {
    const auto byte = static_cast<std::uint8_t>(random());
    writer.Fixed(byte);
    expected.push_back(byte);
  }
  for (const unsigned distance : {1U, 2U, 5U, 16U, 17U, 259U, 32767U, 32768U}) {
    for (const unsigned length : {3U, 15U, 16U, 17U, 258U}) {
      for (const unsigned before : {1U, length - 1}) {
        // Find the next end of the window that is far enough ahead.
        const std::size_t end = (((expected.size() + 600) / Inflater::kWindowBytes) + 1) * Inflater::kWindowBytes;
        advanceTo(end - before);
        repeat(length, distance);
      }
    }
  }
  const Bytes stream = writer.Fixed(256).Done();

  // Request output in pieces that are smaller than the window, larger than the
  // window, and larger than the whole output. Then use a source that returns a
  // few bytes at a time.
  for (const std::size_t outputPiece :
       {std::size_t{1000}, std::size_t{4096}, std::size_t{33000}, std::size_t{5000000}}) {
    const Result result = Inflate(stream, SIZE_MAX, outputPiece);
    EXPECT_EQ(result.status, Status::kDone) << "requested " << outputPiece << " at a time";
    EXPECT_TRUE(result.out == expected) << "requested " << outputPiece << " at a time";
  }
  const Result fed = Inflate(stream, 7, 257);
  EXPECT_EQ(fed.status, Status::kDone);
  EXPECT_TRUE(fed.out == expected);
}

TEST(Inflater, CopiesStoredBlocksInRunsWhereverTheyBeginAndEnd) {
  // The inflater copies as many bytes of a stored block at a time as are
  // contiguous in its input buffer and fit before the end of the window. The
  // first two bytes, or none, may already be in its bit buffer, depending on
  // where the block's header ends. So the test writes blocks of many lengths,
  // each after a different number of literals, and reads them from sources with
  // several piece sizes. The output is longer than two windows.
  Bytes expected;
  StreamWriter writer;
  // NOLINTNEXTLINE(bugprone-random-generator-seed): a fixed seed makes a failure reproducible.
  std::mt19937 random(1996);
  unsigned literals = 0;
  for (int round = 0; round < 3; ++round) {
    for (const std::size_t length : {0U, 1U, 2U, 3U, 4U, 5U, 255U, 256U, 257U, 511U, 1000U, 30000U, 65535U}) {
      writer.BlockHeader(false, 1);
      for (unsigned i = 0; i < literals; ++i) {
        const auto byte = static_cast<std::uint8_t>(random());
        writer.Fixed(byte);
        expected.push_back(byte);
      }
      writer.Fixed(256);
      literals = (literals + 1) % 11;
      writer.BlockHeader(false, 0).StoredLength(static_cast<std::uint16_t>(length));
      for (std::size_t i = 0; i < length; ++i) {
        const auto byte = static_cast<std::uint8_t>(random());
        writer.Byte(byte);
        expected.push_back(byte);
      }
    }
  }
  const Bytes stream = writer.BlockHeader(true, 1).Fixed(256).Done();

  for (const std::size_t sourcePiece : {SIZE_MAX, std::size_t{1}, std::size_t{7}, std::size_t{255}, std::size_t{257}}) {
    for (const std::size_t outputPiece : {std::size_t{3}, std::size_t{1000}, std::size_t{4096}, std::size_t{70000}}) {
      const Result result = Inflate(stream, sourcePiece, outputPiece);
      EXPECT_EQ(result.status, Status::kDone) << sourcePiece << " in, " << outputPiece << " out";
      EXPECT_TRUE(result.out == expected) << sourcePiece << " in, " << outputPiece << " out";
    }
  }
}

// Returns the patterns of a code, computed from the length of each symbol's
// pattern (0 for a symbol without a pattern), by the rule of RFC 1951, section
// 3.2.2.
std::vector<unsigned> PatternsOf(const std::vector<unsigned>& lengths) {
  std::array<unsigned, 17> counts{};
  for (const unsigned length : lengths) {
    ++counts.at(length);
  }
  counts[0] = 0;
  std::array<unsigned, 17> next{};
  unsigned pattern = 0;
  for (unsigned bits = 1; bits <= 15; ++bits) {
    pattern = (pattern + counts.at(bits - 1)) << 1U;
    next.at(bits) = pattern;
  }
  std::vector<unsigned> patterns(lengths.size());
  for (std::size_t symbol = 0; symbol < lengths.size(); ++symbol) {
    if (lengths[symbol] != 0) {
      patterns[symbol] = next.at(lengths[symbol])++;
    }
  }
  return patterns;
}

// Begins a block that defines two codes with these lengths. In its code-length
// code, each of the lengths 0 to 15 has a pattern of four bits that equals the
// length. The three symbols that repeat a length have no pattern.
void OwnCodes(StreamWriter& writer, bool last, const std::vector<unsigned>& literals,
              const std::vector<unsigned>& distances) {
  writer.BlockHeader(last, 2);
  writer.Bits(static_cast<std::uint32_t>(literals.size()) - 257, 5)
      .Bits(static_cast<std::uint32_t>(distances.size()) - 1, 5);
  writer.Bits(19 - 4, 4);
  // In the format's order, the three symbols that repeat a length come first.
  for (unsigned i = 0; i < 19; ++i) {
    writer.Bits(i < 3 ? 0 : 4, 3);
  }
  for (const unsigned length : literals) {
    writer.Pattern(length, 4);
  }
  for (const unsigned length : distances) {
    writer.Pattern(length, 4);
  }
}

TEST(Inflater, RefillsItsBitBufferInsideA28BitDistance) {
  // A distance can use 28 bits: a pattern of 15 bits and 13 extra bits. The bit
  // buffer contains at least 25 bits before a symbol, so as few as 10 can
  // remain after the pattern, and the inflater must refill the buffer before it
  // reads the extra bits. This block's distance code gives the two largest
  // distance symbols patterns of 15 bits. The repeats with these symbols start
  // at different bits of a byte.
  std::vector<unsigned> literals(286, 0);
  literals['a'] = 2;
  literals['b'] = 2;
  literals[256] = 2;
  literals[257] = 3;  // A repeat of 3.
  literals[285] = 3;  // A repeat of 258.
  std::vector<unsigned> distances(30, 0);
  distances[21] = 1;  // From distance 1,537 to 2,048, with nine extra bits.
  for (unsigned symbol = 0; symbol <= 12; ++symbol) {
    distances[symbol] = symbol + 2;  // Unused symbols, which occupy the patterns of 2 to 14 bits.
  }
  distances[28] = 15;  // From distance 16,385, with thirteen extra bits.
  distances[29] = 15;  // From distance 24,577, with thirteen extra bits.
  const std::vector<unsigned> literalPatterns = PatternsOf(literals);
  const std::vector<unsigned> distancePatterns = PatternsOf(distances);

  Bytes expected;
  StreamWriter writer;
  OwnCodes(writer, true, literals, distances);
  const auto literal = [&](unsigned char letter) {
    writer.Pattern(literalPatterns[letter], literals[letter]);
    expected.push_back(letter);
  };
  const auto copy = [&](unsigned length, unsigned distance) {
    for (unsigned i = 0; i < length; ++i) {
      expected.push_back(expected[expected.size() - distance]);
    }
  };
  // Write random letters, so that a copy from a wrong distance is detected, and
  // then enough repeats for the largest distance.
  // NOLINTNEXTLINE(bugprone-random-generator-seed): a fixed seed makes a failure reproducible.
  std::mt19937 random(1951);
  for (int i = 0; i < 2000; ++i) {
    literal((random() & 1U) != 0 ? 'a' : 'b');
  }
  for (int i = 0; i < 100; ++i) {
    writer.Pattern(literalPatterns[285], 3).Pattern(distancePatterns[21], 1).Bits(2000 - 1537, 9);
    copy(258, 2000);
  }
  for (unsigned turn = 0; turn < 24; ++turn) {
    // Each letter uses two bits, and a repeat from far back uses 31 bits.
    for (unsigned i = 0; i < turn % 4; ++i) {
      literal(i % 2 == 0 ? 'a' : 'b');
    }
    const unsigned symbol = 28 + (turn % 2);
    const unsigned more = turn * 101;
    writer.Pattern(literalPatterns[257], 3).Pattern(distancePatterns[symbol], 15).Bits(more, 13);
    copy(3, (symbol == 28 ? 16385 : 24577) + more);
  }
  const Bytes stream = writer.Pattern(literalPatterns[256], 2).Done();

  for (const std::size_t sourcePiece : {SIZE_MAX, std::size_t{1}, std::size_t{2}, std::size_t{3}}) {
    const Result result = Inflate(stream, sourcePiece, 4096);
    EXPECT_EQ(result.status, Status::kDone) << sourcePiece << " in";
    EXPECT_TRUE(result.out == expected) << sourcePiece << " in";
  }
  const Result small = Inflate(stream, SIZE_MAX, 5);
  EXPECT_EQ(small.status, Status::kDone);
  EXPECT_TRUE(small.out == expected);

  // If the stream ends inside such a distance, the inflater returns all the
  // output before it, and then reports the truncation.
  const Result cut = Inflate(Bytes(stream.begin(), stream.end() - 2));
  EXPECT_EQ(cut.status, Status::kTruncated);
  EXPECT_LT(cut.out.size(), expected.size());
  EXPECT_TRUE(std::equal(cut.out.begin(), cut.out.end(), expected.begin()));
}

TEST(Inflater, ReadsBlocksOneAfterAnother) {
  StreamWriter writer;
  writer.BlockHeader(false, 0).StoredLength(3).Raw("one");
  writer.BlockHeader(false, 1).FixedText(" two").Fixed(256);
  writer.BlockHeader(false, 0).StoredLength(0);
  writer.BlockHeader(false, 1).Fixed(256);
  // A repeat may reach back into an earlier block.
  writer.BlockHeader(true, 1).Fixed(257).FixedDistance(4).Bits(0, 1).Fixed(256);  // Length 3, distance 5: "e t".
  const Result result = Inflate(writer.Done());
  EXPECT_EQ(result.out, BytesOf("one twoe t"));
  EXPECT_EQ(result.status, Status::kDone);
}

TEST(Inflater, ReadsABlockWithItsOwnCodes) {
  // The literal code has two symbols with patterns of one bit, 'a' (97) and the
  // end of the block. No distance symbol has a pattern. The code-length code
  // has two symbols, 0 and 1, with patterns of one bit. So the code lengths are
  // 97 zeros, a one, 158 zeros, a one, and a zero for the single distance
  // symbol.
  StreamWriter writer = DynamicHeader(257, 1, {0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1});
  // In the code-length code, symbol 0 has pattern 0 and symbol 1 has pattern 1.
  for (int i = 0; i < 97; ++i) {
    writer.Pattern(0, 1);
  }
  writer.Pattern(1, 1);
  for (int i = 0; i < 158; ++i) {
    writer.Pattern(0, 1);
  }
  writer.Pattern(1, 1);
  writer.Pattern(0, 1);
  // In the literal code, 'a' has pattern 0 and the end of the block has pattern
  // 1.
  writer.Pattern(0, 1).Pattern(0, 1).Pattern(0, 1).Pattern(1, 1);
  const Result result = Inflate(writer.Done());
  EXPECT_EQ(result.out, BytesOf("aaa"));
  EXPECT_EQ(result.status, Status::kDone);
}

TEST(Inflater, IgnoresWhatFollowsTheStream) {
  Bytes stream = StreamWriter().BlockHeader(true, 1).FixedText("end").Fixed(256).Done();
  stream.insert(stream.end(), {0xFF, 0xFF, 0x07, 0x00});
  const Result result = Inflate(stream);
  EXPECT_EQ(result.out, BytesOf("end"));
  EXPECT_EQ(result.status, Status::kDone);
}

// ---- Invalid streams ----

TEST(Inflater, RejectsABlockOfAnUnknownKind) {
  const Result result = Inflate(StreamWriter().BlockHeader(true, 3).Done());
  EXPECT_TRUE(result.out.empty());
  EXPECT_EQ(result.status, Status::kBadData);
}

TEST(Inflater, RejectsAStoredBlockWhoseTwoLengthsDisagree) {
  const Bytes stream = StreamWriter().BlockHeader(true, 0).ToByteBoundary().Bits(1, 16).Bits(0, 16).Raw("x").Done();
  EXPECT_EQ(Inflate(stream).status, Status::kBadData);
}

TEST(Inflater, RejectsARepeatFromBeforeTheStart) {
  // A repeat from distance 2 follows one byte of output.
  const Bytes stream = StreamWriter().BlockHeader(true, 1).FixedText("a").Fixed(257).FixedDistance(1).Fixed(256).Done();
  const Result result = Inflate(stream);
  EXPECT_EQ(result.out, BytesOf("a")) << "the output before the fault is still returned";
  EXPECT_EQ(result.status, Status::kBadData);

  // A repeat comes before any output.
  const Bytes atOnce = StreamWriter().BlockHeader(true, 1).Fixed(257).FixedDistance(0).Fixed(256).Done();
  EXPECT_EQ(Inflate(atOnce).status, Status::kBadData);
}

TEST(Inflater, RejectsSymbolsTheFormatDoesNotDefine) {
  // The fixed code has patterns for length symbols 286 and 287 and for distance
  // symbols 30 and 31, but the format does not define these symbols.
  for (const unsigned symbol : {286U, 287U}) {
    const Bytes stream = StreamWriter().BlockHeader(true, 1).FixedText("abc").Fixed(symbol).Fixed(256).Done();
    EXPECT_EQ(Inflate(stream).status, Status::kBadData) << symbol;
  }
  for (const unsigned symbol : {30U, 31U}) {
    const Bytes stream =
        StreamWriter().BlockHeader(true, 1).FixedText("abc").Fixed(257).FixedDistance(symbol).Fixed(256).Done();
    EXPECT_EQ(Inflate(stream).status, Status::kBadData) << symbol;
  }
}

TEST(Inflater, RejectsImpossibleCodes) {
  // This code-length code has unused patterns: one symbol with one bit.
  EXPECT_EQ(Inflate(DynamicHeader(257, 1, {0, 0, 0, 1}).Done()).status, Status::kBadData);
  // This one has too many symbols for their lengths: three with one bit.
  EXPECT_EQ(Inflate(DynamicHeader(257, 1, {1, 1, 1, 0}).Done()).status, Status::kBadData);

  // Symbol 16 repeats the previous length, but there is no previous length. The
  // code-length code has symbols 0 and 16, with patterns 0 and 1, because
  // symbols receive their patterns in numerical order.
  StreamWriter repeatFirst = DynamicHeader(257, 1, {1, 0, 0, 1});
  repeatFirst.Pattern(1, 1).Bits(0, 2);
  EXPECT_EQ(Inflate(repeatFirst.Done()).status, Status::kBadData);

  // Every length is zero, so the block has no codes. The code-length code has
  // symbols 0 and 18, with one bit each, and the block writes runs of 138 and
  // 120 zeros.
  StreamWriter nothing = DynamicHeader(257, 1, {0, 0, 1, 1});
  nothing.Pattern(1, 1).Bits(127, 7).Pattern(1, 1).Bits(109, 7);
  EXPECT_EQ(Inflate(nothing.Done()).status, Status::kBadData);

  // Each of the following streams is a valid stream with one error. In the
  // valid stream, literal 0, the end of the block, and the single distance
  // symbol have one bit each, and the data is one zero byte. Its code-length
  // code has symbols 1 (a length of one bit) and 18 (a run of zeros), with
  // patterns 0 and 1.
  const auto header = [](unsigned literals, unsigned distances) {
    return DynamicHeader(literals, distances, {0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1});
  };
  const auto one = [](StreamWriter& writer) { writer.Pattern(0, 1); };
  const auto zeros = [](StreamWriter& writer, unsigned count) { writer.Pattern(1, 1).Bits(count - 11, 7); };
  const auto withData = [](StreamWriter& writer) { return writer.Pattern(0, 1).Pattern(1, 1).Done(); };

  StreamWriter good = header(257, 1);
  one(good);
  zeros(good, 138);
  zeros(good, 117);
  one(good);  // The end of the block, symbol 256.
  one(good);  // The distance symbol.
  const Result fine = Inflate(withData(good));
  EXPECT_EQ(fine.out, Bytes{0});
  EXPECT_EQ(fine.status, Status::kDone);

  // The block has 287 literal and length codes, more than the format defines.
  StreamWriter manyLiterals = header(287, 1);
  one(manyLiterals);
  zeros(manyLiterals, 138);
  zeros(manyLiterals, 117);
  one(manyLiterals);
  zeros(manyLiterals, 30);
  one(manyLiterals);
  EXPECT_EQ(Inflate(withData(manyLiterals)).status, Status::kBadData);

  // The block has 31 distance codes, more than the format defines.
  StreamWriter manyDistances = header(257, 31);
  one(manyDistances);
  zeros(manyDistances, 138);
  zeros(manyDistances, 117);
  one(manyDistances);
  one(manyDistances);
  zeros(manyDistances, 30);
  EXPECT_EQ(Inflate(withData(manyDistances)).status, Status::kBadData);

  // A run of zeros continues ten places past the last length.
  StreamWriter overrun = header(257, 1);
  one(overrun);
  zeros(overrun, 138);
  zeros(overrun, 117);
  one(overrun);
  zeros(overrun, 11);
  EXPECT_EQ(Inflate(withData(overrun)).status, Status::kBadData);

  // The end of the block has no pattern, because literals 0 and 1 use both.
  StreamWriter noEnd = header(257, 1);
  one(noEnd);
  one(noEnd);
  zeros(noEnd, 138);
  zeros(noEnd, 117);
  one(noEnd);
  EXPECT_EQ(Inflate(withData(noEnd)).status, Status::kBadData);
}

TEST(Inflater, RejectsALiteralCodeWithTooManyOrTooFewPatterns) {
  // The code-length code has symbols 0, 1, and 2, with 1, 2, and 2 bits, and so
  // the patterns 0, 10, and 11. In the format's order, symbol 2 is the
  // sixteenth and symbol 1 the eighteenth.
  const auto header = [] { return DynamicHeader(257, 1, {0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 2}); };
  const auto zeros = [](StreamWriter& writer, int count) {
    for (int i = 0; i < count; ++i) {
      writer.Pattern(0, 1);
    }
  };

  // Three symbols have one bit, which allows only two patterns.
  StreamWriter tooMany = header();
  tooMany.Pattern(2, 2).Pattern(2, 2);
  zeros(tooMany, 254);
  tooMany.Pattern(2, 2);
  zeros(tooMany, 1);
  EXPECT_EQ(Inflate(tooMany.Done()).status, Status::kBadData);

  // Two symbols have two bits, which leaves half of the patterns unused.
  StreamWriter tooFew = header();
  tooFew.Pattern(3, 2);
  zeros(tooFew, 255);
  tooFew.Pattern(3, 2);
  zeros(tooFew, 1);
  EXPECT_EQ(Inflate(tooFew.Done()).status, Status::kBadData);

  // The format allows a code with one symbol of one bit, although one pattern
  // stays unused. The data must not use that pattern.
  StreamWriter onlyTheEnd = header();
  zeros(onlyTheEnd, 256);
  onlyTheEnd.Pattern(2, 2);
  zeros(onlyTheEnd, 1);
  StreamWriter usesTheOther = onlyTheEnd;
  const Result fine = Inflate(onlyTheEnd.Pattern(0, 1).Done());
  EXPECT_TRUE(fine.out.empty());
  EXPECT_EQ(fine.status, Status::kDone);
  EXPECT_EQ(Inflate(usesTheOther.Pattern(1, 1).Pattern(0, 1).Done()).status, Status::kBadData);
}

TEST(Inflater, ReportsAStreamThatEndsTooSoon) {
  EXPECT_EQ(Inflate({}).status, Status::kTruncated);

  // A stored block declares five bytes and contains two.
  const Bytes stored = StreamWriter().BlockHeader(true, 0).StoredLength(5).Raw("he").Done();
  const Result result = Inflate(stored);
  EXPECT_EQ(result.out, BytesOf("he"));
  EXPECT_EQ(result.status, Status::kTruncated);

  // Cut the stream at every length. The inflater must never report kDone or
  // return the whole output, and must return only bytes that the stream
  // encodes.
  const std::string text = "the quick brown fox jumps over the lazy dog, the quick brown fox";
  StreamWriter writer;
  writer.BlockHeader(false, 1).FixedText(text).Fixed(256);
  writer.BlockHeader(true, 0).StoredLength(4).Raw("tail");
  const Bytes whole = writer.Done();
  const Bytes expected = BytesOf(text + "tail");
  ASSERT_EQ(Inflate(whole).out, expected);
  for (std::size_t length = 0; length < whole.size(); ++length) {
    const Result cut = Inflate(Bytes(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(length)));
    EXPECT_EQ(cut.status, Status::kTruncated) << length;
    ASSERT_LT(cut.out.size(), expected.size()) << length;
    EXPECT_TRUE(std::equal(cut.out.begin(), cut.out.end(), expected.begin())) << length;
  }
}

TEST(Inflater, ReportsWhenTheSourceFails) {
  const Bytes stream = StreamWriter().BlockHeader(true, 0).StoredLength(600).Raw(std::string(600, 'x')).Done();
  PieceSource source(stream, 100);
  source.FailAt(300);
  std::vector<std::uint8_t> window(Inflater::kWindowBytes);
  Inflater inflater(source, window);
  Bytes out(1000);
  const std::ptrdiff_t first = inflater.Read(out);
  EXPECT_GT(first, 0);
  EXPECT_LT(first, 300);
  EXPECT_EQ(inflater.Read(out), ByteSource::kError);
  EXPECT_EQ(inflater.CurrentStatus(), Status::kSourceFailed);
  EXPECT_EQ(inflater.Read(out), ByteSource::kError) << "and it stays failed";
}

TEST(Inflater, NeedsAWindowOfTheFullSize) {
  const Bytes stream = StreamWriter().BlockHeader(true, 1).FixedText("x").Fixed(256).Done();
  PieceSource source(stream, SIZE_MAX);
  std::vector<std::uint8_t> window(Inflater::kWindowBytes - 1);
  Inflater inflater(source, window);
  Bytes out(10);
  EXPECT_EQ(inflater.Read(out), ByteSource::kError);
  EXPECT_EQ(inflater.CurrentStatus(), Status::kNoWindow);
  EXPECT_EQ(source.Calls(), 0);
}

TEST(Inflater, ReturnsNothingForAnEmptyDestinationAndKeepsItsPlace) {
  const Bytes stream = StreamWriter().BlockHeader(true, 1).FixedText("abc").Fixed(256).Done();
  PieceSource source(stream, SIZE_MAX);
  std::vector<std::uint8_t> window(Inflater::kWindowBytes);
  Inflater inflater(source, window);
  EXPECT_EQ(inflater.Read({}), 0);
  EXPECT_EQ(inflater.CurrentStatus(), Status::kRunning);
  Bytes out(10);
  EXPECT_EQ(inflater.Read(out), 3);
  EXPECT_EQ(inflater.Read(out), 0);
  EXPECT_EQ(inflater.CurrentStatus(), Status::kDone);
  EXPECT_EQ(inflater.Read(out), 0) << "a read after the end still returns nothing";
}

TEST(Inflater, CanBeResetToReadAnotherStream) {
  const Bytes first = StreamWriter().BlockHeader(true, 1).FixedText("first").Fixed(256).Done();
  // This stream is too short, so the inflater fails partway through it.
  const Bytes broken = StreamWriter().BlockHeader(true, 0).StoredLength(9).Raw("bro").Done();
  // This stream repeats output from before its own start. The inflater must not
  // return bytes of an earlier stream.
  const Bytes reachesBack = StreamWriter().BlockHeader(true, 1).Fixed(257).FixedDistance(0).Fixed(256).Done();
  const Bytes last = StreamWriter().BlockHeader(true, 1).FixedText("last").Fixed(256).Done();

  PieceSource firstSource(first, SIZE_MAX);
  std::vector<std::uint8_t> window(Inflater::kWindowBytes);
  Inflater inflater(firstSource, window);
  Bytes out(100);
  EXPECT_EQ(inflater.Read(out), 5);

  PieceSource brokenSource(broken, SIZE_MAX);
  inflater.Reset(brokenSource);
  EXPECT_EQ(inflater.BytesOut(), 0u);
  EXPECT_EQ(inflater.Read(out), 3);
  EXPECT_EQ(inflater.Read(out), ByteSource::kError);

  PieceSource reachingSource(reachesBack, SIZE_MAX);
  inflater.Reset(reachingSource);
  EXPECT_EQ(inflater.Read(out), ByteSource::kError);
  EXPECT_EQ(inflater.CurrentStatus(), Status::kBadData);

  PieceSource lastSource(last, SIZE_MAX);
  inflater.Reset(lastSource);
  ASSERT_EQ(inflater.Read(out), 4);
  EXPECT_EQ(Bytes(out.begin(), out.begin() + 4), BytesOf("last"));
  EXPECT_EQ(inflater.Read(out), 0);
  EXPECT_EQ(inflater.CurrentStatus(), Status::kDone);
}

// ---- The work of one call ----

// Writes the smallest block that defines its own codes. `text` is one letter,
// repeated, or empty. The code-length code has two symbols with one bit: symbol
// 1, a length of 1, and symbol 18, a run of zeros.
void TinyDynamicBlock(StreamWriter& writer, bool last, std::string_view text) {
  writer.BlockHeader(last, 2).Bits(0, 5).Bits(0, 5).Bits(18 - 4, 4);
  // In the format's order, symbol 18 is the third and symbol 1 the eighteenth.
  for (unsigned i = 0; i < 18; ++i) {
    writer.Bits(i == 2 || i == 17 ? 1 : 0, 3);
  }
  const auto zeros = [&writer](unsigned count) {
    while (count > 0) {
      // A run has 11 to 138 lengths, so leave at least 11 for the last run.
      unsigned run = std::min(count, 138U);
      if (count - run > 0 && count - run < 11) {
        run = count - 11;
      }
      EXPECT_GE(run, 11U);
      writer.Pattern(1, 1).Bits(run - 11, 7);
      count -= run;
    }
  };
  const auto one = [&writer] { writer.Pattern(0, 1); };
  if (text.empty()) {
    zeros(256);
  } else {
    const auto letter = static_cast<unsigned char>(text.front());
    zeros(letter);
    one();
    zeros(255U - letter);
  }
  one();  // The end of the block.
  one();  // One distance symbol, which the data does not use.
  // With text, the letter has pattern 0 and the end of the block pattern 1.
  // Without text, the end of the block has pattern 0.
  for (std::size_t i = 0; i < text.size(); ++i) {
    writer.Pattern(0, 1);
  }
  writer.Pattern(text.empty() ? 0 : 1, 1);
}

// Writes a block whose codes have the longest definition that the format
// allows, with a pattern of seven bits for each of the 286 and 30 code lengths.
// The block contains one zero byte or nothing. Its data begins after 2,283
// bits, the most that the start of a block can use.
void FattestDynamicBlock(StreamWriter& writer, bool last, bool withByte) {
  writer.BlockHeader(last, 2).Bits(286 - 257, 5).Bits(30 - 1, 5).Bits(19 - 4, 4);
  // In the code-length code, lengths 0, 1, 2, 3, and 6 have patterns of 1 to 5
  // bits, which this block does not use. Lengths 4, 5, 8, and 9 have the four
  // patterns of 7 bits.
  constexpr std::array<unsigned, 19> kBitsOfSymbol = {1, 2, 3, 4, 7, 7, 5, 0, 7, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  constexpr std::array<unsigned, 19> kOrder = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
  for (const unsigned symbol : kOrder) {
    writer.Bits(kBitsOfSymbol.at(symbol), 3);
  }
  const auto lengths = [&writer](unsigned count, unsigned length) {
    // The patterns of 7 bits belong to symbols 4, 5, 8, and 9, in this order.
    const unsigned pattern = length == 4 ? 0x7C : length == 5 ? 0x7D : length == 8 ? 0x7E : 0x7F;
    for (unsigned i = 0; i < count; ++i) {
      writer.Pattern(pattern, 7);
    }
  };
  // The literal code has 226 patterns of 8 bits and 60 of 9, and the distance
  // code 2 of 4 bits and 28 of 5. Neither code leaves a pattern unused.
  lengths(226, 8);
  lengths(60, 9);
  lengths(2, 4);
  lengths(28, 5);
  if (withByte) {
    writer.Pattern(0, 8);  // Literal 0 has the first pattern of 8 bits.
  }
  writer.Pattern((226U << 1U) + (256 - 226), 9);  // The end of the block has the thirty-first pattern of 9 bits.
}

// Writes an empty block. `kind` selects one of the three kinds of block.
void EmptyBlock(StreamWriter& writer, unsigned kind) {
  switch (kind % 3) {
    case 0:
      writer.BlockHeader(false, 0).StoredLength(0);
      break;
    case 1:
      writer.BlockHeader(false, 1).Fixed(256);
      break;
    default:
      TinyDynamicBlock(writer, false, "");
      break;
  }
}

TEST(Inflater, ReadsTheSmallestBlockWithItsOwnCodes) {
  // The tests below use these blocks, so check that they are valid.
  StreamWriter writer;
  TinyDynamicBlock(writer, false, "aaa");
  TinyDynamicBlock(writer, false, "");
  TinyDynamicBlock(writer, true, "z");
  const Result result = Inflate(writer.Done());
  EXPECT_EQ(result.out, BytesOf("aaaz"));
  EXPECT_EQ(result.status, Status::kDone);
}

TEST(Inflater, RejectsAStreamOfBlocksThatProduceNothing) {
  // The streams are a megabyte of empty stored blocks, and at least a quarter
  // of a megabyte of each other kind and of all three kinds mixed. A call has
  // no output to return, so it must fail long before it has read the whole
  // stream.
  struct Case {
    unsigned kind;  // 3 for a mix of all three.
    unsigned blocks;
  };
  for (const Case& made : {Case{0, 210'000}, Case{1, 210'000}, Case{2, 25'000}, Case{3, 60'000}}) {
    StreamWriter writer;
    for (unsigned block = 0; block < made.blocks; ++block) {
      EmptyBlock(writer, made.kind == 3 ? block : made.kind);
    }
    const Bytes stream = writer.Done();
    ASSERT_GT(stream.size(), 250'000u) << "kind " << made.kind;
    const Result result = Inflate(stream);
    EXPECT_EQ(result.status, Status::kBadData) << "kind " << made.kind;
    EXPECT_TRUE(result.out.empty()) << "kind " << made.kind;
    EXPECT_LT(result.taken, 1024u) << "kind " << made.kind;
  }
}

TEST(Inflater, AllowsAFewBlocksInARowThatProduceNothing) {
  // The empty blocks are between two blocks with output, and at the end of a
  // stream. With one more than kMaxEmptyBlocksInARow, the inflater returns the
  // earlier output, and then rejects the stream.
  for (const unsigned count : {1U, Inflater::kMaxEmptyBlocksInARow, Inflater::kMaxEmptyBlocksInARow + 1}) {
    StreamWriter writer;
    writer.BlockHeader(false, 1).FixedText("before").Fixed(256);
    for (unsigned block = 0; block < count; ++block) {
      EmptyBlock(writer, block);
    }
    writer.BlockHeader(false, 1).FixedText(" after").Fixed(256);
    for (unsigned block = 1; block < count; ++block) {
      EmptyBlock(writer, block);
    }
    writer.BlockHeader(true, 1).Fixed(256);
    const Result result = Inflate(writer.Done());
    if (count <= Inflater::kMaxEmptyBlocksInARow) {
      EXPECT_EQ(result.out, BytesOf("before after")) << count;
      EXPECT_EQ(result.status, Status::kDone) << count;
    } else {
      EXPECT_EQ(result.out, BytesOf("before")) << count;
      EXPECT_EQ(result.status, Status::kBadData) << count;
    }
  }
}

TEST(Inflater, LimitsTheBlocksItStartsInOneCallHoweverSmallTheyAre) {
  // In these streams, every byte of output needs a separate block, which can
  // also define its own codes. A call that requests much output returns only a
  // little, because it starts a limited number of blocks. The calls together
  // still return all of the output.
  constexpr std::size_t kBlocks = 20'000;
  for (const bool ownCodes : {false, true}) {
    StreamWriter writer;
    Bytes expected;
    for (std::size_t block = 0; block < kBlocks; ++block) {
      const char letter = static_cast<char>('a' + (block % 26));
      if (ownCodes) {
        TinyDynamicBlock(writer, false, std::string_view(&letter, 1));
      } else {
        writer.BlockHeader(false, 1).Fixed(static_cast<unsigned char>(letter)).Fixed(256);
      }
      expected.push_back(static_cast<std::uint8_t>(letter));
    }
    writer.BlockHeader(true, 1).Fixed(256);
    const Bytes stream = writer.Done();

    PieceSource source(stream, SIZE_MAX);
    Bytes window(Inflater::kWindowBytes);
    Inflater inflater(source, window);
    Bytes out(kBlocks + 100);
    std::size_t used = 0;
    std::size_t mostInACall = 0;
    for (;;) {
      const std::ptrdiff_t read = inflater.Read(std::span(out).subspan(used));
      if (read <= 0) {
        break;
      }
      mostInACall = std::max(mostInACall, static_cast<std::size_t>(read));
      used += static_cast<std::size_t>(read);
    }
    out.resize(used);
    EXPECT_EQ(inflater.CurrentStatus(), Status::kDone) << ownCodes;
    EXPECT_TRUE(out == expected) << ownCodes;
    // Each block produces one byte, so a call returns as many bytes as it
    // starts blocks.
    EXPECT_LE(mostInACall, Inflater::kMaxBlocksPerRead) << ownCodes;
    EXPECT_GE(mostInACall, 2u) << ownCodes;
  }
}

TEST(Inflater, ReadsNoMoreFromItsSourceInOneCallThanItStates) {
  // These streams need the most input for each call: blocks that define their
  // own codes and contain one byte, with the most empty blocks allowed between
  // them. The test uses the shortest such blocks, and then the longest. It
  // reads each stream one byte at a time, and in large pieces.
  for (const bool fattest : {false, true}) {
    StreamWriter writer;
    Bytes expected;
    for (unsigned block = 0; block < 60; ++block) {
      const bool last = block == 59;
      if (fattest) {
        FattestDynamicBlock(writer, last, true);
      } else {
        TinyDynamicBlock(writer, last, std::string_view("\0", 1));
      }
      expected.push_back(0);
      for (unsigned empty = 0; !last && empty < Inflater::kMaxEmptyBlocksInARow; ++empty) {
        if (fattest) {
          FattestDynamicBlock(writer, false, false);
        } else {
          TinyDynamicBlock(writer, false, "");
        }
      }
    }
    const Bytes stream = writer.Done();
    for (const std::size_t outputPiece : {1U, 2U, 64U, 4096U}) {
      const Result result = Inflate(stream, SIZE_MAX, outputPiece);
      EXPECT_EQ(result.status, Status::kDone) << fattest << ", " << outputPiece;
      EXPECT_TRUE(result.out == expected) << fattest << ", " << outputPiece;
      // The bound must be close to the real cost. With the longest blocks, a
      // call for one byte reads more than 85% of the bound.
      if (fattest) {
        EXPECT_GT(result.mostTakenByACall, Inflater::MostInputFor(1) * 85 / 100) << outputPiece;
      }
    }
  }
}

// ---- Comparison with zlib ----

// Compresses `data` with zlib into a DEFLATE stream without a header. If
// `blockBytes` is not 0, zlib ends a block after every `blockBytes` bytes of
// input.
Bytes Deflate(const Bytes& data, int level, int strategy, std::size_t blockBytes = 0) {
  z_stream stream = {};
  EXPECT_EQ(deflateInit2(&stream, level, Z_DEFLATED, -15, 8, strategy), Z_OK);
  // Allow for the few bytes that each ended block adds.
  Bytes out(deflateBound(&stream, static_cast<uLong>(data.size())) + 1024 +
            (blockBytes == 0 ? 0 : ((data.size() / blockBytes) + 1) * 16));
  stream.next_out = out.data();
  stream.avail_out = static_cast<uInt>(out.size());
  // zlib's interface takes its input through a pointer that is not const.
  Bytes input = data;
  std::size_t given = 0;
  int result = Z_OK;
  while (result != Z_STREAM_END) {
    const std::size_t piece = blockBytes == 0 ? input.size() - given : std::min(blockBytes, input.size() - given);
    stream.next_in = input.data() + given;
    stream.avail_in = static_cast<uInt>(piece);
    given += piece;
    result = deflate(&stream, given == input.size() ? Z_FINISH : Z_FULL_FLUSH);
    EXPECT_TRUE(result == Z_OK || result == Z_STREAM_END) << result;
    if (result != Z_OK && result != Z_STREAM_END) {
      break;
    }
  }
  out.resize(stream.total_out);
  deflateEnd(&stream);
  return out;
}

// Fills `data` with one kind of content. Each kind tests a compressor in a
// different way.
void FillWith(std::string_view kind, std::span<std::uint8_t> data, std::mt19937& random) {
  if (kind == "noise") {
    for (std::uint8_t& byte : data) {
      byte = static_cast<std::uint8_t>(random());
    }
  } else if (kind == "zeros") {
    std::ranges::fill(data, std::uint8_t{0});
  } else if (kind == "text") {
    static constexpr std::array<std::string_view, 12> kWords = {"the ",   "reader ", "turned ",  "a ",
                                                                "page, ", "and ",    "then ",    "another; ",
                                                                "night ", "fell ",   "quietly ", "\n"};
    std::size_t at = 0;
    while (at < data.size()) {
      const std::string_view word = kWords[random() % kWords.size()];
      const std::size_t count = std::min(word.size(), data.size() - at);
      std::copy_n(word.begin(), count, data.begin() + static_cast<std::ptrdiff_t>(at));
      at += count;
    }
  } else {  // "runs": long repeats of a few bytes, at small and large distances.
    std::size_t at = 0;
    while (at < data.size()) {
      const auto byte = static_cast<std::uint8_t>(random() % 4);
      const std::size_t count = std::min<std::size_t>(1 + (random() % 700), data.size() - at);
      std::fill_n(data.begin() + static_cast<std::ptrdiff_t>(at), count, byte);
      at += count;
    }
  }
}

// Returns `size` bytes of "noise", "zeros", "text", or "runs", or of "mixed",
// which alternates randomly between them.
Bytes Sample(std::string_view kind, std::size_t size, std::uint32_t seed) {
  std::mt19937 random(seed);
  Bytes data(size);
  if (kind != "mixed") {
    FillWith(kind, data, random);
    return data;
  }
  static constexpr std::array<std::string_view, 4> kKinds = {"noise", "zeros", "text", "runs"};
  std::size_t at = 0;
  while (at < size) {
    const std::size_t count = std::min<std::size_t>(1 + (random() % 9000), size - at);
    FillWith(kKinds[random() % kKinds.size()], std::span(data).subspan(at, count), random);
    at += count;
  }
  return data;
}

TEST(Inflater, InflatesAnyStreamZlibWrites) {
  int streams = 0;
  for (const char* kind : {"noise", "zeros", "text", "runs", "mixed"}) {
    for (const std::size_t size : {0U, 1U, 2U, 257U, 4096U, 32767U, 32768U, 32769U, 70000U, 120000U}) {
      const Bytes data = Sample(kind, size, static_cast<std::uint32_t>(size + 17));
      for (const int level : {0, 1, 6, 9}) {
        for (const int strategy : {Z_DEFAULT_STRATEGY, Z_FIXED, Z_HUFFMAN_ONLY, Z_RLE}) {
          const Bytes compressed = Deflate(data, level, strategy);
          const Result result = Inflate(compressed);
          ASSERT_EQ(result.status, Status::kDone)
              << kind << ", " << size << " bytes, level " << level << ", strategy " << strategy;
          ASSERT_TRUE(result.out == data)
              << kind << ", " << size << " bytes, level " << level << ", strategy " << strategy;
          ++streams;
        }
      }
    }
  }
  EXPECT_EQ(streams, 5 * 10 * 4 * 4);
}

TEST(Inflater, InflatesStreamsOfManyBlocks) {
  // zlib ends a block every few hundred bytes, and chooses the kind of each
  // block. Repeats can reach back into earlier blocks.
  for (const char* kind : {"text", "mixed", "runs"}) {
    const Bytes data = Sample(kind, 200'000, 5);
    for (const std::size_t blockBytes : {300U, 5000U}) {
      const Bytes compressed = Deflate(data, 6, Z_DEFAULT_STRATEGY, blockBytes);
      const Result result = Inflate(compressed);
      ASSERT_EQ(result.status, Status::kDone) << kind << ", blocks of " << blockBytes;
      ASSERT_TRUE(result.out == data) << kind << ", blocks of " << blockBytes;
    }
  }
  // Use a separate block for every byte.
  const Bytes data = Sample("text", 20'000, 6);
  const Result result = Inflate(Deflate(data, 6, Z_DEFAULT_STRATEGY, 1));
  ASSERT_EQ(result.status, Status::kDone);
  ASSERT_TRUE(result.out == data);
}

TEST(Inflater, ReturnsTheSameBytesForAnyInputAndOutputPieceSizes) {
  const Bytes data = Sample("mixed", 150'000, 99);
  const Bytes compressed = Deflate(data, 6, Z_DEFAULT_STRATEGY, 20'000);
  for (const std::size_t sourcePiece : {1U, 2U, 3U, 255U, 256U, 257U, 4096U}) {
    for (const std::size_t outputPiece : {1U, 2U, 7U, 257U, 258U, 259U, 32768U, 200'000U}) {
      const Result result = Inflate(compressed, sourcePiece, outputPiece);
      ASSERT_EQ(result.status, Status::kDone) << sourcePiece << " in, " << outputPiece << " out";
      ASSERT_TRUE(result.out == data) << sourcePiece << " in, " << outputPiece << " out";
    }
  }
}

TEST(Inflater, SurvivesDamageAnywhereInAStream) {
  // Flip every bit of a stream, one at a time, and cut the stream at every
  // length. The output does not matter. The inflater must stop, and must not
  // access memory outside its own, which the sanitizers check.
  const Bytes data = Sample("text", 1'000, 3);
  for (const int strategy : {Z_DEFAULT_STRATEGY, Z_FIXED}) {
    const Bytes compressed = Deflate(data, 6, strategy, 300);
    ASSERT_LT(compressed.size(), 700u);
    int stillRight = 0;
    for (std::size_t bit = 0; bit < compressed.size() * 8; ++bit) {
      Bytes damaged = compressed;
      damaged[bit / 8] = static_cast<std::uint8_t>(damaged[bit / 8] ^ (1U << (bit % 8)));
      const Result result = Inflate(damaged, 97, 1000, 1U << 13U);
      EXPECT_TRUE(result.status != Status::kRunning || result.out.size() >= (1U << 13U)) << "bit " << bit;
      EXPECT_NE(result.status, Status::kSourceFailed) << "bit " << bit;
      stillRight += result.out == data ? 1 : 0;
    }
    // Padding bits do not affect the output, but nearly all other bits do.
    EXPECT_LT(stillRight, 64);

    for (std::size_t length = 0; length < compressed.size(); ++length) {
      const Result cut = Inflate(Bytes(compressed.begin(), compressed.begin() + static_cast<std::ptrdiff_t>(length)));
      ASSERT_NE(cut.status, Status::kDone) << length;
      ASSERT_LE(cut.out.size(), data.size()) << length;
      ASSERT_TRUE(std::equal(cut.out.begin(), cut.out.end(), data.begin())) << length;
    }
  }
}

TEST(Inflater, SurvivesInputThatWasNeverAStream) {
  // NOLINTNEXTLINE(bugprone-random-generator-seed): a fixed seed makes a failure reproducible.
  std::mt19937 random(2026);
  for (int trial = 0; trial < 3'000; ++trial) {
    Bytes noise(1 + (random() % 400));
    for (std::uint8_t& byte : noise) {
      byte = static_cast<std::uint8_t>(random());
    }
    const std::size_t sourcePiece = 1 + (random() % 64);
    const std::size_t outputPiece = 1 + (random() % 500);
    const Result result = Inflate(noise, sourcePiece, outputPiece, 1U << 14U);
    EXPECT_TRUE(result.status != Status::kRunning || result.out.size() >= (1U << 14U)) << "trial " << trial;
  }
}

TEST(Inflater, EveryStatusHasAName) {
  EXPECT_STREQ(bn::core::InflaterStatusName(Status::kRunning), "running");
  EXPECT_STREQ(bn::core::InflaterStatusName(Status::kDone), "done");
  EXPECT_STREQ(bn::core::InflaterStatusName(Status::kBadData), "bad data");
  EXPECT_STREQ(bn::core::InflaterStatusName(Status::kTruncated), "truncated");
  EXPECT_STREQ(bn::core::InflaterStatusName(Status::kSourceFailed), "source failed");
  EXPECT_STREQ(bn::core::InflaterStatusName(Status::kNoWindow), "no window");
  // PrintTo() prints the same name if a test fails.
  EXPECT_EQ(testing::PrintToString(Status::kTruncated), "truncated");
}

}  // namespace
