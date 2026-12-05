#pragma once

#include <cstddef>

// What an import is given of the memory a book can outgrow. A device whose
// heap has PSRAM gives a book far more than one without, so a book too big
// for one may be imported whole on the other. The budget goes by the
// memory a device has, not by its name or its chip: a chip that can have
// PSRAM may be sold without it.

namespace bn::epub {

struct MemoryBudget {
  std::size_t packageBytes = 0;  // The package reader's (epub/package.h).
  std::size_t xmlBytes = 0;      // The XML parser's (epub/xml.h).
  std::size_t rulesBytes = 0;    // The table of a book's rules (epub/css_rules.h).
};

// A device without PSRAM, as an ESP32-C3 is: the X4 and the X3. The
// package of nearly every book fits; one whose manifest lists thousands of
// files does not.
inline constexpr MemoryBudget kBudgetWithoutPsram{.packageBytes = 24576, .xmlBytes = 24576, .rulesBytes = 24576};

// A device whose heap has PSRAM: several times the other for each reader.
// Each region is more than the 16 KB above which the heap of an ESP32 with
// PSRAM is set to give a request PSRAM (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL),
// so the three come out of PSRAM and leave the chip's own memory alone.
inline constexpr MemoryBudget kBudgetWithPsram{.packageBytes = 131072, .xmlBytes = 65536, .rulesBytes = 65536};

// The least PSRAM that has a device given the larger budget: 2 MB, as an
// ESP32-S3R2 has in its package, the least of the S3s that have any. The
// budget is an eighth of it, with room beside it for what else is kept
// there, such as a panel's planes.
inline constexpr std::size_t kLeastPsramBytes = 2097152;

// The budget of a device whose heap gives an ordinary request PSRAM of
// `psramBytes` (hw::HeapPsramBytes()): the larger with at least
// kLeastPsramBytes, and otherwise the least.
constexpr const MemoryBudget& BudgetForPsram(std::size_t psramBytes) noexcept {
  return psramBytes >= kLeastPsramBytes ? kBudgetWithPsram : kBudgetWithoutPsram;
}

}  // namespace bn::epub
