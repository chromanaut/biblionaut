#include "core/inflate.h"

#include <algorithm>
#include <cstring>

#include "core/endian.h"

namespace bn::core {

namespace {

constexpr unsigned kMaxCodeBits = 15;
constexpr unsigned kLiteralFastBits = 9;
constexpr unsigned kDistanceFastBits = 6;

constexpr std::size_t kLiteralSymbols = 288;  // For the fixed code. A block can define a code for at most 286.
constexpr std::size_t kMaxLiteralSymbols = 286;
constexpr std::size_t kDistanceSymbols = 30;
constexpr std::size_t kCodeLengthSymbols = 19;
constexpr int kEndOfBlock = 256;

// A length symbol (257 or higher) represents a base length, to which the extra
// bits that follow it are added.
constexpr std::array<std::uint16_t, 29> kLengthBase = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                                       31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr std::array<std::uint8_t, 29> kLengthExtraBits = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                           2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
// The order in which a block lists the lengths of the code-length code.
constexpr std::array<std::uint8_t, kCodeLengthSymbols> kCodeLengthOrder = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                                                           11, 4,  12, 3, 13, 2, 14, 1, 15};

// An entry of a table for short patterns has the length of the pattern in bits 0
// to 3, and the meaning of the symbol above them.
//
// If an index begins with no short pattern, it is the start of a longer one. Its
// entry then has the length 0 and, above it, the value that Decode() receives as
// `prefix`: the index with its bits in reverse order.
//
// This function returns an entry with its sign in bit 31.
constexpr std::uint32_t Widened(std::int16_t entry) noexcept { return static_cast<std::uint32_t>(std::int32_t{entry}); }

// Returns `count` bits of an entry, of which `from` is the lowest.
constexpr unsigned BitsOf(std::uint32_t entry, unsigned from, unsigned count) noexcept {
  return (entry >> from) & ((1U << count) - 1U);
}

// The meaning of a literal is its byte. The entry of any other symbol of that
// code is negative, so that one comparison finds the literals. A length has the
// number of its extra bits in bits 4 to 6, and its base, less the shortest
// length, in bits 7 to 14. Two numbers that are too large for extra bits stand
// for the end of the block, and for a symbol that DEFLATE does not define.
constexpr int kNotLiteral = -32768;
constexpr unsigned kShortestRepeat = 3;
constexpr unsigned kMostExtraBitsOfLength = 5;
constexpr unsigned kEndMark = 6;
constexpr unsigned kUndefinedMark = 7;

constexpr bool IsLiteral(std::uint32_t entry) noexcept { return (entry >> 31U) == 0; }

std::int16_t LiteralMeaning(unsigned symbol) noexcept {
  if (symbol < kEndOfBlock) {
    return static_cast<std::int16_t>(symbol << 4U);
  }
  unsigned extraBits = symbol == kEndOfBlock ? kEndMark : kUndefinedMark;
  unsigned base = 0;
  if (const std::size_t index = symbol - (kEndOfBlock + 1); index < kLengthBase.size()) {
    extraBits = kLengthExtraBits[index];
    base = kLengthBase[index] - kShortestRepeat;
  }
  return static_cast<std::int16_t>(kNotLiteral + static_cast<int>((base << 7U) | (extraBits << 4U)));
}

// A distance is one more than a number of up to 15 bits. Its symbol gives the
// number of extra bits, which are the lowest bits of that number, and the two
// bits above them. The entry has the former in bits 4 to 7, and the latter in
// bits 8 and 9.
std::int16_t DistanceMeaning(unsigned symbol) noexcept {
  const unsigned extraBits = symbol < 4 ? 0 : (symbol / 2) - 1;
  const unsigned highest = symbol < 4 ? symbol : 2 + (symbol % 2);
  return static_cast<std::int16_t>((highest << 8U) | (extraBits << 4U));
}

// Returns the lowest `count` bits of `value` in reverse order.
constexpr std::uint32_t Reversed(std::uint32_t value, unsigned count) noexcept {
  std::uint32_t result = 0;
  for (unsigned i = 0; i < count; ++i) {
    result = (result << 1U) | ((value >> i) & 1U);
  }
  return result;
}

// Longer copies use the C library. Most repeats in text are shorter, and for
// them the call costs more than the copy.
constexpr std::size_t kShortCopy = 16;

// Copies four bytes with one load and one store, if the processor can access
// unaligned words. std::memcpy() would be a call on the ESP32-S3, for which
// ESP-IDF disables the compiler's own version (`-fno-builtin-memcpy`).
inline void CopyFour(std::uint8_t* to, const std::uint8_t* from) noexcept {
  StoreLe32(std::span<std::uint8_t, 4>(to, 4), LoadLe32(std::span<const std::uint8_t, 4>(from, 4)));
}

// Copies `count` bytes, from 1 to kShortCopy, between ranges that do not
// overlap. It needs no loop, because the last four bytes can repeat a part of
// the four before them.
inline void CopyShort(std::uint8_t* to, const std::uint8_t* from, std::size_t count) noexcept {
  if (count >= 4) {
    CopyFour(to, from);
    if (count > 8) {
      CopyFour(to + 4, from + 4);
      CopyFour(to + count - 8, from + count - 8);
    }
    CopyFour(to + count - 4, from + count - 4);
    return;
  }
  to[0] = from[0];
  if (count > 1) {
    to[1] = from[1];
    to[count - 1] = from[count - 1];
  }
}

// Writes `count` bytes at offset `at` of the window, copied from `distance`
// bytes earlier in the output. The source can overlap the destination, and can
// wrap around the end of the window. The destination must not wrap: `at + count`
// must be at most the window's size. `count` must be at least 1, and `distance`
// from 1 to the window's size.
void Repeat(std::uint8_t* window, std::size_t at, std::size_t distance, std::size_t count) noexcept {
  if (distance == 1) {
    std::memset(window + at, window[(at - 1) % Inflater::kWindowBytes], count);
    return;
  }
  if (distance > at) {
    // The source starts near the end of the window, where it has `distance -
    // at` bytes, above the destination.
    const std::size_t first = std::min(count, distance - at);
    std::memmove(window + at, window + (at + Inflater::kWindowBytes - distance), first);
    at += first;
    count -= first;
  }
  // The rest of the source is `distance` bytes below the destination. If the two
  // overlap, those bytes repeat, and each copy doubles the number of bytes that
  // the next one can copy.
  std::uint8_t* to = window + at;
  for (; distance < count; distance *= 2) {
    std::memcpy(to, to - distance, distance);
    to += distance;
    count -= distance;
  }
  std::memcpy(to, to - distance, count);
}

}  // namespace

