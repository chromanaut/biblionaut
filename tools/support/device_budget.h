#pragma once

#include <cstddef>
#include <cstdlib>
#include <optional>
#include <string_view>

#include "epub/memory_budget.h"

// For the desktop tools that read a book as a device would: the memory the
// device a tool stands for gives an import.

namespace bn::tools {

// The PSRAM the heap of the device of that name gives an ordinary request,
// as hw::HeapPsramBytes() finds it there: the T5's 8 MB; none on the X4,
// the X3 or a device not known here.
constexpr std::size_t HeapPsramOfDevice(std::string_view device) noexcept { return device == "t5" ? 8388608 : 0; }

// The budget of the device the BN_DEVICE environment variable names
// (epub/memory_budget.h), so that a tool refuses what that device refuses;
// none where it names none, and then a tool gives each reader as much as
// any book wants.
inline std::optional<epub::MemoryBudget> DeviceBudget() noexcept {
  // NOLINTNEXTLINE(concurrency-mt-unsafe): read once, before any other thread exists.
  const char* device = std::getenv("BN_DEVICE");
  if (device == nullptr || *device == '\0') {
    return std::nullopt;
  }
  return epub::BudgetForPsram(HeapPsramOfDevice(device));
}

}  // namespace bn::tools
