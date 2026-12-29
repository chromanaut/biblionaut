#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "epub/segment.h"

namespace bn::reader {

// Finds the first block outside a note. Uses the open chapter's existing
// indexes, one reader step at a time, before the drawer borrows the reader.
class FootnoteRange {
 public:
  void Begin(std::uint32_t first, std::string_view id, const epub::SegmentReader& reader) noexcept;
  epub::SegmentStatus Step(epub::SegmentReader& reader) noexcept;
  // The rest of a partial chapter might contain the first neighboring
  // target and establish that the chapter collects unmarked notes.
  bool Unresolved() const noexcept { return unresolved_; }
  std::uint32_t End() const noexcept { return end_; }

 private:
  enum class Stage : std::uint8_t { kBlock, kIndex, kAnchors, kPage };
  Stage stage_ = Stage::kBlock;
  std::uint32_t first_ = 0;
  std::uint32_t end_ = 0;
  std::size_t page_ = 0;
  bool marked_ = false;
  bool named_ = false;
  bool collection_ = false;
  bool unresolved_ = false;
};

}  // namespace bn::reader
