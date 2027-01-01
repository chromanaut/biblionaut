#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "books/book_progress.h"
#include "books/chapter_titles.h"
#include "books/page_count.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "layout/chapter_lines.h"
#include "ui/glyph_panel.h"
#include "ui/menu_drawer.h"

namespace bn::reader {

class BatteryLevel;
class BookShelf;

// What a book's page has around its text: a line above it and a line below it.
// The line above shows the book's title and the battery's charge. The line
// below shows the page's number, the title of the part that the page is in, and
// how much of the book ends with the page. The book viewer decides when to work
// out what a page's chrome shows and when to draw it. See docs/page-chrome.md.
//
// Used by one task.
class PageChrome final {
 public:
  // The shelf, the storage and the drawer must outlast it.
  PageChrome(BookShelf& shelf, core::Storage& storage, ui::MenuDrawer& drawer) noexcept
      : shelf_(shelf), storage_(storage), drawer_(drawer) {}

  // Whether pages have the two lines, which they do without this. Call before
  // TakeRoom().
  void Show(bool on) noexcept { on_ = on; }
  // The battery's level that the line above shows: none without this, or while
  // the level has no percentage. `level` must outlast this object.
  void UseBattery(const BatteryLevel* level) noexcept { battery_ = level; }

  // Works out how much each line takes from the text of a page, which is
  // `height` high without them on a panel `panelHeight` high. Returns 0, and
  // then pages have neither line, where the two would leave the text less than
  // half the panel. The face setting must have chosen the reader's faces.
  std::uint16_t TakeRoom(std::int32_t height, std::int32_t panelHeight) noexcept;
  // What TakeRoom() returned last. While it is 0, Begin() begins nothing, and
  // Draw() draws nothing.
  std::uint16_t Room() const noexcept { return room_; }

  // The shelf has opened a book: forgets what it knew of the book before, and
  // reads the new book's title, which it leaves out if the card fails the read.
  void BookOpened() noexcept;
  // The title that it read: as many of its bytes as the drawer asks for
  // (MenuDrawer::kLinePartRoom), or none where the book has no title or the card
  // failed. The bytes stay until the shelf opens another book.
  std::string_view BookTitle() const noexcept { return title_; }
  // Forgets the titles of the book's parts: call it when an import has changed
  // the bundle, or after a failed read of the bundle's file.
  void ForgetTitles() noexcept { titles_.Forget(); }

  // Begins working out what the chrome of a page shows; then Step(). The page
  // begins at `first` in `chapter`, whose record is `record`. The shelf's bundle
  // must stay open, with nothing else in progress in it, until Step() returns
  // false or the next Begin().
  void Begin(std::size_t chapter, const epub::BundleChapter& record, layout::ChapterPlace first) noexcept;
  // Does one step of that work. Returns false once the work is over.
  bool Step() noexcept { return titles_.Step() || (room_ != 0 && progress_.Step()); }

  // What the viewer knows about a page as it draws the page's chrome.
  struct Page {
    layout::ChapterPlace first;  // Where the page begins.
    // How many of the chapter's characters come before the page's end, and how
    // many come after it, where the viewer knows.
    std::optional<std::uint32_t> through = std::nullopt;
    std::optional<std::uint32_t> left = std::nullopt;
    // The page's number in its section, once the section's pages are counted.
    std::optional<PageCount::Number> number = std::nullopt;
  };
  // Places the chrome of `page` around the text that `panel` holds, `margin` in
  // from the panel's edges. Also records DrawnEntry() and DrawnProgress(), even
  // where pages have no chrome.
  void Draw(const Page& page, ui::GlyphPanel& panel, std::uint16_t margin) noexcept;

  // Of the page that Draw() drew last, which can be one that the viewer drew
  // ahead: the entry of the contents that gives it its title, if one does, and
  // how much of the chapter and of the book comes after it.
  std::optional<std::size_t> DrawnEntry() const noexcept { return entry_; }
  const BookProgress::Page& DrawnProgress() const noexcept { return drawn_; }

  // The titles of the parts around the page, which also say which pages the
  // page's section has (SectionPages).
  const ChapterTitles& Titles() const noexcept { return titles_; }
  // What comes before the page's chapter in the book. The importer brings it up
  // to date as it imports a chapter.
  BookProgress& Progress() noexcept { return progress_; }

 private:
  BookShelf& shelf_;
  core::Storage& storage_;
  ui::MenuDrawer& drawer_;
  const BatteryLevel* battery_ = nullptr;
  bool on_ = true;
  std::uint16_t room_ = 0;
  // The book's title, and the bytes that hold it.
  std::array<std::uint8_t, ui::MenuDrawer::kLinePartRoom> titleRoom_{};
  std::string_view title_;
  ChapterTitles titles_;
  BookProgress progress_;
  std::optional<std::size_t> entry_;
  BookProgress::Page drawn_;
};

}  // namespace bn::reader
