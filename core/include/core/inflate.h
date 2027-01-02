#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_source.h"

namespace bn::core {

// Decompresses DEFLATE data (RFC 1951), the format of compressed entries in a
// ZIP file, and so of the files in an EPUB. docs/inflater.md explains the
// design.
//
// The Inflater reads compressed bytes from `source` as it needs them, and
// Read() returns the decompressed bytes in pieces of any size. The caller
// provides a window of kWindowBytes, which holds the most recent output.
// `source` and the window must outlast this object. The object is under 3
// KB, so do not put it on a stack.
//
// The Inflater can read up to 260 bytes past the end of the stream. If the
// caller needs those bytes, `source` must end where the stream ends.
//
// For any input, the Inflater either produces the data that the input encodes
// or stops with an error. It does not check that the data is correct, which
// needs a checksum. No input can make one call run for long: MostInputFor()
// states how much a call reads.
//
// Used by one task at a time.
class Inflater final : public ByteSource {
 public:
  // The smallest window that the Inflater accepts. DEFLATE can repeat output
  // from this far back.
  static constexpr std::size_t kWindowBytes = 32768;

  // The most consecutive blocks without output that the Inflater accepts. A
  // compressor writes an empty block to flush its output, but at most a few in
  // a row (pigz writes three, to end on a whole byte).
  static constexpr unsigned kMaxEmptyBlocksInARow = 16;
  // The most blocks that one call starts: kMaxEmptyBlocksInARow empty blocks,
  // and one that produces output.
  static constexpr unsigned kMaxBlocksPerRead = kMaxEmptyBlocksInARow + 1;

  // The most bytes that one call reads from its source if the caller requests
  // `wanted` bytes. A byte of output needs at most two bytes of input (a
  // literal with the longest code, or the shortest repeat with all of its extra
  // bits). The start of a block needs at most 286 bytes, for the longest codes
  // that a block can define, and a call starts at most kMaxBlocksPerRead
  // blocks. The Inflater also reads up to 260 bytes ahead.
  static constexpr std::size_t MostInputFor(std::size_t wanted) noexcept { return (2 * wanted) + 5632; }

  enum class Status : std::uint8_t {
    kRunning,       // The stream may contain more data.
    kDone,          // The stream ended correctly, and Read() has returned all of its data.
    kBadData,       // The input is not a valid DEFLATE stream.
    kTruncated,     // The input ended before the stream did.
    kSourceFailed,  // The source reported an error.
    kNoWindow,      // The window is smaller than kWindowBytes.
  };

  Inflater(ByteSource& source, std::span<std::uint8_t> window) noexcept;

  Inflater(const Inflater&) = delete;
  Inflater& operator=(const Inflater&) = delete;
  ~Inflater() = default;

  // Starts again with a new stream from `source`.
  void Reset(ByteSource& source) noexcept;

  // Reads the next decompressed bytes. Fills `dst` unless the stream ends or
  // the call has started kMaxBlocksPerRead blocks. Returns the number of bytes
  // read, and 0 only at the end of the stream or if `dst` is empty. If the
  // stream is invalid, Read() first returns the bytes before the error, and the
  // next call returns kError (CurrentStatus() gives the reason).
  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override;

  Status CurrentStatus() const noexcept { return status_; }

  // The number of decompressed bytes so far.
  std::uint32_t BytesOut() const noexcept { return bytesOut_; }

 private:
  // A prefix code, which assigns a pattern of bits to each symbol.
  struct Code {
    // How many symbols have a pattern of each length, from 1 to 15 bits.
    std::array<std::uint16_t, 16> counts{};
    // The symbols in the order of their patterns. The first symbolCount are
    // valid.
    std::span<std::uint16_t> symbols;
    std::uint16_t symbolCount = 0;
    // A table for short patterns, indexed by the next `fastBits` bits of input.
    // An entry contains the length of the pattern that those bits begin with,
    // and the meaning of its symbol. The code-length code has no table.
    std::span<std::int16_t> fast;
    std::uint8_t fastBits = 0;
    std::int16_t (*meaning)(unsigned symbol) noexcept = nullptr;
    // The number of symbols in the table, and the first pattern that is longer
    // than `fastBits`.
    std::uint16_t fastCount = 0;
    std::uint16_t firstLong = 0;
  };

