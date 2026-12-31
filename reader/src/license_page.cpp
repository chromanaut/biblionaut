#include "reader/license_page.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "core/log_line.h"
#include "reader/about.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/prose_lines.h"

namespace bn::reader {

ui::MenuItem LicensePage::AboutItemAt(const AboutDevice& device, std::size_t index) const noexcept {
  ui::MenuItem item = reader::AboutItemAt(device, index);
  if (const std::optional<std::size_t> credit = AboutLicenseAt(device, index)) {
    item.kind = ui::MenuItem::Kind::kList;
    item.list = static_cast<std::uint16_t>(first_ + *credit);
  }
  return item;
}

ui::MenuText LicensePage::AboutTextAt(const AboutDevice& device, std::size_t index) const {
  ui::MenuText text = reader::AboutTextAt(device, index);
  if (AboutLicenseAt(device, index)) {
    text.value = ui::MenuText::kOpens;
  }
  return text;
}

std::string_view LicensePage::AboutVerb(const AboutDevice& device, std::size_t mark) noexcept {
  return AboutLicenseAt(device, mark) ? "License" : std::string_view{};
}

void LicensePage::Follow(std::optional<std::uint16_t> list, bool entered) noexcept {
  if (!list || !Has(*list)) {
    Close();
  } else if (entered) {
    Close();
    text_ = AboutLicense(Acknowledgements()[*list - first_]);
  }
}

void LicensePage::Close() noexcept {
  text_ = {};
  lines_.Clear();
  prepared_ = false;
}

void LicensePage::Prepare(ui::MenuDrawer& drawer, ui::GlyphPanel& panel, std::uint16_t margin,
                          const ui::MenuDrawer::Frame& frame) noexcept {
  const Page page = {.width = panel.PageWidth(),
                     .height = panel.PageHeight(),
                     .margin = margin,
                     .hints = frame.hints,
                     .title = frame.title,
                     .tabs = !frame.tabs.names.empty(),
                     .touch = frame.touch};
  if (prepared_ && page == page_) {
    return;
  }
  drawer.BreakProse(
      text_.Paragraphs(), [this](std::size_t index) { return text_.ParagraphAt(index); }, panel, margin, frame, lines_);
  page_ = page;
  prepared_ = true;
}

std::string LicensePage::LineAt(std::size_t index) const {
  const ui::ProseLines::Line line = lines_.At(index);
  return std::string(ui::ProseLines::In(text_.ParagraphAt(line.paragraph), line));
}

void LicensePage::AddShown(core::LogLine& line, std::size_t first) const noexcept {
  line.Text("the license of ")
      .Text(Title())
      .Text(", ")
      .Count(Lines(), " line", " lines")
      .Text(Cut() ? ", cut short for lack of memory" : "")
      .Text(", from line ")
      .Number(first + 1);
}

}  // namespace bn::reader
