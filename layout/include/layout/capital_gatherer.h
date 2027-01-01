#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "epub/segment.h"
#include "layout/block_setting.h"

namespace bn::layout {

// Finds the drop cap at the start of a block whose record declares one
// (epub::kBreakDropped). The capital is either a picture before the block's
// first character, or the first characters of the block. The record states the
// number of characters. The pager (layout/chapter_pager.h) and the page drawer
// both use this class, so that both find the same capital.
//
// Call Begin() with the block's head. Then, for each item of the block, while
// Gathering() is true:
//
// - For text, call Take().
// - For a style item, call Under() until the capital has Started(), and End()
//   after that, because the capital has only one style.
// - For a picture, TakesPicture() returns whether the picture is the capital.
//   Call End() in either case.
// - For the end of the block, call End().
class CapitalGatherer {
 public:
  // The most bytes of a capital: three characters of four bytes each.
  static constexpr std::size_t kMostBytes = 12;

  // Forgets the previous block, and starts gathering if the record of `head`
  // declares a drop cap.
  void Begin(const epub::SegmentBlock& head) noexcept;
  // Returns whether the capital may still get characters.
  bool Gathering() const noexcept { return gathering_; }
  // Returns whether it has at least one byte of the capital.
  bool Started() const noexcept { return size_ != 0; }
  // Returns whether a picture is the capital if it is the block's next item.
  bool TakesPicture() const noexcept { return gathering_ && size_ == 0; }
  // Moves the capital's characters from the front of `text` into this object.
  void Take(std::string_view& text) noexcept;
  // Sets the capital's style.
  void Under(const epub::RunStyle& run) noexcept { run_ = run; }
  // Ends the capital, even if it has fewer characters than the record states.
  void End() noexcept { gathering_ = false; }

  // Returns the characters so far and their style. The characters stay valid
  // until the next call of Begin(), and no longer than this object.
  Capital Letters() const noexcept { return {.letters = {bytes_.data(), size_}, .run = run_}; }

 private:
  bool gathering_ = false;
  std::uint8_t wanted_ = 0;  // How many characters have not begun yet.
  std::uint8_t goesOn_ = 0;  // How many more bytes the current character may have.
  std::uint8_t size_ = 0;
  std::array<char, kMostBytes> bytes_{};
  epub::RunStyle run_;
};

}  // namespace bn::layout