  // The state of the input, which Decompress() keeps in local variables.
  struct Input;

  enum class Stage : std::uint8_t { kBlockStart, kStored, kCompressed };
  enum class Built : std::uint8_t { kComplete, kIncomplete, kOverSubscribed };

  // These functions read the input bit by bit.
  void Fill() noexcept;
  bool Refill() noexcept;
  void Drop(unsigned count) noexcept;
  bool Bits(unsigned count, std::uint32_t& value) noexcept;

  Input Loaded() const noexcept;
  void Store(const Input& input) noexcept;
  Input Filled(const Input& input) noexcept;

  static Built Build(Code& code, std::span<const std::uint8_t> lengths) noexcept;
  // Returns the next symbol of `code` if its table has none for the input.
  // `prefix` is the value of the pattern's first `fastBits` bits. Fails the
  // stream and returns -1 if the input contains no valid symbol.
  int Decode(const Code& code, unsigned prefix) noexcept;

  void StartBlock() noexcept;
  // Ends the current block, and fails the stream if too many blocks in a row
  // were empty.
  void EndBlock() noexcept;
  bool StartStored() noexcept;
  void UseFixedCodes() noexcept;
  bool ReadCodes() noexcept;
  std::size_t CopyStored(std::span<std::uint8_t> dst) noexcept;
  std::size_t Decompress(std::span<std::uint8_t> dst) noexcept;
  void Fail(Status status) noexcept;

  ByteSource* source_;
  std::span<std::uint8_t> window_;
  Status status_ = Status::kRunning;
  Stage stage_ = Stage::kBlockStart;
  bool lastBlock_ = false;      // Whether the current block is the last one of the stream.
  bool fixedBuilt_ = false;     // Whether literal_ and distance_ contain the fixed codes.
  bool sourceEnded_ = false;    // Whether the source has ended or failed.
  bool blockProduced_ = false;  // Whether the current block has produced output.
  unsigned emptyRun_ = 0;       // The number of consecutive blocks without output.

  std::uint32_t bitBuffer_ = 0;  // Input bits that are not used yet. The lowest bit is the next one.
  unsigned bitCount_ = 0;        // The number of valid bits in bitBuffer_.
  std::size_t inputPosition_ = 0;
  std::size_t inputEnd_ = 0;

  std::size_t windowPosition_ = 0;  // The offset of the next output byte in the window.
  std::uint32_t history_ = 0;       // The number of output bytes in the window, at most kWindowBytes.
  std::uint32_t bytesOut_ = 0;
  std::uint32_t storedLeft_ = 0;     // The number of bytes that remain in a stored block.
  std::uint32_t matchLeft_ = 0;      // The number of bytes that remain of a repeat.
  std::uint32_t matchDistance_ = 0;  // How far back the repeated bytes are.

  Code literal_;
  Code distance_;
  Code codeLength_;
  std::array<std::uint16_t, 288> literalSymbols_{};
  std::array<std::int16_t, 512> literalFast_{};
  std::array<std::uint16_t, 32> distanceSymbols_{};
  std::array<std::int16_t, 64> distanceFast_{};
  std::array<std::uint16_t, 19> codeLengthSymbols_{};
  std::array<std::uint8_t, 320> lengths_{};  // The code lengths that a block defines.
  std::array<std::uint8_t, 256> input_{};
};

// Returns the name of a status for diagnostics, such as "bad data".
const char* InflaterStatusName(Inflater::Status status) noexcept;

}  // namespace bn::core