// inflate.h states this limit.
static_assert(sizeof(Inflater) < 3072);

// The functions that are not inline take a copy of this state and return one. If
// they changed it through a reference, the compiler would have to keep it in
// memory.
struct Inflater::Input {
  const std::uint8_t* next;  // The next byte in input_.
  const std::uint8_t* last;  // The last valid byte in input_.
  std::uint32_t bits;        // As bitBuffer_.
  unsigned count;            // As bitCount_.

  // Adds two bytes to `bits`, which must have at most 16 valid bits. Returns
  // false if input_ has fewer than two bytes left.
  bool AddTwoBytes() noexcept {
    if (next >= last) {
      return false;
    }
    bits |= (std::uint32_t{next[0]} | (std::uint32_t{next[1]} << 8U)) << count;
    next += 2;
    count += 16;
    return true;
  }

  // Returns the next `wanted` bits, and removes them.
  std::uint32_t Take(unsigned wanted) noexcept {
    const std::uint32_t value = bits & ((1U << wanted) - 1U);
    Drop(wanted);
    return value;
  }
  void Drop(unsigned used) noexcept {
    bits >>= used;
    count -= used;
  }
};

Inflater::Inflater(ByteSource& source, std::span<std::uint8_t> window) noexcept : source_(&source), window_(window) {
  literal_.symbols = literalSymbols_;
  literal_.fast = literalFast_;
  literal_.fastBits = kLiteralFastBits;
  literal_.meaning = LiteralMeaning;
  distance_.symbols = distanceSymbols_;
  distance_.fast = distanceFast_;
  distance_.fastBits = kDistanceFastBits;
  distance_.meaning = DistanceMeaning;
  codeLength_.symbols = codeLengthSymbols_;
  Reset(source);
}

