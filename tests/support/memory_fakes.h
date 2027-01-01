#pragma once

#include <cstdint>
#include <optional>

#include "core/memory_probe.h"

namespace bn::test {

// Reports the values that the test sets. By default it reports none, as the
// desktop port does.
class FakeMemoryProbe final : public core::MemoryProbe {
 public:
  std::optional<core::HeapStats> Heap() noexcept override {
    ++heapReads;
    return heap;
  }
  std::optional<core::HeapStats> Psram() noexcept override { return psram; }
  std::optional<std::uint32_t> StackHeadroom() noexcept override { return stackHeadroom; }

  std::optional<core::HeapStats> heap;
  std::optional<core::HeapStats> psram;
  std::optional<std::uint32_t> stackHeadroom;
  int heapReads = 0;
};

}  // namespace bn::test
