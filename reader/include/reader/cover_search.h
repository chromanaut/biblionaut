#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "epub/bundle.h"

namespace bn::reader {

// Finds the picture that a book's package names as its cover, among the records
// of the book's pictures in its bundle, a few records at a time.
class CoverSearch final {
 public:
  // How many records a step reads.
  static constexpr std::size_t kRecordsPerStep = 32;

  // The cover's number among the book's pictures, and its record.
  struct Cover {
    std::uint16_t number = 0;
    epub::BundleFile file;
  };

  // Begins at the first picture.
  void Begin() noexcept;
  // Reads at most kRecordsPerStep records of `bundle`, which is open. Returns
  // whether there are more to read: false once it has found the cover, and at the
  // end of the records.
  [[nodiscard]] bool Step(epub::Bundle& bundle) noexcept;
  // The cover, or nothing where the book has none.
  const std::optional<Cover>& Found() const noexcept { return found_; }

 private:
  std::size_t next_ = 0;
  std::optional<Cover> found_;
};

}  // namespace bn::reader
