#pragma once

#include <cstdlib>
#include <optional>

#include "epub/memory_budget.h"

// For the desktop tools that read a book as a device would: the memory the
// device a tool stands for gives an import.

namespace bn::tools {

// The budget of the device the BN_DEVICE environment variable names
// (epub/memory_budget.h), so that a tool refuses what that device refuses;
// none where it names none, and then a tool gives each reader as much as
// any book wants.
inline std::optional<epub::MemoryBudget> DeviceBudget() noexcept {
  const char* device = std::getenv("BN_DEVICE");
  if (device == nullptr || *device == '\0') {
    return std::nullopt;
  }
  return epub::BudgetOfDevice(device);
}

}  // namespace bn::tools