void Inflater::Reset(ByteSource& source) noexcept {
  source_ = &source;
  status_ = window_.size() >= kWindowBytes ? Status::kRunning : Status::kNoWindow;
  stage_ = Stage::kBlockStart;
  lastBlock_ = false;
  fixedBuilt_ = false;
  sourceEnded_ = false;
  blockProduced_ = false;
  emptyRun_ = 0;
  bitBuffer_ = 0;
  bitCount_ = 0;
  inputPosition_ = 0;
  inputEnd_ = 0;
  windowPosition_ = 0;
  history_ = 0;
  bytesOut_ = 0;
  storedLeft_ = 0;
  matchLeft_ = 0;
  matchDistance_ = 0;
}

std::ptrdiff_t Inflater::Read(std::span<std::uint8_t> dst) noexcept {
  std::size_t done = 0;
  unsigned started = 0;  // Blocks that this call has started.
  while (done < dst.size() && status_ == Status::kRunning) {
    switch (stage_) {
      case Stage::kBlockStart:
        // This call has started enough blocks, so return the output so far. The
        // next call continues here. Without output, this call must continue,
        // because 0 would mean the end of the stream. EndBlock() limits the
        // number of blocks without output.
        if (started == kMaxBlocksPerRead && done > 0) {
          return static_cast<std::ptrdiff_t>(done);
        }
        StartBlock();
        ++started;
        break;
      case Stage::kStored:
        done += CopyStored(dst.subspan(done));
        break;
      case Stage::kCompressed:
        done += Decompress(dst.subspan(done));
        break;
    }
  }
  if (done > 0 || status_ == Status::kRunning || status_ == Status::kDone) {
    return static_cast<std::ptrdiff_t>(done);
  }
  return kError;
}

void Inflater::Fail(Status status) noexcept {
  // Keep the first failure, because a failed source also looks like a truncated
  // stream.
  if (status_ == Status::kRunning) {
    status_ = status;
  }
}

// ---- The input, a bit at a time ----

bool Inflater::Refill() noexcept {
  if (sourceEnded_) {
    return false;
  }
  const std::ptrdiff_t read = source_->Read(input_);
  if (read <= 0) {
    sourceEnded_ = true;
    if (read < 0) {
      Fail(Status::kSourceFailed);
    }
    return false;
  }
  inputPosition_ = 0;
  inputEnd_ = std::min(static_cast<std::size_t>(read), input_.size());
  return true;
}

// Fills the bit buffer to more than 24 bits, unless the input ends first.
void Inflater::Fill() noexcept {
  while (bitCount_ <= 24) {
    if (inputPosition_ == inputEnd_ && !Refill()) {
      return;
    }
    bitBuffer_ |= static_cast<std::uint32_t>(input_[inputPosition_]) << bitCount_;
    ++inputPosition_;
    bitCount_ += 8;
  }
}

void Inflater::Drop(unsigned count) noexcept {
  bitBuffer_ >>= count;
  bitCount_ -= count;
}

// Reads the next `count` bits, at most 16. Fails the stream and returns false
// if the input ends first.
bool Inflater::Bits(unsigned count, std::uint32_t& value) noexcept {
  if (bitCount_ < count) {
    Fill();
    if (bitCount_ < count) {
      Fail(Status::kTruncated);
      return false;
    }
  }
  value = bitBuffer_ & ((1U << count) - 1U);
  Drop(count);
  return true;
}

Inflater::Input Inflater::Loaded() const noexcept {
  const std::size_t last = std::max<std::size_t>(inputEnd_, 1) - 1;
  return {.next = input_.data() + inputPosition_, .last = input_.data() + last, .bits = bitBuffer_, .count = bitCount_};
}

void Inflater::Store(const Input& input) noexcept {
  inputPosition_ = static_cast<std::size_t>(input.next - input_.data());
  bitBuffer_ = input.bits;
  bitCount_ = input.count;
}

// Stores the input, fills the bit buffer, and returns the input.
Inflater::Input Inflater::Filled(const Input& input) noexcept {
  Store(input);
  Fill();
  return Loaded();
}

// ---- Prefix codes ----
//
// A code consists of the number of patterns of each length, and the symbols in
// the order of their patterns. Decode() needs no tree for this. The method is
// that of puff.c, the small reference inflater in zlib. This file adds the
// table for short patterns.

