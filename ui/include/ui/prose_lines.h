#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

#include "ui/screen_text.h"

namespace bn::ui {

// Breaks a long text into lines, and stores the position of each line in its
// paragraph. A screen that shows a list of prose (MenuSource::MenuProse())
// gives the menu each line as an item. docs/menus.md explains the design.
//
// Call Add() for each paragraph, in order. A paragraph breaks at its spaces,
// and a word that is wider than a line breaks between two characters. An empty
// paragraph is one empty line. The caller must keep the text, because this
// class does not store it.
//
// The lines are on the heap. If an allocation fails, the lines so far remain,
// and Add() adds no more (Cut()).
//
// Used by one task.
class ProseLines final {
 public:
  // A line: the number of its paragraph, from 0, and the range [begin, end) of
  // its bytes in the paragraph.
  struct Line {
    std::uint16_t paragraph = 0;
    std::uint16_t begin = 0;
    std::uint16_t end = 0;
  };

  // The most bytes of a paragraph that Add() reads.
  static constexpr std::size_t kMostParagraphBytes = UINT16_MAX;

  // Removes every line, and frees the memory.
  void Clear() noexcept;

  // Adds the lines of the next paragraph, each at most `width` pixels wide in
  // `style`. The lines break at the same spaces as those of
  // ScreenText::PlaceLines().
  void Add(std::string_view paragraph, ScreenText& text, const ScreenText::Style& style, std::int32_t width) noexcept;

  std::size_t Count() const noexcept { return count_; }
  // Returns line `index`, or an empty line of paragraph 0 if there is none.
  Line At(std::size_t index) const noexcept { return index < count_ ? lines_[index] : Line{}; }
  // Returns the text of `line`. `paragraph` must be the paragraph that contains
  // it.
  static std::string_view In(std::string_view paragraph, const Line& line) noexcept;

  // The number of paragraphs added.
  std::size_t Paragraphs() const noexcept { return paragraphs_; }
  // Returns whether lines are missing, because the heap had no memory for them
  // or the text has too many paragraphs for Line::paragraph.
  bool Cut() const noexcept { return cut_; }

 private:
  // Appends a line. If the heap has no memory, sets cut_ and returns false.
  bool Push(const Line& line) noexcept;

  std::unique_ptr<Line[]> lines_;
  std::size_t count_ = 0;
  std::size_t room_ = 0;
  std::size_t paragraphs_ = 0;
  // The length in bytes of the last line that Add() filled. Add() looks for the
  // end of the next line there first.
  std::size_t guess_ = 0;
  bool cut_ = false;
};

}  // namespace bn::ui
