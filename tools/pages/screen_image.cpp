#include "screen_image.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "books/book_progress.h"
#include "books/library_index.h"
#include "books/listed_book.h"
#include "books/reading_stats.h"
#include "core/date_time.h"
#include "core/haptics.h"
#include "core/input.h"
#include "core/light.h"
#include "core/wall_clock.h"
#include "draw/font.h"
#include "layout/line_breaker.h"
#include "layout/paragraph_setter.h"
#include "layout/reading_choices.h"
#include "library/library_screen.h"
#include "library/library_stats.h"
#include "library/library_tabs.h"
#include "library/settings_menu.h"
#include "reader/book_menu.h"
#include "reader/text_choices.h"
#include "settings/about.h"
#include "settings/asleep_line.h"
#include "settings/device_settings.h"
#include "ui/actions.h"
#include "ui/controls.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/part_spots.h"
#include "ui/row_picture.h"
#include "ui/screen_text.h"

namespace bn::tools {

namespace {

using ui::Action;
using ui::MenuDrawer;

// The books on the card: more than a page has room for, one of them with a
// name too long for a line.
constexpr std::array<std::string_view, 8> kTitles = {
    "Alice's Adventures in Wonderland",
    "Frankenstein",
    "Great Expectations",
    "Middlemarch",
    "Moby-Dick",
    "The Life and Strange Surprizing Adventures of Robinson Crusoe, of York, Mariner",
    "The Time Machine",
    "Walden"};
constexpr std::size_t kVolumes = 6;

// An entry of the open book's table of contents, and how many levels it is
// nested.
struct Entry {
  std::string_view label;
  std::size_t depth = 0;
};
// The contents: entries nested as deep as the drawer indents and one level
// deeper, one of them with a title too long for a line.
constexpr std::array<Entry, 9> kEntries = {
    Entry{.label = "Etymology"},
    Entry{.label = "Extracts (Supplied by a Sub-Sub-Librarian)"},
    Entry{.label = "Volume I"},
    Entry{.label = "Part One", .depth = 1},
    Entry{.label = "Chapter 1. Loomings", .depth = 2},
    Entry{.label = "Chapter 2. The Carpet-Bag, and how it was packed", .depth = 2},
    Entry{.label = "A Note", .depth = 5},
    Entry{.label = "A Note on the Note", .depth = 6},
    Entry{.label = "Epilogue"}};
// The entry that the page shown is in.
constexpr std::size_t kOpenEntry = 4;

// A front light of one color at the position 40 of 100.
class SteadyLight final : public core::Light {
 public:
  std::uint16_t Level() noexcept override { return core::LightAt(40); }
  void Set(std::uint16_t thousandths) noexcept override { static_cast<void>(thousandths); }
  std::uint16_t Toggle() noexcept override { return Level(); }
  void SetToggleLevel(std::uint16_t thousandths) noexcept override { static_cast<void>(thousandths); }
  bool HasWarmth() noexcept override { return false; }
  std::uint8_t Warmth() noexcept override { return 0; }
  void SetWarmth(std::uint8_t warmth) noexcept override { static_cast<void>(warmth); }
};

// A vibration motor whose buzz is on.
class SteadyHaptics final : public core::Haptics {
 public:
  bool On() noexcept override { return true; }
  void SetOn(bool on) noexcept override { static_cast<void>(on); }
};

// The screen that the menu belongs to: the reader reads in the typeface and
// the size that the screens are drawn in, with its lines aligned as they ask,
// and has chosen nothing else.
class MenuOwner final : public reader::BookMenu::Owner {
 public:
  MenuOwner(const ScreenSource& source, const ui::GlyphPanel& panel)
      : source_(source), mostMargin_(reader::TextChoices::MostMargin(panel.PageWidth(), panel.PageHeight())) {}