// Builds a code from the length of each symbol's pattern, which is all that a
// DEFLATE stream defines. 0 means that the symbol has no pattern.
Inflater::Built Inflater::Build(Code& code, std::span<const std::uint8_t> lengths) noexcept {
  code.counts.fill(0);
  for (const std::uint8_t length : lengths) {
    ++code.counts[length];
  }
  code.counts[0] = 0;

  // `left` is the number of patterns that are still unused after each length.
  int left = 1;
  for (unsigned length = 1; length <= kMaxCodeBits; ++length) {
    left = (left * 2) - code.counts[length];
    if (left < 0) {
      return Built::kOverSubscribed;
    }
  }

  // Sort the symbols by the length of their patterns, and then by number.
  std::array<std::uint16_t, kMaxCodeBits + 1> offsets{};
  for (unsigned length = 1; length < kMaxCodeBits; ++length) {
    offsets[length + 1] = static_cast<std::uint16_t>(offsets[length] + code.counts[length]);
  }
  code.symbolCount = 0;
  for (std::size_t symbol = 0; symbol < lengths.size(); ++symbol) {
    if (lengths[symbol] != 0) {
      code.symbols[offsets[lengths[symbol]]++] = static_cast<std::uint16_t>(symbol);
      ++code.symbolCount;
    }
  }

  // Fill the table for short patterns. The input starts with the first bit of a
  // pattern in the lowest bit, so the symbol goes into every entry whose index
  // has the reversed pattern in its lowest bits.
  std::uint32_t pattern = 0;
  std::size_t index = 0;
  for (unsigned length = 1; length <= code.fastBits; ++length) {
    for (unsigned i = 0; i < code.counts[length]; ++i, ++index, ++pattern) {
      const auto entry = static_cast<std::int16_t>(code.meaning(code.symbols[index]) + static_cast<int>(length));
      for (std::uint32_t at = Reversed(pattern, length); at < code.fast.size(); at += 1U << length) {
        code.fast[at] = entry;
      }
    }
    pattern <<= 1U;
  }
  code.fastCount = static_cast<std::uint16_t>(index);
  code.firstLong = static_cast<std::uint16_t>(pattern);
  for (std::uint32_t prefix = pattern / 2; prefix < code.fast.size(); ++prefix) {
    code.fast[Reversed(prefix, code.fastBits)] = static_cast<std::int16_t>(prefix << 4U);
  }
  return left > 0 ? Built::kIncomplete : Built::kComplete;
}

// Decodes one bit at a time, and tracks the first pattern of each length.
// ReadCodes() calls this function for the code-length code, which has no table.
int Inflater::Decode(const Code& code, unsigned prefix) noexcept {
  // Decompress() may need the extra bits of a length after the symbol.
  if (bitCount_ < kMaxCodeBits + kMostExtraBitsOfLength) {
    Fill();
  }
  auto pattern = static_cast<int>(prefix);
  int first = code.firstLong;
  int index = code.fastCount;
  std::uint32_t bits = bitBuffer_ >> code.fastBits;
  // If no symbol has a longer pattern, the input is invalid.
  for (unsigned length = code.fastBits + 1U; index < code.symbolCount; ++length) {
    if (length > bitCount_) {
      Fail(Status::kTruncated);
      return -1;
    }
    pattern = (pattern * 2) + static_cast<int>(bits & 1U);
    bits >>= 1U;
    const int count = code.counts[length];
    if (pattern - first < count) {
      Drop(length);
      return code.symbols[static_cast<std::size_t>(index) + static_cast<std::size_t>(pattern - first)];
    }
    index += count;
    first = (first + count) * 2;
  }
  Fail(Status::kBadData);
  return -1;
}

// ---- Blocks ----

void Inflater::StartBlock() noexcept {
  if (lastBlock_) {
    status_ = Status::kDone;
    return;
  }
  std::uint32_t last = 0;
  std::uint32_t kind = 0;
  if (!Bits(1, last) || !Bits(2, kind)) {
    return;
  }
  lastBlock_ = last != 0;
  blockProduced_ = false;
  switch (kind) {
    case 0:
      if (StartStored()) {
        stage_ = Stage::kStored;
      }
      break;
    case 1:
      UseFixedCodes();
      stage_ = Stage::kCompressed;
      break;
    case 2:
      if (ReadCodes()) {
        stage_ = Stage::kCompressed;
      }
      break;
    default:
      Fail(Status::kBadData);
      break;
  }
}

void Inflater::EndBlock() noexcept {
  stage_ = Stage::kBlockStart;
  if (blockProduced_) {
    emptyRun_ = 0;
  } else if (++emptyRun_ > kMaxEmptyBlocksInARow) {
    // No compressor writes so many empty blocks. Without this limit, they would
    // keep one call running until the source ends.
    Fail(Status::kBadData);
  }
}

