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

// The license texts of the About list's credits (settings/about.h), as lists of
// a screen's menu. A screen with the About list in its menu gives the texts a
// range of its list numbers, and forwards to this object each question about
// those lists and about the rows of About:
//
//   - the row of a project that Biblionaut includes opens the project's list
//     (AboutItemAt(), AboutTextAt(), AboutVerb());
//   - that list is prose (ui::MenuSource::MenuProse()): its title is the
//     project's name, and its items are the lines of the license text on the
//     page that the menu is drawn on (Title(), Lines(), LineAt()).
//
// The screen tells the object which list its menu shows after each press
// (Follow()), and has it break the text into lines before it draws one
// (Prepare()). A text has no lines until then.
//
// The texts are in flash. The object keeps only where each line of the text
// shown begins and ends (ui/prose_lines.h): about 2 KB of the heap for the
// longest text on an X4, from the first drawing until the menu shows another
// list.
//
// Used by one task.
class LicensePage final {
 public:
  // The list of a credit is `first` plus the credit's place in
  // Acknowledgements(). The screen uses those numbers for nothing else.
  explicit LicensePage(std::uint16_t first) noexcept : first_(first) {}

  // Whether `list` is the license text of a credit.
  bool Has(std::uint16_t list) const noexcept {
    return list >= first_ && std::size_t{list} - first_ < Acknowledgements().size();
  }

  // The rows of About for a screen that shows the texts: settings/about.h's, but
  // the row of an included project is an item that opens its list, with the
  // mark of such an item at its right.
  ui::MenuItem AboutItemAt(const AboutDevice& device, std::size_t index) const noexcept;
  ui::MenuText AboutTextAt(const AboutDevice& device, std::size_t index) const;
  // What select does while About's mark is on the row at `mark`: "License" on a
  // row that opens a text, and nothing on any other.
  static std::string_view AboutVerb(const AboutDevice& device, std::size_t mark) noexcept;

  // The menu shows `list`, or no list, after a press that entered that list
  // or did not. Shows the text of a list of this object's that the press
  // entered, keeps the lines of the text while the menu stays on it, and frees
  // them once the menu shows anything else.
  void Follow(std::optional<std::uint16_t> list, bool entered) noexcept;

  // Breaks the text shown into the lines that `drawer` gives a list of prose
  // on the page that `panel` holds, unless it has broken it for such a page
  // already.
  void Prepare(ui::MenuDrawer& drawer, ui::GlyphPanel& panel, std::uint16_t margin,
               const ui::MenuDrawer::Frame& frame) noexcept;

  // The credit's name, how many lines its text has on the page, and each line.
  std::string_view Title() const noexcept { return text_.Title(); }
  std::size_t Lines() const noexcept { return lines_.Count(); }
  std::string LineAt(std::size_t index) const;
  // Whether the heap had no room for every line, so that the text ends early.
  bool Cut() const noexcept { return lines_.Cut(); }
  // Adds to `line` what the menu shows of the text: the project, how many lines
  // the text has, and `first`, the first of them on the page.
  void AddShown(core::LogLine& line, std::size_t first) const noexcept;

 private:
  // What the lines depend on besides the text.
  struct Page {
    std::int32_t width = 0;
    std::int32_t height = 0;
    std::uint16_t margin = 0;
    bool hints = false;
    bool title = false;
    bool tabs = false;
    bool touch = false;

    bool operator==(const Page&) const = default;
  };

  // Shows no text, and frees the lines.
  void Close() noexcept;

  std::uint16_t first_;
  AboutLicense text_;
  ui::ProseLines lines_;
  Page page_;
  bool prepared_ = false;
};

}  // namespace bn::reader
