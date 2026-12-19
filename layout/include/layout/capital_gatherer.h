#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "epub/segment.h"
#include "layout/block_setting.h"

namespace bn::layout {

// Gathers the characters of a drop cap that a block's record declares
// (epub::kBreakDropped), from the front of the block's text as its items
// arrive. It gathers as many characters as the record states, where a
// character is a byte and the bytes after it that continue it, three more
// at the most. The capital stands under the style item that comes before its
// first character, and a style item after the first character, a picture or
// the block's end ends it early. A picture that comes before the capital's
// first character is the capital itself (TakesPicture()), and the caller ends
// the gathering there.
//
// The caller reads the block's items and calls the gatherer for each: Begin()
// for the head, Take() for text, Under() for a style item before the capital
// has Started(), and End() for a style item after that, for a picture and for
// the block's end.
//
// The pager gathers a block's capital with this class
// (layout/chapter_pager.h), and code that reads the block again to draw it
// can use one to find the same capital.
class CapitalGatherer {
 public:
  // The most bytes a capital has: three characters of four bytes each.
  static constexpr std::size_t kMostBytes = 12;

  // Begins a block whose head is `head`, and starts gathering if its record
  // states that the block begins with a drop cap.
  void Begin(const epub::SegmentBlock& head) noexcept;
  // Whether it is still reading the capital's characters.
  bool Gathering() const noexcept { return gathering_; }
  // It has read at least one byte of the capital.
  bool Started() const noexcept { return size_ != 0; }
  // Whether a picture that arrives now is the capital: the block's record
  // states a drop cap, and none of the capital's characters has arrived.
  bool TakesPicture() const noexcept { return gathering_ && size_ == 0; }
  // Consumes the capital's characters from the front of `text`, and leaves
  // `text` with what comes after them.
  void Take(std::string_view& text) noexcept;
  // Records a style item before the capital's first character: the style
  // that the capital stands under.
  void Under(const epub::RunStyle& run) noexcept { run_ = run; }
  // Ends the capital, with as much of it as there is.
  void End() noexcept { gathering_ = false; }

  // The characters gathered so far, as the capital that they are. They lie in
  // this object, and Begin() discards them.
  Capital Letters() const noexcept { return {.letters = {bytes_.data(), size_}, .run = run_}; }

 private:
  bool gathering_ = false;
  std::uint8_t wanted_ = 0;  // How many more characters to gather,
  std::uint8_t goesOn_ = 0;  // and how many more bytes the current character may have.
  std::uint8_t size_ = 0;
  std::array<char, kMostBytes> bytes_{};
  epub::RunStyle run_;
};

}  // namespace bn::layout