bool Inflater::StartStored() noexcept {
  // Skip the padding up to the next byte. Then comes the length, followed by
  // the same length with every bit inverted.
  Drop(bitCount_ % 8);
  std::uint32_t length = 0;
  std::uint32_t check = 0;
  if (!Bits(16, length) || !Bits(16, check)) {
    return false;
  }
  if ((length ^ 0xFFFFU) != check) {
    Fail(Status::kBadData);
    return false;
  }
  storedLeft_ = length;
  return true;
}

void Inflater::UseFixedCodes() noexcept {
  if (fixedBuilt_) {
    return;
  }
  std::fill_n(lengths_.begin(), 144, std::uint8_t{8});
  std::fill_n(lengths_.begin() + 144, 112, std::uint8_t{9});
  std::fill_n(lengths_.begin() + 256, 24, std::uint8_t{7});
  std::fill_n(lengths_.begin() + 280, 8, std::uint8_t{8});
  (void)Build(literal_, std::span(lengths_).first(kLiteralSymbols));
  std::fill_n(lengths_.begin(), kDistanceSymbols, std::uint8_t{5});
  (void)Build(distance_, std::span(lengths_).first(kDistanceSymbols));
  fixedBuilt_ = true;
}

// Reads the codes that a block defines.
bool Inflater::ReadCodes() noexcept {
  fixedBuilt_ = false;
  std::uint32_t literalCount = 0;
  std::uint32_t distanceCount = 0;
  std::uint32_t lengthCount = 0;
  if (!Bits(5, literalCount) || !Bits(5, distanceCount) || !Bits(4, lengthCount)) {
    return false;
  }
  literalCount += 257;
  distanceCount += 1;
  lengthCount += 4;
  if (literalCount > kMaxLiteralSymbols || distanceCount > kDistanceSymbols) {
    Fail(Status::kBadData);
    return false;
  }

  // First comes the code-length code. Its symbols are code lengths and
  // instructions to repeat a length.
  std::fill_n(lengths_.begin(), kCodeLengthSymbols, std::uint8_t{0});
  for (std::size_t i = 0; i < lengthCount; ++i) {
    std::uint32_t length = 0;
    if (!Bits(3, length)) {
      return false;
    }
    lengths_[kCodeLengthOrder[i]] = static_cast<std::uint8_t>(length);
  }
  if (Build(codeLength_, std::span(lengths_).first(kCodeLengthSymbols)) != Built::kComplete) {
    Fail(Status::kBadData);
    return false;
  }

  // Then come the lengths of the literal and distance codes, in that code.
  const std::size_t total = literalCount + distanceCount;
  std::size_t index = 0;
  while (index < total) {
    const int symbol = Decode(codeLength_, 0);
    if (symbol < 0) {
      return false;
    }
    if (symbol < 16) {
      lengths_[index++] = static_cast<std::uint8_t>(symbol);
      continue;
    }
    std::uint8_t repeated = 0;
    std::uint32_t times = 0;
    if (symbol == 16) {
      // Repeat the previous length three to six times.
      if (index == 0) {
        Fail(Status::kBadData);
        return false;
      }
      repeated = lengths_[index - 1];
      if (!Bits(2, times)) {
        return false;
      }
      times += 3;
    } else if (symbol == 17) {
      if (!Bits(3, times)) {
        return false;
      }
      times += 3;
    } else {
      if (!Bits(7, times)) {
        return false;
      }
      times += 11;
    }
    if (index + times > total) {
      Fail(Status::kBadData);
      return false;
    }
    std::fill_n(lengths_.begin() + static_cast<std::ptrdiff_t>(index), times, repeated);
    index += times;
  }

  // Without a pattern for the end of the block, the block could never end.
  if (lengths_[kEndOfBlock] == 0) {
    Fail(Status::kBadData);
    return false;
  }
  // DEFLATE allows a code with unused patterns only if it has at most one
  // symbol, with a pattern of one bit. Decompress() rejects data that uses an
  // unused pattern.
  const auto usable = [](const Code& code, Built built) noexcept {
    if (built == Built::kOverSubscribed) {
      return false;
    }
    std::uint32_t longer = 0;
    for (unsigned length = 2; length <= kMaxCodeBits; ++length) {
      longer += code.counts[length];
    }
    return built == Built::kComplete || (longer == 0 && code.counts[1] <= 1);
  };
  const std::span<const std::uint8_t> all(lengths_);
  if (!usable(literal_, Build(literal_, all.first(literalCount))) ||
      !usable(distance_, Build(distance_, all.subspan(literalCount, distanceCount)))) {
    Fail(Status::kBadData);
    return false;
  }
  return true;
}

