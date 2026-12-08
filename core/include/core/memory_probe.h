#pragma once

#include <cstdint>
#include <optional>

namespace bn::core {

// The state of a heap.
struct HeapStats {
  std::uint32_t freeBytes;         // Free right now, in total.
  std::uint32_t largestFreeBlock;  // The biggest single allocation that would succeed right now.
  std::uint32_t lowestFreeBytes;   // The least that has ever been free since boot.
};

// How much memory the system has left. Each hardware port implements it. A
// port that cannot measure a value (the desktop) returns std::nullopt.
class MemoryProbe {
 public:
  // The heap in the chip's internal RAM. Stacks, buffers that a peripheral
  // reads by DMA, and small allocations come from it.
  virtual std::optional<HeapStats> Heap() noexcept = 0;

  // The heap in RAM outside the chip (PSRAM), on a device that has it;
  // std::nullopt on a device that does not.
  virtual std::optional<HeapStats> Psram() noexcept = 0;

  // Bytes of the calling task's stack that have never been used: how close
  // the task has come to overflowing it.
  virtual std::optional<std::uint32_t> StackHeadroom() noexcept = 0;

 protected:
  ~MemoryProbe() = default;  // Never destroyed through the interface.
};

}  // namespace bn::core
