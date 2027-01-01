#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "core/log_line.h"
#include "settings/about.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/prose_lines.h"

namespace bn::reader {

// The license texts of the projects in the About list (settings/about.h), as
// lists of a screen's menu (docs/book-menu.md, License texts).
//
// A screen with the About list gives this object a range of its list numbers,
// and forwards to it each ui::MenuSource call about those lists and about the
// rows of About:
//
//   - The row of an included project opens the project's list (AboutItemAt(),
//     AboutTextAt(), AboutVerb()).
//   - That list is prose (ui::MenuSource::MenuProse()). Its title is the name
//     of the project, and its items are the lines of the text (Title(),
//     Lines(), LineAt()).
//
// The screen calls Follow() after each press, and Prepare() before it draws a
// license text. A text has no lines before Prepare().
//
// The texts are in flash. The object allocates only the positions of the lines
// (ui/prose_lines.h), and frees them when the menu shows another list.
//
// Used by one task.
class LicensePage final {
 public:
  // The list of a credit has the number `first` plus the credit's position in
  // Acknowledgements(). The screen must not use these numbers for other lists.
  explicit LicensePage(std::uint16_t first) noexcept : first_(first) {}

  // Returns whether `list` is in the range of this object.
  bool Has(std::uint16_t list) const noexcept {
    return list >= first_ && std::size_t{list} - first_ < Acknowledgements().size();
  }

  // Return the same rows as the functions in settings/about.h, except that the
  // row of an included project opens its list, and has the mark for this at its
  // right.
  ui::MenuItem AboutItemAt(const AboutDevice& device, std::size_t index) const noexcept;
  ui::MenuText AboutTextAt(const AboutDevice& device, std::size_t index) const;
  // Returns the hint over the select button while the mark is on row `mark` of
  // About: "License" if the row opens a text, and otherwise nothing.
  static std::string_view AboutVerb(const AboutDevice& device, std::size_t mark) noexcept;

  // Call this after each press, with the list that the menu now shows, or none
  // if it is closed. `entered` is whether the press entered that list. Selects
  // the text of a list in this object's range, and frees the lines of the text
  // when the menu shows anything else.
  void Follow(std::optional<std::uint16_t> list, bool entered) noexcept;

  // Breaks the text into the lines that `drawer` can show in `frame` on a page
  // of `panel`. Does nothing if the lines are already right for that page.
  void Prepare(ui::MenuDrawer& drawer, ui::GlyphPanel& panel, std::uint16_t margin,
               const ui::MenuDrawer::Frame& frame) noexcept;

  // Return the name of the project, the number of lines in its text, and a
  // line.
  std::string_view Title() const noexcept { return text_.Title(); }
  std::size_t Lines() const noexcept { return lines_.Count(); }
  std::string LineAt(std::size_t index) const;
  // Returns whether the text ends early, because the heap had no memory for all
  // of its lines.
  bool Cut() const noexcept { return lines_.Cut(); }
  // Adds the project, the number of lines, and `first`, the first line on the
  // page, to `line`, for the log.
  void AddShown(core::LogLine& line, std::size_t first) const noexcept;

 private:
  // The values that determine the lines, apart from the text.
  struct Page {
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::uint16_t margin = 0;
    bool hints = false;
    bool title = false;
    bool tabs = false;

    bool operator==(const Page&) const = default;
  };

  // Deselects the text, and frees the lines.
  void Close() noexcept;

  std::uint16_t first_;
  AboutLicense text_;
  ui::ProseLines lines_;
  Page page_;
  bool prepared_ = false;
};

}  // namespace bn::reader
