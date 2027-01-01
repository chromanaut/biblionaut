#pragma once

#include <cstdint>
#include <span>

namespace bn::core {

// A destination for bytes, such as a serial port or a file.
class ByteSink {
 public:
  // Accepts all of `bytes` or none of them, without waiting. Returns false if
  // there is no room, and the caller can then try again later. Because a write
  // is all or nothing, the bytes of one call are never interleaved with another
  // caller's.
  [[nodiscard]] virtual bool Write(std::span<const std::uint8_t> bytes) noexcept = 0;

 protected:
  ~ByteSink() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core
