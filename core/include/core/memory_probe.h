#pragma once

#include <cstdint>
#include <optional>

namespace bn::core {

// The state of a heap.
struct HeapStats {
  std::uint32_t freeBytes;         // The free memory in total.
  std::uint32_t largestFreeBlock;  // The largest allocation that would succeed now.
  std::uint32_t lowestFreeBytes;   // The least free memory at any time since the start.
};

// Measures how much memory is left. Each hardware port implements it. A
// function returns std::nullopt if the port cannot measure its value, as on the
// desktop.
class MemoryProbe {
 public:
  // Returns the state of the heap in the chip's internal RAM, which holds the
  // stacks, the buffers that a peripheral reads by DMA, and small allocations.
  virtual std::optional<HeapStats> Heap() noexcept = 0;

  // Returns the state of the heap in PSRAM, or std::nullopt on a device without
  // PSRAM.
  virtual std::optional<HeapStats> Psram() noexcept = 0;

  // Returns the number of bytes of the calling task's stack that the task has
  // never used.
  virtual std::optional<std::uint32_t> StackHeadroom() noexcept = 0;

 protected:
  ~MemoryProbe() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core
