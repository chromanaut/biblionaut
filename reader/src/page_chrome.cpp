#include "reader/page_chrome.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string_view>

#include "books/book_shelf.h"
#include "books/chapter_titles.h"
#include "books/page_count.h"
#include "epub/bundle.h"
#include "layout/chapter_lines.h"
#include "settings/battery_level.h"
#include "ui/glyph_panel.h"
#include "ui/menu_drawer.h"

namespace bn::reader {

namespace {

// If ChapterTitles read less of a title, the drawer could not recognize a title
// that ChapterTitles has cut, and would not end it with an ellipsis.
static_assert(ChapterTitles::kMostTitleBytes == ui::MenuDrawer::kLinePartRoom,
              "ChapterTitles must read as much of a title as the drawer of the line below the page asks for");

// A tilde, up to three digits, a percent sign, and the terminator.
using PercentText = std::array<char, 6>;

std::string_view FormatPercent(PercentText& text, std::uint8_t value, bool exact) noexcept {
  std::snprintf(text.data(), text.size(), "%s%u%%", exact ? "" : "~", unsigned{value});
  return text.data();
}

}  // namespace

std::uint16_t PageChrome::TakeRoom(std::int32_t height, std::int32_t panelHeight) noexcept {
  const std::int32_t room = on_ ? drawer_.PageChromeRoom() : 0;
  const bool fits = room > 0 && height - (2 * room) >= panelHeight / 2;
  room_ = fits ? static_cast<std::uint16_t>(room) : 0;
  return room_;
}

void PageChrome::BookOpened() noexcept {
  titles_.Forget();
  progress_.Forget();
  title_ = shelf_.Bundle().ReadString(epub::BundleString::kTitle, titleRoom_).value_or(std::string_view{});
}

void PageChrome::Begin(std::size_t chapter, const epub::BundleChapter& record, layout::ChapterPlace first) noexcept {
  if (room_ == 0) {
    return;
  }
  epub::Bundle& bundle = shelf_.Bundle();
  if (!titles_.Serves(chapter, first) && bundle.IsOpen()) {
    titles_.Begin(bundle, shelf_.File(), chapter, record, first);
    titles_.UsePlaces(storage_, shelf_);
  }
  progress_.Begin(bundle, chapter);
}

void PageChrome::Draw(const Page& page, ui::GlyphPanel& panel, std::uint16_t margin) noexcept {
  entry_ = titles_.EntryAt(page.first);
  drawn_ = {};
  drawn_.chapterLeft = page.left;
  if (room_ == 0) {
    return;
  }
  if (page.through) {
    drawn_.share = progress_.ShareAt(*page.through, &drawn_.bookLeft);
  }
  PercentText batteryText{};
  std::string_view battery;
  if (battery_ != nullptr) {
    if (const auto percent = battery_->Percent()) {
      battery = FormatPercent(batteryText, *percent, true);
    }
  }
  PercentText progressText{};
  std::string_view progress;
  if (const auto share = drawn_.share) {
    progress = FormatPercent(progressText, share->percent, share->exact);
  }
  std::array<char, 24> number{};
  drawer_.DrawPageChrome({.head = title_,
                          .page = PageCount::Write(page.number, number),
                          .chapter = titles_.TitleAt(page.first),
                          .battery = battery,
                          .progress = progress},
                         panel, margin);
}

}  // namespace bn::reader
