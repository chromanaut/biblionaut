#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

// Frames, which carry binary data on a serial line that also carries plain
// text.
//
// The firmware does not control all of that text, such as boot messages and a
// crash dump. So a receiver must find the frames among arbitrary bytes, and
// must recover after it loses bytes. A frame on the line is:
//
//   0x00  COBS( type, payload..., CRC-32 of type and payload )  0x00
//
// COBS encoding removes every zero byte from the data between the delimiters,
// so a zero always means that a frame starts or ends. Text contains no zeros.
// Bytes between two zeros that do not decode, or whose checksum is wrong, are
// therefore text or a damaged frame.

namespace bn::core {

enum class FrameType : std::uint8_t {
  kHello = 1,    // Protocol version (u8), why the device started (u8, core/start.h), then the firmware version as text.
  kTrace = 2,    // Number of dropped records (u32), then trace records.
  kText = 3,     // Time (u32 microseconds), then one line of log text without a line ending.
  kMetrics = 4,  // Time (u32 microseconds), then counters and gauges as one line of text.
  // One piece of an encoded crash report (core/crash.h): the piece's offset in
  // the report (u16), the size of the whole report (u16), then the bytes. The
  // sender sends the pieces in order, from offset 0.
  kCrash = 5,
};

// Returns the size of the largest encoded frame for a payload of `payloadSize`
// bytes.
constexpr std::size_t MaxEncodedFrameSize(std::size_t payloadSize) noexcept {
  const std::size_t raw = 1 + payloadSize + 4;  // Type, payload, checksum.
  return 1 + raw + (raw / 254) + 1 + 1;         // Delimiter, COBS data and overhead, delimiter.
}

// Builds one frame in the caller's buffer, a piece at a time.
class FrameWriter {
 public:
  FrameWriter(FrameType type, std::span<std::uint8_t> out) noexcept;

  void Put(std::uint8_t byte) noexcept;
  void Put(std::span<const std::uint8_t> bytes) noexcept;
  void PutU16(std::uint16_t value) noexcept;  // Little-endian.
  void PutU32(std::uint32_t value) noexcept;  // Little-endian.

  // Completes the frame and returns it. Returns an empty span if the buffer was
  // too small. Call it once.
  [[nodiscard]] std::span<const std::uint8_t> Finish() noexcept;

 private:
  void Emit(std::uint8_t byte) noexcept;
  void EncodeByte(std::uint8_t byte) noexcept;

  std::span<std::uint8_t> out_;
  std::size_t size_ = 0;       // Bytes written to out_.
  std::size_t codeIndex_ = 1;  // Position of the current COBS block's length byte.
  std::uint8_t code_ = 1;      // Length of the current COBS block, plus one.
  std::uint32_t crc_ = 0;
  bool overflowed_ = false;
};

struct Frame {
  FrameType type;
  std::span<const std::uint8_t> payload;  // Points into the buffer `scratch` of DecodeFrame().
};

// Decodes the bytes between two zero delimiters into `scratch`, which must be
// at least as large as `encoded`. Returns nothing if the bytes are not a frame:
// not valid COBS, too short, or with a wrong checksum.
[[nodiscard]] std::optional<Frame> DecodeFrame(std::span<const std::uint8_t> encoded,
                                               std::span<std::uint8_t> scratch) noexcept;

}  // namespace bn::core
