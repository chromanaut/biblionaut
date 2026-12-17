#pragma once

#include <cstddef>

// How much memory an import receives for each region that a book can outgrow. A
// device whose heap has PSRAM provides far more than a device without it, so a
// book that is too big for one budget may import whole under the other. The
// budget depends on the memory a device has, not on its name or its chip: a
// chip that can have PSRAM may be sold without it.

namespace bn::epub {

struct MemoryBudget {
  // The package reader's own (epub/package.h). The importer lends it the
  // chapter importer's working memory as well (ChapterImporter::kWorkBytes),
  // which no chapter uses while a book is opened.
  std::size_t packageBytes = 0;
  std::size_t xmlBytes = 0;    // The XML parser's (epub/xml.h).
  std::size_t rulesBytes = 0;  // The table of a book's rules (epub/css_rules.h).
};

// A device without PSRAM, such as the ESP32-C3 of the X4 and the X3. The
// package of nearly every book fits; the package of a book whose manifest lists
// thousands of files does not.
inline constexpr MemoryBudget kBudgetWithoutPsram{.packageBytes = 24576, .xmlBytes = 24576, .rulesBytes = 24576};

// A device whose heap has PSRAM: several times the other budget for each
// region. Each region is larger than 16 KB, the size above which the heap of an
// ESP32 with PSRAM is configured to serve a request from PSRAM
// (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL). So the heap allocates all three
// regions in PSRAM, and they use none of the chip's internal memory.
inline constexpr MemoryBudget kBudgetWithPsram{.packageBytes = 131072, .xmlBytes = 65536, .rulesBytes = 65536};

// The least PSRAM with which a device receives the larger budget: 2 MB, as in
// the package of an ESP32-S3R2, the S3 with the least PSRAM of those that have
// any. The larger budget is an eighth of that, which leaves room in PSRAM for
// what else the firmware keeps there, such as a panel's planes.
inline constexpr std::size_t kLeastPsramBytes = 2097152;

// Returns the budget of a device whose heap serves ordinary requests from
// `psramBytes` of PSRAM (hw::HeapPsramBytes()): the larger budget with at least
// kLeastPsramBytes, and the smaller one otherwise.
constexpr const MemoryBudget& BudgetForPsram(std::size_t psramBytes) noexcept {
  return psramBytes >= kLeastPsramBytes ? kBudgetWithPsram : kBudgetWithoutPsram;
}

}  // namespace bn::epub
