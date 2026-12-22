#pragma once

#include <cstddef>
#include <cstdlib>
#include <optional>
#include <string_view>

#include "epub/chapter_import.h"
#include "epub/memory_budget.h"

// The memory that a device provides an import, for the desktop tools that
// read a book as the device would.

namespace bn::tools {

// The PSRAM from which the heap of the named device serves an ordinary
// request, as hw::HeapPsramBytes() returns it on that device: 8 MB on the
// T5, both A4 models and the Metalio E-Ink 4. Unknown devices get the
// smaller budget.
constexpr std::size_t HeapPsramOfDevice(std::string_view device) noexcept {
  return device == "t5" || device == "a4" || device == "a4lite" || device == "metalio4" ? 8388608 : 0;
}

// Returns the budget (epub/memory_budget.h) of the device that the
// BN_DEVICE environment variable names, so that a tool rejects what that
// device rejects. Returns none where the variable names no device; a tool
// then provides each of its readers with as much memory as any book needs.
inline std::optional<epub::MemoryBudget> DeviceBudget() noexcept {
  // NOLINTNEXTLINE(concurrency-mt-unsafe): read once, before any other thread exists.
  const char* device = std::getenv("BN_DEVICE");
  if (device == nullptr || *device == '\0') {
    return std::nullopt;
  }
  return epub::BudgetForPsram(HeapPsramOfDevice(device));
}

// The memory that the importer of that device lends its package reader beside
// the budget's (reader::BookImporter): none where BN_DEVICE names no device,
// where a tool provides enough without it.
inline std::size_t DeviceLentPackageBytes() noexcept {
  return DeviceBudget().has_value() ? epub::ChapterImporter::kWorkBytes : 0;
}

}  // namespace bn::tools
