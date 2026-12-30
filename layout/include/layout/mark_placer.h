#pragma once

#include <cstdint>

namespace bn::layout {

// Computes the position of each combining mark of a letter, from the bitmaps of
// the letter and of its marks. The line placer uses it for text, and the face
// setting uses it for drop caps. docs/line-placer.md (Combining marks) explains
// the rules.
//
// Call Begin() for each letter, and then Add() for each of its marks in order.
//
// Used by one task.
class MarkPlacer {
 public:
  // The edges of a bitmap, in pixels. `left` is measured from an origin that the
  // letter and its marks share. Rows count up from the baseline to `top`.
  struct Ink {
    std::int32_t left = 0;
    std::int32_t width = 0;
    std::int32_t top = 0;
    std::int32_t height = 0;
  };
  // The metrics of the face that draws a mark.
  struct Font {
    std::int32_t xHeight = 0;  // In pixels.
    bool italic = false;
  };
  // The distance in pixels to move a mark from where its font draws it.
  struct Move {
    std::int32_t right = 0;
    std::int32_t up = 0;
  };

  // Begins a letter. For a letter without a bitmap, pass its advance as the
  // width. For a ligature, pass the number of its letters: the marks go on the
  // last one.
  void Begin(const Ink& letter, std::int32_t letters = 1) noexcept;
  // Forgets the letter. Add() moves no mark until the next Begin().
  void Clear() noexcept { hasLetter_ = false; }
  // Returns how far to move the mark `character`, and adds the mark's rows to
  // the letter, so that the next mark on the same side clears it. Returns no
  // move without a letter, or for a combining class that does not go on the
  // letter alone.
  Move Add(std::uint32_t character, const Ink& mark, const Font& font) noexcept;

 private:
  // `middle_` and `middleRow_` are twice the column and the row of the letter's
  // middle, which can be between two pixels. `top_` and `bottom_` include the
  // marks already on the letter.
  std::int32_t middle_ = 0;
  std::int32_t middleRow_ = 0;
  std::int32_t top_ = 0;
  std::int32_t bottom_ = 0;
  bool hasLetter_ = false;
};

}  // namespace bn::layout