  bool daily = false;
  bool MenuResetStats(reader::ReadingStats::Scope /*scope*/) noexcept override { return false; }
  reader::ReadingStats::Day MenuDay(std::size_t daysAgo) const noexcept override {
    constexpr std::array<std::uint8_t, 30> kMinutes = {37, 18, 0,  26, 13, 58, 30, 9, 0, 32, 18, 23, 61, 15, 20,
                                                       5,  0,  21, 18, 25, 37, 29, 0, 0, 8,  45, 52, 15, 30, 17};
    if (!daily || daysAgo >= kMinutes.size()) {
      return {};
    }
    return {.timeUs = kMinutes[daysAgo] * 60'000'000ULL,
            .number = static_cast<std::uint16_t>(9857 - daysAgo),
            .goalMinutes = 30};
  }
  reader::ReadingStats::Week MenuWeek() const noexcept override {
    return {.timeUs = 182 * 60'000'000ULL, .current = 2, .longest = 12, .days = 6};
  }
  void MenuChooseGoal(std::uint8_t /*minutes*/) noexcept override {}
  reader::BookMenu::Statistics MenuStatistics() const noexcept override {
    return {.totals =
                {.session = {.timeUs = 1'320'000'000, .pages = 32},
                 .book = {.timeUs = 5'520'000'000, .pages = 124, .paceTimeUs = 4'500'000'000, .paceCharacters = 75'000},
                 .lifetime = {.timeUs = 91'500'000'000, .pages = 1'320, .finished = 5}},
            .progress = {.bookLeft = 122'000,
                         .chapterLeft = 7'000,
                         .share = reader::BookProgress::Share{.percent = 43, .exact = false}}};
  }
  reader::BookMenu::Chosen MenuChosen() const noexcept override {
    return {.family = source_.setting.Family(),
            .size = source_.setting.Size(),
            .sizes = source_.setting.Steps(),
            .justification = source_.justification,
            .margin = source_.margin,
            .mostMargin = mostMargin_,
            .entries = kEntries.size(),
            .entry = kOpenEntry};
  }
  std::uint8_t MenuFamilies(draw::FaceRole kind) const noexcept override {
    return source_.setting.Catalog().Count(kind);
  }
  std::string_view MenuFamilyName(draw::FamilyId family) const noexcept override {
    return source_.setting.Catalog().Name(family);
  }
  void MenuChooseSize(std::uint16_t size) noexcept override { static_cast<void>(size); }
  void MenuChooseMargin(std::uint16_t margin) noexcept override { static_cast<void>(margin); }
  bool MenuChooseFamily(draw::FamilyId family) noexcept override { return family == source_.setting.Family(); }
  void MenuChooseJustification(layout::Justification justification) noexcept override {
    static_cast<void>(justification);
  }
  void MenuBooks() noexcept override {}
  std::string MenuEntryLabel(std::size_t index) noexcept override { return std::string(kEntries[index].label); }
  std::size_t MenuEntryDepth(std::size_t index) noexcept override { return kEntries[index].depth; }
  bool MenuChooseEntry(std::size_t index) noexcept override { return index < kEntries.size(); }

 private:
  const ScreenSource& source_;
  std::uint16_t mostMargin_;
};

// What the code that draws a screen works with.
struct Drawing {
  const ScreenSource& source;
  ImageDesk& desk;
  MenuDrawer& drawer;
  std::vector<TapArea>& taps;
  // The bytes of the screen's own pictures, which it still needs after it is drawn.
  std::vector<std::uint8_t>& own;
};

// Lists in `taps` what `does`, a function of a place on the page, returns for
// each place where it returns something, as rectangles in which the answer is
// the same. So the areas are what a finger finds, however the drawer keeps
// them.
template <typename Does>
void FindTaps(const Drawing& drawing, Does does) {
  const std::int32_t width = drawing.desk.Glyphs().PageWidth();
  const std::int32_t height = drawing.desk.Glyphs().PageHeight();
  std::vector<TapArea> open;  // The areas that reach the row above.
  for (std::int32_t y = 0; y < height; ++y) {
    std::vector<TapArea> row;
    for (std::int32_t x = 0; x < width; ++x) {
      std::string here = does(x, y);
      if (!row.empty() && row.back().right == x && row.back().does == here) {
        row.back().right = x + 1;
      } else if (!here.empty()) {
        row.push_back({.left = x, .top = y, .right = x + 1, .bottom = y + 1, .does = std::move(here)});
      }
    }
    const bool same = std::ranges::equal(row, open, [](const TapArea& one, const TapArea& other) {
      return one.left == other.left && one.right == other.right && one.does == other.does;
    });
    if (!same) {
      drawing.taps.insert(drawing.taps.end(), open.begin(), open.end());
      open = std::move(row);
    }
    for (TapArea& area : open) {
      area.bottom = y + 1;
    }
  }
  drawing.taps.insert(drawing.taps.end(), open.begin(), open.end());
}

// Lists what a tap does on the page drawn, on which `on` says what a pixel is on.
template <typename On>
void FindMenuTaps(const Drawing& drawing, const On& on) {
  if (!drawing.source.touch) {
    return;
  }
  FindTaps(drawing, [&on](std::int32_t x, std::int32_t y) -> std::string {
    const ui::MenuTap tap = on(x, y);
    switch (tap.kind) {
      case ui::MenuTap::Kind::kNothing:
        break;
      case ui::MenuTap::Kind::kItem:
        return "item " + std::to_string(tap.index);
      case ui::MenuTap::Kind::kBack:
        return "back";
      case ui::MenuTap::Kind::kEarlier:
        return "previous, item " + std::to_string(tap.index);
      case ui::MenuTap::Kind::kLater:
        return "next, item " + std::to_string(tap.index);
      case ui::MenuTap::Kind::kTab:
        return "tab " + std::to_string(tap.index);
      case ui::MenuTap::Kind::kDetail:
        return "detail, item " + std::to_string(tap.index);
    }
    return {};
  });
}

// The page of `menu`'s list that holds the mark, drawn as `frame` states.
void DrawList(const Drawing& drawing, const ui::Menu& menu, const MenuDrawer::Frame& frame) {
  const MenuDrawer::Spots spots = drawing.drawer.Draw(menu, drawing.desk.Glyphs(), drawing.source.margin, frame);
  FindMenuTaps(drawing, [&spots](std::int32_t x, std::int32_t y) { return spots.At(x, y); });
}

// How a screen beside the library is drawn, with a book open that Back returns to.
MenuDrawer::Frame TabFrame(const Drawing& drawing, reader::LibraryTab shown) {
  return {.touch = drawing.source.touch,
          .hints = drawing.source.buttonRow,
          .mark = !drawing.source.touch,
          .back = true,
          .tabs = reader::TabsOver(shown),
          .title = false};
}

// What lays out a sample of a book's text as a page has it.
class SampleSetter {
 public:
  explicit SampleSetter(layout::Hyphenator* hyphenator) : hyphenator_(hyphenator) {}
  ui::ScreenText::PageSetter Page() { return {.setter = &setter_, .hyphenator = hyphenator_}; }

 private:
  layout::Hyphenator* hyphenator_;
  std::vector<layout::LineBreaker::Node> nodes_ =
      std::vector<layout::LineBreaker::Node>(layout::LineBreaker::kUsualNodes);
  std::vector<layout::ParagraphSetter::Record> records_ =
      std::vector<layout::ParagraphSetter::Record>(layout::ParagraphSetter::kUsualRecords);
  layout::ParagraphSetter setter_{nodes_, records_};
};

class SampleClock final : public core::WallClock {
 public:
  std::expected<core::DateTime, core::WallClockStatus> Read() noexcept override {
    return core::DateTime{.year = 2028, .month = 2, .day = 29, .hour = 14, .minute = 5};
  }
  core::DateTime Earliest() noexcept override { return {.year = 2026, .month = 1, .day = 1}; }
  core::WallClockStatus Set(const core::DateTime& /*time*/) noexcept override {
    return core::WallClockStatus::kNoAnswer;
  }
};

// A serial number to show, from the addresses that RFC 7042 reserves for examples.
constexpr std::string_view kSerialNumber = "00:00:5E:00:53:01";

// The settings that a device of `source` has, with its light, its vibration motor and
// its clock.
class SampleDevice final {
 public:
  explicit SampleDevice(const Drawing& drawing) : settings(drawing.desk.Stream()) {
    if (drawing.source.light) {
      settings.UseLight(&light_);
    }
    if (drawing.source.haptics) {
      settings.UseHaptics(&haptics_);
    }
    if (drawing.source.wallClock) {
      settings.UseWallClock(&clock_);
    }
  }

 private:
  SteadyLight light_;
  SteadyHaptics haptics_;
  SampleClock clock_;

 public:
  reader::DeviceSettings settings;
};

// What the About list says of the device.
reader::AboutDevice AboutDeviceOf(const Drawing& drawing) {
  return {.name = drawing.source.deviceName, .serialNumber = kSerialNumber, .fonts = &drawing.source.fonts};
}

// Draws what the book viewer's menu shows once `open` has opened it. Where
// `drawn` has actions, the menu takes them after that drawing, and the function
// draws what it shows after them instead: a license text has lines, and so pages
// to turn, only once it is drawn.
template <typename Open>
void DrawOpened(const Drawing& drawing, bool daily, Open open, std::span<const Action> drawn = {}) {
  MenuOwner owner(drawing.source, drawing.desk.Glyphs());
  owner.daily = daily;
  SampleDevice device(drawing);
  reader::BookMenu menu(owner, device.settings, drawing.desk.Stream());
  menu.DescribeDevice(AboutDeviceOf(drawing));
  menu.UseButtonRow(drawing.source.buttonRow);
  open(menu);
  if (drawing.source.touch) {
    menu.NoteTouch();  // After the presses, which show the mark.
  }
  SampleSetter setter(drawing.source.hyphenator);
  menu.Draw(drawing.drawer, drawing.desk.Glyphs(), drawing.source.margin, setter.Page());
  if (drawn.empty()) {
    return;
  }
  for (const Action action : drawn) {
    static_cast<void>(menu.Take({.action = action}));
  }
  drawing.desk.Glyphs().Clear();
  menu.Draw(drawing.drawer, drawing.desk.Glyphs(), drawing.source.margin, setter.Page());
}

// Opens the book viewer's menu, has it take each of `actions` in turn, and
// draws what it shows then, or after `drawn` (DrawOpened()).
void DrawMenu(const Drawing& drawing, std::span<const Action> actions, bool daily = false,
              std::span<const Action> drawn = {}) {
  DrawOpened(
      drawing, daily,
      [actions](reader::BookMenu& menu) {
        menu.Open();
        for (const Action action : actions) {
          static_cast<void>(menu.Take({.action = action}));
        }
      },
      drawn);
}

// The page at the end of a book whose title takes several lines.
void DrawEnd(const Drawing& drawing) {
  DrawOpened(drawing, false, [](reader::BookMenu& menu) {
    menu.OpenEnd("The Life and Strange Surprizing Adventures of Robinson Crusoe, of York, Mariner", true);
  });
}

// The menu's top list.
void DrawTop(const Drawing& drawing) { DrawMenu(drawing, {}); }

// The contents: the first item of the top list.
void DrawContents(const Drawing& drawing) {
  constexpr std::array<Action, 1> kActions = {Action::kSelect};
  DrawMenu(drawing, kActions);
}

// Date and time, the last item on a device with a clock.
void DrawClock(const Drawing& drawing) {
  constexpr std::array<Action, 2> kActions = {Action::kPrevious, Action::kSelect};
  DrawMenu(drawing, kActions);
}

// Opens the item `before` items before Books, going back from the first item
// around the list, and then does `then`. Only Date and time comes after Books here.
std::vector<Action> OpenBeforeBooks(const Drawing& drawing, std::size_t before,
                                    std::initializer_list<Action> then = {}) {
  std::vector<Action> actions(before + (drawing.source.wallClock ? 2U : 1U), Action::kPrevious);
  actions.push_back(Action::kSelect);
  actions.insert(actions.end(), then);
  return actions;
}

// Reading statistics, two items before Books.
void DrawStatistics(const Drawing& drawing) { DrawMenu(drawing, OpenBeforeBooks(drawing, 2)); }

// Wrap to the last item to show the second page of each list.
void DrawLifetime(const Drawing& drawing) { DrawMenu(drawing, OpenBeforeBooks(drawing, 2, {Action::kPrevious})); }

void DrawStreaks(const Drawing& drawing) { DrawMenu(drawing, OpenBeforeBooks(drawing, 2, {Action::kPrevious}), true); }

void DrawReset(const Drawing& drawing) {
  DrawMenu(drawing, OpenBeforeBooks(drawing, 2, {Action::kPrevious, Action::kSelect, Action::kNext, Action::kSelect}));
}

// About, the item before Books.
void DrawAbout(const Drawing& drawing) { DrawMenu(drawing, OpenBeforeBooks(drawing, 1)); }

// The license text of ESP-IDF, the first project in the About list, which
// fills several pages: its first page, or its last if `last`. The rows about the
// firmware and the device come before the projects.
void DrawLicense(const Drawing& drawing, bool last) {
  std::vector<Action> actions = OpenBeforeBooks(drawing, 1);
  const std::size_t credits = reader::Acknowledgements().size();
  actions.insert(actions.end(), reader::AboutCount(AboutDeviceOf(drawing)) - credits, Action::kNext);
  actions.push_back(Action::kSelect);
  // The page before the first is the last.
  constexpr std::array<Action, 1> kBefore = {Action::kPrevious};
  DrawMenu(drawing, actions, false, last ? std::span<const Action>(kBefore) : std::span<const Action>());
}

// Daily reading comes just before About when the clock has a date.
void DrawDaily(const Drawing& drawing) { DrawMenu(drawing, OpenBeforeBooks(drawing, 2), true); }

void DrawHistory(const Drawing& drawing) {
  DrawMenu(drawing, OpenBeforeBooks(drawing, 2, {Action::kNext, Action::kSelect}), true);
}

// The Text page, with Size marked: Text, the second item of the top list.
void DrawText(const Drawing& drawing) {
  constexpr std::array<Action, 3> kActions = {Action::kNext, Action::kSelect, Action::kNext};
  DrawMenu(drawing, kActions);
}

// A cover `size` large, as a glyph's picture holds one: a dark title and a gray
// square on white, so that only the outline around it shows where it ends.
std::vector<std::uint8_t> PlainCover(ui::RowPictureSize size) {
  std::vector<std::uint8_t> bytes(draw::PictureBytes(size.width, size.height));
  for (std::size_t y = 0; y < size.height; ++y) {
    for (std::size_t x = 0; x < size.width; ++x) {
      const bool across = x >= size.width / 4U && x < size.width - (size.width / 4U);
      const std::size_t eighth = (y * 8) / size.height;
      const unsigned ink = !across ? 0U : eighth == 1 ? 3U : eighth >= 3 && eighth < 6 ? 2U : 0U;
      const std::size_t pixel = (y * size.width) + x;
      bytes[pixel / 4] = static_cast<std::uint8_t>(bytes[pixel / 4] | (ink << (6 - ((pixel % 4) * 2))));
    }
  }
  return bytes;
}

// The first page of the library, with a book open, and the mark on that book, or on
// the tabs if `onTabs`.
void DrawLibrary(const Drawing& drawing, bool onTabs) {
  std::vector<reader::ListedBook> books;
  for (std::size_t volume = 1; volume <= kVolumes; ++volume) {
    for (const std::string_view title : kTitles) {
      books.push_back({.name = std::to_string(volume) + ". " + std::string(title) + ".epub"});
    }
  }
  reader::LibraryList list;
  list.Set(books.size(), 0, books, true);
  // One of each kind of row, in the library's order: a share that is exact, one
  // that is an estimate, a book that has been read to its end, one whose share is
  // not known, and new ones, which have only their file's name.
  std::vector<reader::BookRow> rows(books.size());
  for (std::size_t at = 0; at < rows.size(); ++at) {
    using Share = reader::BookProgress::Share;
    constexpr std::array<std::optional<Share>, 4> kShares = {Share{.percent = 42, .exact = true},
                                                             Share{.percent = 8, .exact = false},
                                                             Share{.percent = 100, .exact = true}, std::nullopt};
    if (at < kShares.size()) {
      rows[at] = {.known = true, .title = kTitles[at % kTitles.size()], .author = "An Author", .share = kShares[at]};
    }
  }
  for (reader::BookRow& row : rows) {
    row.isNew = !row.known;
  }
  list.UseRows(0, rows);
  list.UsePart("Chapter VII. A Mad Tea-Party");
  // The first two books have their covers, the open one's not as high as its room, as
  // where a book is wider than most. The third has the frame of a cover that is still
  // to come, and the others, which have none, only the room for one.
  std::vector<std::optional<ui::RowPicture>> pictures(books.size(), ui::RowPicture{.blank = true});
  for (std::size_t at = 0; at < 2; ++at) {
    ui::RowPictureSize size =
        drawing.drawer.PictureRoom(list.MenuItemAt(0, at), drawing.desk.Glyphs(), drawing.source.margin);
    size.height = static_cast<std::uint8_t>(at == 0 ? size.height - (size.height / 8) : size.height);
    pictures[at] = ui::RowPicture{.at = static_cast<std::uint32_t>(drawing.own.size()), .size = size};
    const std::vector<std::uint8_t> cover = PlainCover(size);
    drawing.own.insert(drawing.own.end(), cover.begin(), cover.end());
  }
  pictures[2] = ui::RowPicture{};
  drawing.desk.Glyphs().UseOwnPictures(drawing.own);
  list.UsePictures(0, pictures);
  ui::Menu menu(list);
  menu.Open(0);
  MenuDrawer::Frame frame = TabFrame(drawing, reader::LibraryTab::kLibrary);
  frame.tabs.marked = onTabs;
  DrawList(drawing, menu, frame);
}

void DrawBooks(const Drawing& drawing) { DrawLibrary(drawing, false); }

// The library with the mark on its tabs.
void DrawBooksTabs(const Drawing& drawing) { DrawLibrary(drawing, true); }

// The library on a card without books.
void DrawNoBooks(const Drawing& drawing) {
  MenuDrawer::Spots spots;
  spots.parts = drawing.drawer.DrawNote(
      {.title = "No books", .text = "Copy EPUB files to the books folder on the memory card.", .action = "Look again"},
      drawing.desk.Glyphs(), drawing.source.margin, TabFrame(drawing, reader::LibraryTab::kLibrary));
  FindMenuTaps(drawing, [&spots](std::int32_t x, std::int32_t y) { return spots.At(x, y); });
}

// The tabs beside the library.
void DrawTab(const Drawing& drawing, reader::LibraryTab tab, reader::LibraryStats stats) {
  SampleDevice device(drawing);
  reader::SettingsMenu menu(device.settings, AboutDeviceOf(drawing), drawing.desk.Stream());
  menu.Open(drawing.source.touch, drawing.source.buttonRow, tab, stats);
  menu.Draw(drawing.drawer, drawing.desk.Glyphs(), drawing.source.margin);
  const MenuDrawer::Spots& spots = menu.Shown().Lists().Spots();
  FindMenuTaps(drawing, [&spots](std::int32_t x, std::int32_t y) { return spots.At(x, y); });
}

void DrawSettings(const Drawing& drawing) { DrawTab(drawing, reader::LibraryTab::kSettings, {}); }

void DrawLibraryStats(const Drawing& drawing) {
  reader::ReadingStats stats;
  if (drawing.source.wallClock) {
    stats.StartCalendar({.year = 2028, .month = 1, .day = 3}, 0);
    stats.ChooseGoal(15);
  }
  stats.OpenBook("sample.epub", {});
  for (std::uint64_t i = 0; i < 12; ++i) {
    stats.BeginPage(i * 60'000'000, 900, i == 11);
    stats.EndPage((i + 1) * 60'000'000, true);
  }
  DrawTab(drawing, reader::LibraryTab::kStats, {stats, 0, nullptr});
}

// A row of the list below.
struct ListRow {
  ui::MenuItem item;
  std::string_view label;
  std::string_view second = "";
  std::string_view value = "";
  bool opens = false;
  std::size_t indent = 0;
  bool italic = false;
};
constexpr ui::MenuItem kOneLine{};
constexpr ui::MenuItem kTwoLines{.second = true};
constexpr ui::MenuItem kFigure{.figure = true};
constexpr ui::MenuItem kInForce{.kind = ui::MenuItem::Kind::kOption, .current = true};
// Everything that a row can have: a value, and the mark of a row that opens
// something; a second line, upright and italic; room for a second line without
// one; texts too long for their room, with and without a value beside them, and
// such a value; the option in force, in bold; nesting, one level and deeper than
// the drawer indents; and a figure, whose row is lower for a finger. Together they fit on a page of each
// device that the desktop simulates.
constexpr std::array<ListRow, 7> kEveryRow = {
    ListRow{.item = kTwoLines, .label = "Two lines", .second = "The second", .value = "Value", .opens = true},
    ListRow{.item = kTwoLines,
            .label = "Two lines, and both of them too long for the row",
            .second = "The second, in italics, runs as far as the value beside it",
            .value = "42%",
            .italic = true},
    ListRow{.item = kTwoLines, .label = "Room for a second line", .value = "New"},
    ListRow{.item = kInForce, .label = "In force, too long to fit before its value", .value = "Value"},
    ListRow{.item = kOneLine, .label = "Too long to fit in a row that has no value at its right"},
    ListRow{.item = kOneLine,
            .label = "Nested once",
            .value = "A value too long for the room that the label leaves",
            .opens = true,
            .indent = 1},
    ListRow{.item = kFigure, .label = "Nested deeper", .value = "12", .indent = MenuDrawer::kMostIndent + 1}};

// A list with a title too long for its bar and the rows of kEveryRow, with
// rows that have only a label before and after them.
class EveryRow final : public ui::MenuSource {
 public:
  // `before` plain rows come first, and `after` last.
  EveryRow(std::size_t before, std::size_t after) : before_(before), after_(after) {}

  std::string MenuTitle(std::uint16_t /*list*/) const override {
    return "Every kind of row that a list of the reader can have";
  }
  std::size_t MenuCount(std::uint16_t /*list*/) const override { return before_ + kEveryRow.size() + after_; }
  ui::MenuItem MenuItemAt(std::uint16_t /*list*/, std::size_t index) const override {
    return index < before_ || index >= before_ + kEveryRow.size() ? ui::MenuItem{} : kEveryRow[index - before_].item;
  }
  ui::MenuText MenuTextAt(std::uint16_t /*list*/, std::size_t index) const override {
    if (index < before_ || index >= before_ + kEveryRow.size()) {
      return {.label = "Plain " + std::to_string(index)};
    }
    const ListRow& row = kEveryRow[index - before_];
    return {.label = std::string(row.label),
            .second = std::string(row.second),
            .value = std::string(row.value),
            .opens = row.opens,
            .indent = row.indent,
            .secondItalic = row.italic};
  }
  ui::MenuAfter MenuChoose(std::uint16_t /*list*/, std::size_t /*index*/) override { return ui::MenuAfter::kStay; }

 private:
  std::size_t before_;
  std::size_t after_;
};

// A list of `count` rows of two lines with a value, as the library's are.
class TwoLineRows final : public ui::MenuSource {
 public:
  explicit TwoLineRows(std::size_t count) : count_(count) {}

  std::string MenuTitle(std::uint16_t /*list*/) const override { return "Two lines"; }
  std::size_t MenuCount(std::uint16_t /*list*/) const override { return count_; }
  ui::MenuItem MenuItemAt(std::uint16_t /*list*/, std::size_t /*index*/) const override { return kTwoLines; }
  ui::MenuText MenuTextAt(std::uint16_t /*list*/, std::size_t index) const override {
    return {.label = "Row " + std::to_string(index), .second = "Its second line", .value = "Value"};
  }
  ui::MenuAfter MenuChoose(std::uint16_t /*list*/, std::size_t /*index*/) override { return ui::MenuAfter::kStay; }

 private:
  std::size_t count_;
};

// What a list has around its rows, with the mark on a touch screen too, as
// after a press.
MenuDrawer::Frame MarkedFrame(const Drawing& drawing) {
  return {.touch = drawing.source.touch, .hints = drawing.source.buttonRow};
}

// The room for a list's rows.
ui::MenuRoom RoomFor(const Drawing& drawing) {
  return drawing.drawer.ListRoom(drawing.desk.Glyphs(), drawing.source.margin, MarkedFrame(drawing));
}

// Draws the page of `list` that holds its item `mark`, in `frame`.
void DrawPageWith(const Drawing& drawing, ui::MenuSource& list, std::size_t mark, const MenuDrawer::Frame& frame) {
  ui::Menu menu(list);
  menu.Open(0);
  menu.MarkAt(mark);
  DrawList(drawing, menu, frame);
}

// How many plain rows fill the first page of the list EveryRow, however tall
// the panel is, so that the other rows begin its second page.
std::size_t PlainRowsOnAPage(const ui::MenuRoom& room) {
  return static_cast<std::size_t>(room.footed / room.RowHeight(kOneLine));
}

// The first page of two, with its first row marked, in a list with no screen to
// go back to.
void DrawListFirst(const Drawing& drawing) {
  EveryRow list(PlainRowsOnAPage(RoomFor(drawing)), 0);
  MenuDrawer::Frame frame = MarkedFrame(drawing);
  frame.back = false;
  DrawPageWith(drawing, list, 0, frame);
}

// The page after it, with every kind of row, and one of two lines marked, in a
// list with as many more rows as a page can have, so that a third page follows.
void DrawListMiddle(const Drawing& drawing) {
  const ui::MenuRoom room = RoomFor(drawing);
  const std::size_t before = PlainRowsOnAPage(room);
  EveryRow list(before, room.most);
  DrawPageWith(drawing, list, before + 1, MarkedFrame(drawing));
}

// How many rows of two lines fill a page that has no foot.
std::size_t RowsOnAFullPage(const ui::MenuRoom& room) {
  return static_cast<std::size_t>(room.whole / room.RowHeight(kTwoLines));
}

// A list that fills its one page, down to the panel's lower corners, with no
// mark.
void DrawListFull(const Drawing& drawing) {
  TwoLineRows list(RowsOnAFullPage(RoomFor(drawing)));
  MenuDrawer::Frame frame = MarkedFrame(drawing);
  frame.mark = false;
  DrawPageWith(drawing, list, 0, frame);
}

// The second and last page of a list with one row more than that, which so has
// a foot, with the last row marked.
void DrawListLast(const Drawing& drawing) {
  const std::size_t last = RowsOnAFullPage(RoomFor(drawing));
  TwoLineRows list(last + 1);
  DrawPageWith(drawing, list, last, MarkedFrame(drawing));
}

// The screens of a page with tabs, the last of them with a name too long for
// its tab.
constexpr std::array<std::string_view, 3> kTabs = {"Library", "Stats", "Settings and all the others"};

// A list in groups of rows, each group with a heading over its first row: a
// heading whose detail a finger acts on, and one too long to fit before a
// detail that nothing acts on. Every row but the last few has two lines.
class GroupedRows final : public ui::MenuSource {
 public:
  // The first heading is over the row `first`. With `asAbout`, the headings are
  // as About has them: white on black, and repeated on a page in the middle of a
  // group.
  GroupedRows(std::size_t first, std::size_t count, bool asAbout = false)
      : first_(first), count_(count), asAbout_(asAbout) {}

  std::string MenuTitle(std::uint16_t /*list*/) const override { return "Go on with the book that was last open"; }
  std::string MenuDetail(std::uint16_t /*list*/) const override { return "12 books"; }
  std::size_t MenuCount(std::uint16_t /*list*/) const override { return count_; }
  ui::MenuItem MenuItemAt(std::uint16_t /*list*/, std::size_t index) const override {
    return {.second = index < first_ + 2, .heading = index == first_ || index == first_ + 2};
  }
  ui::MenuText MenuTextAt(std::uint16_t /*list*/, std::size_t index) const override {
    return {.label = "Row " + std::to_string(index), .second = "Its second line", .value = "Value"};
  }
  ui::MenuHeading MenuHeadingAt(std::uint16_t /*list*/, std::size_t index) const override {
    if (index == first_) {
      return {.text = "All books", .detail = "Sort: Recent", .acts = true};
    }
    return {.text = "A heading that is too long to fit before its detail", .detail = "3 rows"};
  }
  bool MenuRepeatsHeadings(std::uint16_t /*list*/) const override { return asAbout_; }
  bool MenuInvertsHeadings(std::uint16_t /*list*/) const override { return asAbout_; }
  ui::MenuAfter MenuChoose(std::uint16_t /*list*/, std::size_t /*index*/) override { return ui::MenuAfter::kStay; }

 private:
  std::size_t first_;
  std::size_t count_;
  bool asAbout_;
};

// The second page of a list in groups, which begins in the middle of a group
// and repeats its heading, white on black, over the marked first row.
void DrawListGroup(const Drawing& drawing) {
  GroupedRows list(1, 2 * ui::PartSpots::kMostRows, true);
  ui::Menu menu(list);
  menu.Open(0);
  const MenuDrawer::Frame frame = MarkedFrame(drawing);
  const ui::MenuRoom room = drawing.drawer.ListRoom(drawing.desk.Glyphs(), drawing.source.margin, frame, true);
  DrawPageWith(drawing, list, menu.PageIn(room).after, frame);
}

// The first page of a list under tabs, the first of them shown, with a title
// bar that has a detail, one row before the first heading, and a foot.
void DrawTabsList(const Drawing& drawing) {
  GroupedRows list(1, 2 * ui::PartSpots::kMostRows);
  MenuDrawer::Frame frame = MarkedFrame(drawing);
  frame.back = false;
  frame.tabs = {.names = kTabs, .shown = 0};
  DrawPageWith(drawing, list, 0, frame);
}

// A short list under tabs, the last of them shown, with no title bar and a
// heading over the marked first row.
void DrawTabsOnly(const Drawing& drawing) {
  GroupedRows list(0, 5);
  MenuDrawer::Frame frame = MarkedFrame(drawing);
  frame.tabs = {.names = kTabs, .shown = 2};
  frame.title = false;
  DrawPageWith(drawing, list, 0, frame);
}

// Light follows Contents, Text and Sleep screen.
void DrawLight(const Drawing& drawing) {
  constexpr std::array<Action, 4> kActions = {Action::kNext, Action::kNext, Action::kNext, Action::kSelect};
  DrawMenu(drawing, kActions);
}

// What a finger that lands at `x` across and `y` down does on a page of
// `controls` that the drawer drew at `spots`: goes back, takes hold of a
// slider, or changes a control, with "nothing" for a step button of a slider
// that is already at that end.
std::string LandingOn(std::span<const ui::Control> controls, const ui::PartSpots& spots, std::int32_t x,
                      std::int32_t y) {
  std::array<ui::Control, ui::ControlPage::kMostControls> held{};
  std::ranges::copy(controls, held.begin());
  ui::ControlPage page(std::span<ui::Control>(held).first(controls.size()));
  if (page.Finger({.kind = core::InputEventKind::kTouch}, x, y, spots) == ui::ControlPage::Result::kLeft) {
    return "back";
  }
  const std::optional<std::size_t> row = spots.RowAt(y);
  if (!row || *row >= controls.size()) {
    return {};
  }
  const std::string name = "row " + std::to_string(*row);
  if (page.Held()) {
    return name + " slides";
  }
  const ui::Control& before = controls[*row];
  const ui::Control& after = held[*row];
  if (before.kind == ui::Control::Kind::kOption) {
    return name + " next choice";
  }
  return name + (after.value < before.value ? " less" : after.value > before.value ? " more" : " nothing");
}

// A page of three sliders, at their least, between and at their most, the
// second of them marked and with a second line; an option; and a sample of
// text in the room below them.
void DrawControls(const Drawing& drawing) {
  constexpr std::array<ui::Control, 4> kControls = {
      ui::Control{.value = 0, .most = 100, .step = 5}, ui::Control{.value = 3, .most = 10, .step = 1},
      ui::Control{.value = 4, .most = 4, .step = 1},
      ui::Control{.value = 1, .most = 2, .kind = ui::Control::Kind::kOption}};
  constexpr std::array<MenuDrawer::Row, 4> kRows = {
      MenuDrawer::Row{.label = "Light", .value = "0", .control = kControls[0]},
      MenuDrawer::Row{.label = "Warmth", .second = "From cool to warm", .value = "3", .control = kControls[1]},
      MenuDrawer::Row{.label = "Contrast", .value = "4", .control = kControls[2]},
      MenuDrawer::Row{.label = "Typeface", .value = "Sans", .control = kControls[3]}};
  constexpr std::string_view kSample =
      "It is a truth universally acknowledged, that a single man in possession of a good fortune, must be in want of a "
      "wife. However little known the feelings or views of such a man may be on his first entering a neighborhood, "
      "this truth is so well fixed in the minds of the surrounding families, that he is considered as the rightful "
      "property "
      "of some one or other of their daughters.";
  SampleSetter setter(drawing.source.hyphenator);
  const ui::PartSpots spots = drawing.drawer.DrawRows(
      "Controls", kRows, 1, drawing.desk.Glyphs(), drawing.source.margin,
      {.touch = drawing.source.touch, .hints = drawing.source.buttonRow}, MenuDrawer::kControlHints,
      {.text = kSample, .page = setter.Page(), .margin = drawing.source.margin});
  if (drawing.source.touch) {
    FindTaps(drawing,
             [&kControls, &spots](std::int32_t x, std::int32_t y) { return LandingOn(kControls, spots, x, y); });
  }
}

// A note whose title and whose text both take more than a line.
void DrawNote(const Drawing& drawing) {
  drawing.drawer.DrawNote("The Life and Strange Surprizing Adventures of Robinson Crusoe cannot be opened",
                          "This file is not a book the device can read. Copy the book to the card's books folder "
                          "again, and then open and close the menu.",
                          drawing.desk.Glyphs(), drawing.source.margin);
}

// The lines above and below a page, with a chapter's title too long for its
// room, on a page that has no text.
void DrawPageChrome(const Drawing& drawing) {
  drawing.desk.Glyphs().Clear();
  drawing.drawer.DrawPageChrome({.head = "Alice's Adventures in Wonderland",
                                 .page = "12/34",
                                 .chapter = "Chapter VII. A Mad Tea-Party, and who was at the table",
                                 .battery = "55%",
                                 .progress = "~37%"},
                                drawing.desk.Glyphs(), drawing.source.margin);
}

// The line at the foot of the sleep screen that shows a cover.
void DrawCaption(const Drawing& drawing) {
  static_cast<void>(drawing.drawer.DrawCaption(reader::kAsleepLine, drawing.desk.Glyphs(), drawing.source.margin));
}

// The band over a page, which leaves out the line below the page and the
// battery's charge above it, and keeps the book's title.
void DrawBand(const Drawing& drawing) {
  DrawPageChrome(drawing);
  drawing.drawer.DrawBand(reader::kAsleepLine, drawing.desk.Glyphs(), drawing.source.margin);
}

// The band over a page as the device switches off with its battery empty, which
// has more to say.
void DrawBatteryBand(const Drawing& drawing) {
  DrawPageChrome(drawing);
  drawing.drawer.DrawBand(reader::kBatteryEmptyLine, drawing.desk.Glyphs(), drawing.source.margin);
}

void DrawLicenseFirst(const Drawing& drawing) { DrawLicense(drawing, false); }
void DrawLicenseLast(const Drawing& drawing) { DrawLicense(drawing, true); }

struct Screen {
  std::string_view name;
  void (*draw)(const Drawing& drawing);
  bool needsLight = false;
  bool needsClock = false;
};

// The compiler counts the screens.
constexpr std::array kScreens = {Screen{.name = "menu", .draw = DrawTop},
                                 Screen{.name = "menu-contents", .draw = DrawContents},
                                 Screen{.name = "menu-text", .draw = DrawText},
                                 Screen{.name = "menu-clock", .draw = DrawClock, .needsClock = true},
                                 Screen{.name = "menu-statistics", .draw = DrawStatistics},
                                 Screen{.name = "menu-daily", .draw = DrawDaily},
                                 Screen{.name = "menu-history", .draw = DrawHistory},
                                 Screen{.name = "menu-lifetime", .draw = DrawLifetime},
                                 Screen{.name = "menu-streaks", .draw = DrawStreaks},
                                 Screen{.name = "menu-reset", .draw = DrawReset},
                                 Screen{.name = "menu-about", .draw = DrawAbout},
                                 Screen{.name = "menu-end", .draw = DrawEnd},
                                 Screen{.name = "menu-license", .draw = DrawLicenseFirst},
                                 Screen{.name = "menu-license-last", .draw = DrawLicenseLast},
                                 Screen{.name = "menu-books", .draw = DrawBooks},
                                 Screen{.name = "menu-books-tabs", .draw = DrawBooksTabs},
                                 Screen{.name = "menu-no-books", .draw = DrawNoBooks},
                                 Screen{.name = "menu-settings", .draw = DrawSettings},
                                 Screen{.name = "menu-library-stats", .draw = DrawLibraryStats},
                                 Screen{.name = "menu-light", .draw = DrawLight, .needsLight = true},
                                 Screen{.name = "list-first", .draw = DrawListFirst},
                                 Screen{.name = "list-middle", .draw = DrawListMiddle},
                                 Screen{.name = "list-full", .draw = DrawListFull},
                                 Screen{.name = "list-last", .draw = DrawListLast},
                                 Screen{.name = "list-group", .draw = DrawListGroup},
                                 Screen{.name = "tabs-list", .draw = DrawTabsList},
                                 Screen{.name = "tabs-only", .draw = DrawTabsOnly},
                                 Screen{.name = "controls", .draw = DrawControls},
                                 Screen{.name = "note", .draw = DrawNote},
                                 Screen{.name = "page-chrome", .draw = DrawPageChrome},
                                 Screen{.name = "sleep-caption", .draw = DrawCaption},
                                 Screen{.name = "sleep-band", .draw = DrawBand},
                                 Screen{.name = "battery-band", .draw = DrawBatteryBand}};

}  // namespace

bool DrawScreen(const std::string& name, const ScreenSource& source, const ImagePanel& panel, PanelImage& image,
                std::vector<TapArea>& taps, std::string& error) {
  for (const Screen& screen : kScreens) {
    if (screen.name != name) {
      continue;
    }
    if (screen.needsLight && !source.light) {
      error = "the device has no light";
      return false;
    }
    if (screen.needsClock && !source.wallClock) {
      error = "the device has no clock";
      return false;
    }
    ImageDesk desk(panel, source.fonts);
    if (!desk.Start()) {
      error = "not enough memory to draw the screen";
      return false;
    }
    MenuDrawer drawer(source.setting, source.measure);
    std::vector<std::uint8_t> own;
    screen.draw({.source = source, .desk = desk, .drawer = drawer, .taps = taps, .own = own});
    return desk.Show(image, error);
  }
  error = "there is no screen named " + name + "; the screens are";
  for (const Screen& screen : kScreens) {
    error += (&screen == kScreens.data() ? " " : ", ") + std::string(screen.name);
  }
  return false;
}

}  // namespace bn::tools
