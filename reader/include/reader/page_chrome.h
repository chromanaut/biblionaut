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

// Finds and draws the chrome of a book's page: a line above the text and a line
// below it. docs/page-chrome.md lists what the lines show, and explains the
// design.
//
// Call TakeRoom() when the faces of the text change, and BookOpened() when the
// shelf opens a book. For each page, call Begin(), then Step() until it returns
// false, and then Draw().
//
// Used by one task.
class PageChrome final {
 public:
  // The shelf, the storage, and the drawer must outlast this object.
  PageChrome(BookShelf& shelf, core::Storage& storage, ui::MenuDrawer& drawer) noexcept
      : shelf_(shelf), storage_(storage), drawer_(drawer) {}

  // Turns the lines on or off. The default is on. Takes effect at the next
  // TakeRoom().
  void Show(bool on) noexcept { on_ = on; }
  // Sets the source of the battery's charge. Without one, or while the level
  // has no percentage, Draw() leaves the charge out. `level` must outlast this
  // object.
  void UseBattery(const BatteryLevel* level) noexcept { battery_ = level; }

  // Returns the height, in pixels, that the text loses to each line. `height`
  // is the height of the text without the lines. Returns 0, and pages then have
  // no lines, if the lines are off or would leave the text less than half of
  // the panel. Call it after the face setting has chosen the reader's faces.
  std::uint16_t TakeRoom(std::int32_t height, std::int32_t panelHeight) noexcept;
  // The last result of TakeRoom().
  std::uint16_t Room() const noexcept { return room_; }

  // Call this when the shelf has opened a book. Forgets the previous book, and
  // reads the title of the new one.
  void BookOpened() noexcept;
  // The first MenuDrawer::kLinePartRoom bytes of the book's title. Empty if the
  // book has no title, or the card failed to read it. Valid until BookOpened().
  std::string_view BookTitle() const noexcept { return title_; }
  // Forgets the titles of the book's parts. Call it after an import has changed
  // the bundle, or the card has failed to read the bundle's file.
  void ForgetTitles() noexcept { titles_.Forget(); }

  // Begins to find the texts for the page that begins at `first` in `chapter`,
  // whose record is `record`. Until Step() returns false or Begin() is called
  // again, the shelf's bundle must stay open, and no other code may use it.
  void Begin(std::size_t chapter, const epub::BundleChapter& record, layout::ChapterPlace first) noexcept;
  // Does one step of the work. Returns false once the work is done.
  bool Step() noexcept { return titles_.Step() || (room_ != 0 && progress_.Step()); }

  // The viewer's facts about a page. Leave out a value that the viewer lacks.
  struct Page {
    layout::ChapterPlace first;  // The start of the page.
    // The number of the chapter's characters up to the end of the page.
    std::optional<std::uint32_t> through = std::nullopt;
    // The number of the chapter's characters after the page.
    std::optional<std::uint32_t> left = std::nullopt;
    // The page's number in its section.
    std::optional<PageCount::Number> number = std::nullopt;
  };
  // Adds the lines to the page that `panel` holds, `margin` pixels from its
  // edges. Also sets DrawnEntry() and DrawnProgress(), even if pages have no
  // lines.
  void Draw(const Page& page, ui::GlyphPanel& panel, std::uint16_t margin) noexcept;

  // Describe the page of the last Draw(), which the panel may not show yet.
  // DrawnEntry() is the entry of the table of contents that titles the page.
  // DrawnProgress() has the share of the book up to the end of the page, and
  // how much of the chapter and the book comes after the page.
  std::optional<std::size_t> DrawnEntry() const noexcept { return entry_; }
  const BookProgress::Page& DrawnProgress() const noexcept { return drawn_; }

  // The titles around the page, which also determine the page's section
  // (SectionPages).
  const ChapterTitles& Titles() const noexcept { return titles_; }
  // The progress through the book. Pass it to the importer, which updates it
  // after each chapter.
  BookProgress& Progress() noexcept { return progress_; }

 private:
  BookShelf& shelf_;
  core::Storage& storage_;
  ui::MenuDrawer& drawer_;
  const BatteryLevel* battery_ = nullptr;
  bool on_ = true;
  std::uint16_t room_ = 0;
  // The storage of title_.
  std::array<std::uint8_t, ui::MenuDrawer::kLinePartRoom> titleRoom_{};
  std::string_view title_;
  ChapterTitles titles_;
  BookProgress progress_;
  std::optional<std::size_t> entry_;
  BookProgress::Page drawn_;
};

}  // namespace bn::reader
