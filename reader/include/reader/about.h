#pragma once

#include <cstddef>
#include <span>
#include <string_view>

#include "ui/menu.h"

// The menu's read-only About list: the version and the commit (reader/version.h),
// then credits for other projects, under two headings: those that Biblionaut
// includes, and those that we learned from. A screen with this list in its menu
// forwards each question about it (ui::MenuSource).

namespace bn::reader {

// A project whose code or tables ship in a firmware, or that taught us a method or
// a value.
struct Acknowledgement {
  // Part of the heading of its entry in THIRD_PARTY.md. A test compares the two.
  std::string_view name;
  std::string_view use;  // Its purpose here, or what we learned from it.
  // Empty for a project that we only learned from: naming a license would imply
  // that the firmware contains its code.
  std::string_view license;
  std::string_view holder;  // The copyright holder or the authors.
};

// The licensed projects in THIRD_PARTY.md that ship in a firmware, included ones
// first. The list leaves out the fonts, because the firmware cannot identify the
// fonts in its image.
std::span<const Acknowledgement> Acknowledgements() noexcept;

std::size_t AboutCount() noexcept;
ui::MenuItem AboutItemAt(std::size_t index) noexcept;
ui::MenuText AboutTextAt(std::size_t index);
ui::MenuHeading AboutHeadingAt(std::size_t index);

}  // namespace bn::reader