// ---- Output ----

std::size_t Inflater::CopyStored(std::span<std::uint8_t> dst) noexcept {
  std::size_t done = 0;
  const std::size_t mask = kWindowBytes - 1;
  // The bit buffer still contains the first two bytes of the block, or none.
  while (storedLeft_ > 0 && done < dst.size() && bitCount_ >= 8) {
    const auto byte = static_cast<std::uint8_t>(bitBuffer_);
    Drop(8);
    window_[windowPosition_] = byte;
    windowPosition_ = (windowPosition_ + 1) & mask;
    dst[done++] = byte;
    --storedLeft_;
  }
  // Copy the other bytes directly from the input, in pieces that are contiguous
  // in both the input buffer and the window.
  while (storedLeft_ > 0 && done < dst.size()) {
    if (inputPosition_ == inputEnd_ && !Refill()) {
      Fail(Status::kTruncated);
      break;
    }
    const std::size_t wanted = std::min<std::size_t>(storedLeft_, dst.size() - done);
    const std::size_t count = std::min(std::min(wanted, inputEnd_ - inputPosition_), kWindowBytes - windowPosition_);
    const std::uint8_t* const from = input_.data() + inputPosition_;
    std::memcpy(window_.data() + windowPosition_, from, count);
    std::memcpy(dst.data() + done, from, count);
    inputPosition_ += count;
    windowPosition_ = (windowPosition_ + count) & mask;
    done += count;
    storedLeft_ -= static_cast<std::uint32_t>(count);
  }
  history_ = static_cast<std::uint32_t>(std::min<std::size_t>(history_ + done, kWindowBytes));
  bytesOut_ += static_cast<std::uint32_t>(done);
  blockProduced_ = blockProduced_ || done > 0;
  if (storedLeft_ == 0 && status_ == Status::kRunning) {
    EndBlock();
  }
  return done;
}

