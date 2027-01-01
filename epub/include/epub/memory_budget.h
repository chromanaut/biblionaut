#pragma once

#include <cstddef>

// How much memory an import has for each region that a book can outgrow. A
// device with PSRAM has far more memory than one without, so each has a budget
// (docs/memory-budgets.md).

namespace bn::epub {

struct MemoryBudget {
  // For the package reader (epub/package.h). The importer also lends the
  // package reader the chapter importer's working memory
  // (ChapterImporter::kWorkBytes), which no chapter uses while the importer
  // opens a book.
  std::size_t packageBytes = 0;
  std::size_t xmlBytes = 0;    // For the XML parser (epub/xml.h).
  std::size_t rulesBytes = 0;  // For the table of a book's rules (epub/css_rules.h).
};

// For a device without PSRAM, such as the X4 and the X3. The package of nearly
// every book fits, but not the package of a book with thousands of files.
inline constexpr MemoryBudget kBudgetWithoutPsram{.packageBytes = 24576, .xmlBytes = 24576, .rulesBytes = 24576};

// For a device with PSRAM. Each region is larger than 16 KB, above which the
// heap of an ESP32 with PSRAM serves a request from PSRAM
// (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL), so the regions use no internal memory.
inline constexpr MemoryBudget kBudgetWithPsram{.packageBytes = 131072, .xmlBytes = 65536, .rulesBytes = 65536};

// The least PSRAM with which a device receives the larger budget: 2 MB, which
// is the least that an ESP32-S3 with PSRAM has. The larger budget is an eighth
// of it, which leaves room for what else the firmware keeps in PSRAM.
inline constexpr std::size_t kLeastPsramBytes = 2097152;

// Returns the budget of a device whose heap serves ordinary requests from
// `psramBytes` of PSRAM (hw::HeapPsramBytes()).
constexpr const MemoryBudget& BudgetForPsram(std::size_t psramBytes) noexcept {
  return psramBytes >= kLeastPsramBytes ? kBudgetWithPsram : kBudgetWithoutPsram;
}

}  // namespace bn::epub
