#pragma once

#include <cstddef>
#include <cstdlib>
#include <optional>
#include <string_view>

#include "epub/chapter_import.h"
#include "epub/memory_budget.h"

// The memory that a device gives to an import, for the desktop tools that read
// a book as the device does (docs/memory-budgets.md).

namespace bn::tools {

// Returns how many bytes of PSRAM a device that the desktop simulates has, as
// hw::HeapPsramBytes() does on that device. Returns 0 for any other name. That
// includes the PaperS3 and the Metalio E-Ink 4 Plus, which have PSRAM, but
// which the desktop does not simulate.
constexpr std::size_t HeapPsramOfDevice(std::string_view device) noexcept {
  return device == "t5" || device == "a4" || device == "a4lite" || device == "metalio4" ? 8388608 : 0;
}

// Returns the budget (epub/memory_budget.h) of the device that the BN_DEVICE
// environment variable names, so that a tool rejects the books that the device
// rejects. Returns nullopt if the variable is unset or empty. The tool then
// chooses the sizes.
inline std::optional<epub::MemoryBudget> DeviceBudget() noexcept {
  // NOLINTNEXTLINE(concurrency-mt-unsafe): read once, before any other thread exists.
  const char* device = std::getenv("BN_DEVICE");
  if (device == nullptr || *device == '\0') {
    return std::nullopt;
  }
  return epub::BudgetForPsram(HeapPsramOfDevice(device));
}

// Returns how many bytes the importer (reader::BookImporter) of the device in
// BN_DEVICE lends its package reader, in addition to the budget. Returns 0 if
// BN_DEVICE is unset or empty, because the tools then give the package reader
// enough memory for any book.
inline std::size_t DeviceLentPackageBytes() noexcept {
  return DeviceBudget().has_value() ? epub::ChapterImporter::kWorkBytes : 0;
}

}  // namespace bn::tools