// The Inflater spends most of its time in this loop, which runs once for every
// literal and every repeat of a compressed block.
//
// The loop writes the output into the window, where later repeats need it, and
// copies it to `dst` once at the end. A call stops at the end of the window, so
// that it copies one contiguous piece. Read() then calls Decompress() again.
//
// The loop keeps the state of the input in local variables. It stores the state
// in the object only at the end, and around calls that read it there. If the
// state stayed in the object, the compiler would have to load and store it for
// every symbol, because an output byte that the loop writes could change any
// member.
std::size_t Inflater::Decompress(std::span<std::uint8_t> dst) noexcept {
  constexpr std::uint32_t kLiteralFastMask = (1U << kLiteralFastBits) - 1U;
  constexpr std::uint32_t kDistanceFastMask = (1U << kDistanceFastBits) - 1U;
  // The loop adds input if fewer bits are left. They are enough for a pattern in
  // the table and the extra bits of a length.
  constexpr unsigned kEnoughBits = 16;
  static_assert(kLiteralFastBits + kMostExtraBitsOfLength <= kEnoughBits);

  std::uint8_t* const window = window_.data();
  std::uint8_t* const begin = window + windowPosition_;
  std::uint8_t* const end = begin + std::min(dst.size(), kWindowBytes - windowPosition_);
  std::uint8_t* out = begin;
  Input input = Loaded();
  bool ended = false;

  // Continue a repeat that the previous call began.
  if (matchLeft_ > 0) {
    const std::size_t count = std::min<std::size_t>(matchLeft_, static_cast<std::size_t>(end - begin));
    Repeat(window, windowPosition_, matchDistance_, count);
    out += count;
    matchLeft_ -= static_cast<std::uint32_t>(count);
  }

  while (out != end) {
    // Next comes a literal, the end of the block, or the length of a repeat.
    if (input.count < kEnoughBits && !input.AddTwoBytes()) {
      input = Filled(input);
    }
    std::uint32_t entry = Widened(literalFast_[input.bits & kLiteralFastMask]);
    unsigned patternBits = BitsOf(entry, 0, 4);
    if (patternBits > input.count) {
      Fail(Status::kTruncated);
      break;
    }
    if (patternBits == 0) {
      Store(input);
      const int symbol = Decode(literal_, BitsOf(entry, 4, kLiteralFastBits));
      input = Loaded();
      if (symbol < 0) {
        break;
      }
      entry = Widened(LiteralMeaning(static_cast<unsigned>(symbol)));
    }
    input.Drop(patternBits);  // Decode() has removed a long pattern, so this removes nothing.
    if (IsLiteral(entry)) {
      *out = static_cast<std::uint8_t>(entry >> 4U);
      ++out;
      continue;
    }
    std::size_t length = BitsOf(entry, 7, 8) + kShortestRepeat;
    if (const unsigned extraBits = BitsOf(entry, 4, 3); extraBits != 0) {
      if (extraBits == kEndMark) {
        ended = true;
        break;
      }
      if (extraBits == kUndefinedMark) {
        Fail(Status::kBadData);
        break;
      }
      if (extraBits > input.count) {
        Fail(Status::kTruncated);  // The loop had enough bits, unless the input ended.
        break;
      }
      length += input.Take(extraBits);
    }

    // The distance follows.
    if (input.count < kEnoughBits && !input.AddTwoBytes()) {
      input = Filled(input);
    }
    entry = Widened(distanceFast_[input.bits & kDistanceFastMask]);
    patternBits = BitsOf(entry, 0, 4);
    if (patternBits > input.count) {
      Fail(Status::kTruncated);
      break;
    }
    if (patternBits == 0) {
      Store(input);
      const int symbol = Decode(distance_, BitsOf(entry, 4, kDistanceFastBits));
      input = Loaded();
      if (symbol < 0) {
        break;
      }
      entry = Widened(DistanceMeaning(static_cast<unsigned>(symbol)));
    }
    input.Drop(patternBits);
    // The distance has up to 13 extra bits, which may be more than are left.
    const unsigned extraBits = BitsOf(entry, 4, 4);
    if (extraBits > input.count && !input.AddTwoBytes()) {
      input = Filled(input);
      if (extraBits > input.count) {
        Fail(Status::kTruncated);
        break;
      }
    }
    const std::size_t distance = ((entry >> 8U) << extraBits) + input.Take(extraBits) + 1;

    if (const auto room = static_cast<std::size_t>(end - out); length > room) {
      // The next call continues the repeat.
      matchLeft_ = static_cast<std::uint32_t>(length - room);
      matchDistance_ = static_cast<std::uint32_t>(distance);
      length = room;
    }
    // Find the source, and how many of its bytes lie before the end of the
    // window and do not overlap the output.
    const auto at = static_cast<std::size_t>(out - window);
    const std::uint8_t* from = nullptr;
    std::size_t clear = 0;
    if (distance <= at) {
      from = out - distance;
      clear = distance;
    } else {
      // The source starts near the end of the window. Until the output has
      // filled the window, it would start before the output.
      if (distance > history_ + static_cast<std::size_t>(out - begin)) {
        Fail(Status::kBadData);
        break;
      }
      from = out + (kWindowBytes - distance);
      clear = std::min(distance - at, kWindowBytes - distance);
    }
    if (length > clear) {
      Repeat(window, at, distance, length);
    } else if (length <= kShortCopy) {
      CopyShort(out, from, length);
    } else {
      std::memcpy(out, from, length);
    }
    out += length;
  }

  Store(input);
  const auto done = static_cast<std::size_t>(out - begin);
  if (done > 0) {
    std::memcpy(dst.data(), begin, done);
  }
  windowPosition_ = (windowPosition_ + done) & (kWindowBytes - 1);
  history_ = static_cast<std::uint32_t>(std::min<std::size_t>(history_ + done, kWindowBytes));
  bytesOut_ += static_cast<std::uint32_t>(done);
  blockProduced_ = blockProduced_ || done > 0;
  if (ended) {
    EndBlock();
  }
  return done;
}

const char* InflaterStatusName(Inflater::Status status) noexcept {
  switch (status) {
    case Inflater::Status::kRunning:
      return "running";
    case Inflater::Status::kDone:
      return "done";
    case Inflater::Status::kBadData:
      return "bad data";
    case Inflater::Status::kTruncated:
      return "truncated";
    case Inflater::Status::kSourceFailed:
      return "source failed";
    case Inflater::Status::kNoWindow:
      return "no window";
  }
  return "?";
}

}  // namespace bn::core
