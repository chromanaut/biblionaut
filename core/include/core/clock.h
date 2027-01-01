#pragma once

#include <cstdint>

namespace bn::core {

// The monotonic clock, in microseconds since an arbitrary start. Each hardware
// port implements it.
class Clock {
 public:
  virtual std::uint64_t NowUs() noexcept = 0;

 protected:
  ~Clock() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core
