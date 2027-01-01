#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "epub/bundle.h"

namespace bn::reader {

// Finds a book's cover among the bundle's records of the book's pictures, a few
// records at a time. Call Begin(), and then Step() until it returns false.
class CoverSearch final {
 public:
  // The most records that a step reads.
  static constexpr std::size_t kRecordsPerStep = 32;

  struct Cover {
    std::uint16_t number = 0;  // The cover's number among the book's pictures.
    epub::BundleFile file;
  };

  void Begin() noexcept;
  // Reads at most kRecordsPerStep records of `bundle`, which must be open.
  // Returns false once it has found the cover or read every record.
  [[nodiscard]] bool Step(epub::Bundle& bundle) noexcept;
  // Returns the cover, or nothing if the book has none.
  const std::optional<Cover>& Found() const noexcept { return found_; }

 private:
  std::size_t next_ = 0;
  std::optional<Cover> found_;
};

}  // namespace bn::reader
