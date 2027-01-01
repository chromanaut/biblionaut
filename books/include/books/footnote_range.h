#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "epub/segment.h"

namespace bn::reader {

// Finds where a footnote ends, from the indexes of the chapter that the page
// finder has open (docs/footnotes.md). Call Begin(), and then Step() until it
// returns a status other than kMore. kOk means that End() is valid. Do not use
// the segment reader for other work until then.
class FootnoteRange {
 public:
  // `first` is the note's first block, and `id` its id.
  void Begin(std::uint32_t first, std::string_view id, const epub::SegmentReader& reader) noexcept;
  epub::SegmentStatus Step(epub::SegmentReader& reader) noexcept;
  // Returns whether the note may be part of an unmarked list, but the chapter
  // has no other note to confirm that. If only the start of the chapter is
  // imported, import the rest and search again.
  bool Unresolved() const noexcept { return unresolved_; }
  // Returns the block after the note's last.
  std::uint32_t End() const noexcept { return end_; }

 private:
  enum class Stage : std::uint8_t {
    kBlock,    // Begins to read the index page that has block end_.
    kIndex,    // Reads that page, and moves end_ past the blocks of the note.
    kAnchors,  // Begins to read the next page of anchors.
    kPage,     // Reads that page, and looks for the next note of a list.
  };
  Stage stage_ = Stage::kBlock;
  std::uint32_t first_ = 0;
  std::uint32_t end_ = 0;
  std::size_t page_ = 0;     // The next page of anchors.
  bool marked_ = false;      // Whether the book marks the note.
  bool named_ = false;       // Whether the note's id has a common form for notes.
  bool collection_ = false;  // Whether an earlier block has such an id too.
  bool unresolved_ = false;
};

}  // namespace bn::reader
