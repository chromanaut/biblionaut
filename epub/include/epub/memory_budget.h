#pragma once

#include <cstddef>
#include <string_view>

// What an import is given of the memory a book can outgrow, for each kind
// of chip: a chip with PSRAM gives a book far more than one without, so a
// book too big for one may be imported whole on the other.

namespace bn::epub {

struct MemoryBudget {
  std::string_view name;         // The kind of chip.
  std::size_t packageBytes = 0;  // The package reader's (epub/package.h).
  std::size_t xmlBytes = 0;      // The XML parser's (epub/xml.h).
  std::size_t rulesBytes = 0;    // The table of a book's rules (epub/css_rules.h).
};

// An ESP32-C3, with no PSRAM: the X4 and the X3. The package of nearly
// every book fits; one whose manifest lists thousands of files does not.
inline constexpr MemoryBudget kC3Budget{.name = "c3", .packageBytes = 24576, .xmlBytes = 24576, .rulesBytes = 24576};

// An ESP32-S3 with 8 MB of PSRAM: the T5. Several times the C3's for each
// reader, from PSRAM, which a request of this size is given by itself.
inline constexpr MemoryBudget kS3Budget{.name = "s3", .packageBytes = 131072, .xmlBytes = 65536, .rulesBytes = 65536};

// The budget of the device of that name, as hw::DeviceFound() and the
// desktop's BN_DEVICE name it: the C3's for one not known, the least of them.
constexpr const MemoryBudget& BudgetOfDevice(std::string_view device) noexcept {
  return device == "t5" ? kS3Budget : kC3Budget;
}

}  // namespace bn::epub
