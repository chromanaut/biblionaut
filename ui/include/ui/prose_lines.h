#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

#include "ui/screen_text.h"

namespace bn::ui {

// The lines of a text on a page: where each begins and ends in its paragraph. A
// screen that shows a long text as a list of prose (MenuSource::MenuProse())
// keeps the lines here, and gives the menu each as an item.
//
// A text is a row of paragraphs, which the screen adds in order (Add()). A
// paragraph breaks at its spaces, with as many words on a line as fit in the
// width. A word that is too wide for a line by itself breaks at a character.
// An empty paragraph is one empty line. The object keeps places, not text, so
// the screen keeps the paragraphs.
//
// Each line takes 6 bytes of the heap. If the heap cannot hold another line,
// the object keeps the lines that it has and adds no more (Cut()).
//
// Used by one task.
class ProseLines final {
 public:
  // A line: its paragraph, counted from 0 in the order added, and its bytes
  // there, from `begin` up to but not including `end`.
  struct Line {
    std::uint16_t paragraph = 0;
    std::uint16_t begin = 0;
    std::uint16_t end = 0;
  };

  // The most bytes of a paragraph that Add() reads.
  static constexpr std::size_t kMostParagraphBytes = UINT16_MAX;

  // Forgets every line, and frees their memory.
  void Clear() noexcept;

  // Adds the lines of the next paragraph, each at most `width` pixels wide in
  // `style`, broken where ScreenText::PlaceLines() breaks them. Measures at
  // most 512 bytes of the text at once, and most lines twice.
  void Add(std::string_view paragraph, ScreenText& text, const ScreenText::Style& style, std::int32_t width) noexcept;

  std::size_t Count() const noexcept { return count_; }
  // The line at `index`, or an empty line of paragraph 0 past the last.
  Line At(std::size_t index) const noexcept { return index < count_ ? lines_[index] : Line{}; }
  // The bytes of `line` in its paragraph, which the caller passes.
  static std::string_view In(std::string_view paragraph, const Line& line) noexcept;

  // How many paragraphs Add() has taken.
  std::size_t Paragraphs() const noexcept { return paragraphs_; }
  // Whether the heap could not hold every line, or the text has more paragraphs
  // than a line can name.
  bool Cut() const noexcept { return cut_; }

 private:
  // Appends a line. Returns false, and sets cut_, where no memory is left.
  bool Push(const Line& line) noexcept;

  std::unique_ptr<Line[]> lines_;
  std::size_t count_ = 0;
  std::size_t room_ = 0;
  std::size_t paragraphs_ = 0;
  // How many bytes the last line has that Add() ended for lack of room, which
  // is where it looks first for the end of the next.
  std::size_t guess_ = 0;
  bool cut_ = false;
};

}  // namespace bn::ui
