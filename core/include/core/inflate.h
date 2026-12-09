#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_source.h"

namespace bn::core {

// Decompresses DEFLATE data (RFC 1951). DEFLATE is the format of the
// entries in a ZIP file, and so of the files in an EPUB.
//
// The Inflater is a ByteSource that reads from another ByteSource. It reads
// compressed bytes from `source` as it needs them, and Read() returns the
// decompressed bytes in pieces of whatever size the caller requests, so a
// whole file never has to be in memory at once, compressed or decompressed.
// The only memory that grows with the data is the window: the last 32 KB of
// output, which later data in the stream can refer back to. The caller
// provides the window, because it is far too big for a stack. The object
// itself is under 3 KB and does not belong on a stack either.
//
// It reads ahead: by the time the stream ends, it may have read up to 260
// bytes from `source` that come after the stream. If the caller needs the
// bytes that follow the stream, give it a source that ends where the stream
// ends.
//
// It trusts nothing about its input. For any input bytes, it either
// produces the data they encode or stops with an error, and it never reads
// or writes outside its own memory.
//
// Its input also cannot make one call take long. A stream can be written so
// that every byte of output needs a block of its own, or so that block
// after block produces nothing at all. Either would keep a call that waits
// to fill its destination running for as long as the stream's author
// wanted. So a call starts at most kMaxBlocksPerRead blocks before it
// returns what it has, and the inflater rejects as bad data a stream with
// more empty blocks in a row than any compressor writes
// (kMaxEmptyBlocksInARow). These limits bound how much a call reads from
// its source: MostInputFor().
//
// Used by one task at a time.
class Inflater final : public ByteSource {
 public:
  // The window size the inflater needs: this many bytes, or more.
  static constexpr std::size_t kWindowBytes = 32768;

  // The most blocks in a row that may produce nothing. A compressor writes
  // an empty block where it was told to flush, and at most a few in a row
  // (pigz writes three, to end on a whole byte), never a run this long.
  static constexpr unsigned kMaxEmptyBlocksInARow = 16;
  // The most blocks one call starts: kMaxEmptyBlocksInARow empty blocks,
  // and the block after them that produces output.
  static constexpr unsigned kMaxBlocksPerRead = kMaxEmptyBlocksInARow + 1;

  // The most bytes one call reads from its source when the caller requests
  // `wanted` bytes, whatever the stream. A byte of output costs at most two
  // bytes of input (a literal with the longest pattern, or the shortest repeat
  // with every extra bit). The start of a block costs at most 286 bytes, for
  // the longest codes a block can carry, and a call starts at most
  // kMaxBlocksPerRead blocks. The inflater also reads 260 bytes ahead.
  static constexpr std::size_t MostInputFor(std::size_t wanted) noexcept { return (2 * wanted) + 5632; }

  enum class Status : std::uint8_t {
    kRunning,       // There is, or may be, more to come.
    kDone,          // The stream ended as it should; everything has been read.
    kBadData,       // The input is not a DEFLATE stream.
    kTruncated,     // The input ended before the stream did.
    kSourceFailed,  // The source reported an error.
    kNoWindow,      // The window it was given is too small.
  };

  Inflater(ByteSource& source, std::span<std::uint8_t> window) noexcept;

  Inflater(const Inflater&) = delete;
  Inflater& operator=(const Inflater&) = delete;
  ~Inflater() = default;

  // Starts again on another stream, read from `source`.
  void Reset(ByteSource& source) noexcept;

  // Reads the next decompressed bytes: as many as `dst` holds, or fewer if
  // the stream ends first or the call has started kMaxBlocksPerRead blocks.
  // Returns how many bytes were read, 0 only at the end of the stream (or
  // for an empty `dst`), and kError if the stream cannot be decoded any
  // further (CurrentStatus() reports why). Bytes decoded before the fault
  // are returned first, and the next call returns the error.
  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override;

  Status CurrentStatus() const noexcept { return status_; }

  // Decompressed bytes produced so far.
  std::uint32_t BytesOut() const noexcept { return bytesOut_; }

 private:
  // One prefix code: which bit pattern encodes which symbol.
  struct Code {
    // How many symbols have a code of each length, 1 to 15 bits.
    std::array<std::uint16_t, 16> counts{};
    // The symbols, in the order of their codes, and how many have one.
    std::span<std::uint16_t> symbols;
    std::uint16_t symbolCount = 0;
    // A table indexed by the next `fastBits` bits of input. Each entry
    // holds the symbol whose code those bits begin with and the length of
    // that code, or 0 if the code is longer than `fastBits`. Empty for a
    // code that has no such table. Build() fills it, and Decompress() reads
    // it.
    std::span<std::uint16_t> fast;
    std::uint8_t fastBits = 0;
  };

  enum class Stage : std::uint8_t { kBlockStart, kStored, kCompressed };
  enum class Built : std::uint8_t { kComplete, kIncomplete, kOverSubscribed };

  // The input, a bit at a time.
  void Fill() noexcept;
  bool Refill() noexcept;
  void Drop(unsigned count) noexcept;
  bool Bits(unsigned count, std::uint32_t& value) noexcept;

  static Built Build(Code& code, std::span<const std::uint8_t> lengths) noexcept;
  // Returns the next symbol of `code`, decoded a bit at a time without the
  // table, or -1 if the input does not hold one.
  int Decode(const Code& code) noexcept;

  void StartBlock() noexcept;
  // Called when the current block ends. Counts the block if it produced
  // nothing.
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
  bool lastBlock_ = false;      // The block being read is the stream's last.
  bool fixedBuilt_ = false;     // The codes now built are the fixed ones.
  bool sourceEnded_ = false;    // The source has no more data.
  bool blockProduced_ = false;  // The block being read has produced output.
  unsigned emptyRun_ = 0;       // How many blocks in a row, so far, have produced nothing.

  std::uint32_t bitBuffer_ = 0;  // Input bits not yet used, the next bit lowest.
  unsigned bitCount_ = 0;        // How many bits of bitBuffer_ are valid.
  std::size_t inputPosition_ = 0;
  std::size_t inputEnd_ = 0;

  std::size_t windowPosition_ = 0;  // Where the next byte of output goes.
  std::uint32_t history_ = 0;       // Bytes of output the window holds, up to its size.
  std::uint32_t bytesOut_ = 0;
  std::uint32_t storedLeft_ = 0;     // Bytes of a stored block still to copy.
  std::uint32_t matchLeft_ = 0;      // Bytes of a repeat still to copy,
  std::uint32_t matchDistance_ = 0;  // and how far back they are.

  Code literal_;
  Code distance_;
  Code codeLength_;
  std::array<std::uint16_t, 288> literalSymbols_{};
  std::array<std::uint16_t, 512> literalFast_{};
  std::array<std::uint16_t, 32> distanceSymbols_{};
  std::array<std::uint16_t, 64> distanceFast_{};
  std::array<std::uint16_t, 19> codeLengthSymbols_{};
  std::array<std::uint8_t, 320> lengths_{};  // Code lengths, while a block's codes are being read.
  std::array<std::uint8_t, 256> input_{};
};

// The name of an inflater's status, for diagnostics: "running", "done",
// "bad data", "truncated", "source failed", "no window".
const char* InflaterStatusName(Inflater::Status status) noexcept;

}  // namespace bn::core
