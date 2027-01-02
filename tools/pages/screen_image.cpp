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

// The titles of the books on the card. One is too long for a line.
constexpr std::array<std::string_view, 8> kTitles = {
    "Alice's Adventures in Wonderland",
    "Frankenstein",
    "Great Expectations",
    "Middlemarch",
    "Moby-Dick",
    "The Life and Strange Surprizing Adventures of Robinson Crusoe, of York, Mariner",
    "The Time Machine",
    "Walden"};
// The card has each title this many times, so the library has several pages.
constexpr std::size_t kVolumes = 6;

// An entry of the open book's table of contents, and how many levels it is
// nested.
struct Entry {
  std::string_view label;
  std::size_t depth = 0;
};
// The table of contents. Two entries are at the deepest level that the drawer
// indents and one level below it, and one title is too long for a line.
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
// The entry that contains the page shown.
constexpr std::size_t kOpenEntry = 4;

// A front light without adjustable warmth, at position 40 of 100.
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

// Supplies the book viewer's menu with sample statistics, a sample table of
// contents, and the reader's choices: the typeface, the size, the margin, and
// the alignment in `source`. It ignores every change that the menu requests.
class MenuOwner final : public reader::BookMenu::Owner {
 public:
  MenuOwner(const ScreenSource& source, const ui::GlyphPanel& panel)
      : source_(source), mostMargin_(reader::TextChoices::MostMargin(panel.PageWidth(), panel.PageHeight())) {}

  bool daily = false;  // Whether the sample statistics have days of reading.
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
  void MenuLibrary() noexcept override {}
  std::string MenuEntryLabel(std::size_t index) noexcept override { return std::string(kEntries[index].label); }
  std::size_t MenuEntryDepth(std::size_t index) noexcept override { return kEntries[index].depth; }
  bool MenuChooseEntry(std::size_t index) noexcept override { return index < kEntries.size(); }

 private:
  const ScreenSource& source_;
  std::uint16_t mostMargin_;
};

// The argument of each function that draws a screen.
struct Drawing {
  const ScreenSource& source;
  ImageDesk& desk;
  MenuDrawer& drawer;
  std::vector<TapArea>& taps;
  // The screen's bitmaps. The glyph panel reads them in ImageDesk::Show(), so
  // they must outlast the function that draws the screen.
  std::vector<std::uint8_t>& bitmaps;
};

// Calls `does` for every pixel of the page. Adds an area to `taps` for each
// rectangle of pixels with the same result, unless the result is empty. The
// areas therefore show what a tap does, and not what the drawer recorded.
template <typename Does>
void FindTaps(const Drawing& drawing, Does does) {
  const std::int32_t width = drawing.desk.Glyphs().PageWidth();
  const std::int32_t height = drawing.desk.Glyphs().PageHeight();
  std::vector<TapArea> open;  // The areas that include the previous row.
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

// Adds the tap areas of a list to `taps`, for a device without a row of
// buttons. `on` returns the ui::MenuTap for a pixel.
template <typename On>
void FindMenuTaps(const Drawing& drawing, const On& on) {
  if (drawing.source.buttonRow) {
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
      case ui::MenuTap::Kind::kTitleDetail:
        return "title detail";
      case ui::MenuTap::Kind::kSwitch:
        return "switch, item " + std::to_string(tap.index);
    }
    return {};
  });
}

// Draws the page of `menu`'s list that holds the mark, and adds its tap areas.
void DrawList(const Drawing& drawing, const ui::Menu& menu, const MenuDrawer::Frame& frame) {
  const MenuDrawer::Spots spots = drawing.drawer.Draw(menu, drawing.desk.Glyphs(), drawing.source.margin, frame);
  FindMenuTaps(drawing, [&spots](std::int32_t x, std::int32_t y) { return spots.At(x, y); });
}

// Returns the frame of a screen under the library's tabs. A book is open, so
// the screen has Back.
MenuDrawer::Frame TabFrame(const Drawing& drawing, reader::LibraryTab shown) {
  return {.hints = drawing.source.buttonRow,
          .mark = drawing.source.buttonRow,
          .back = true,
          .tabs = reader::TabsOver(shown),
          .title = false};
}

// Holds the paragraph setter that lays out a sample of a book's text.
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

// A clock that always shows the same minute of a leap day.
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

// A sample serial number, from the MAC addresses that RFC 7042 reserves for
// documentation.
constexpr std::string_view kSerialNumber = "00:00:5E:00:53:01";

// Holds the settings of the device in `source`. If the device has a light, a
// vibration motor, or a clock, the settings use a sample one.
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

// Returns what the About list shows about the device.
reader::AboutDevice AboutDeviceOf(const Drawing& drawing) {
  return {.name = drawing.source.deviceName, .serialNumber = kSerialNumber, .fonts = &drawing.source.fonts};
}

// Opens the book viewer's menu with `open`, and draws it.
template <typename Open>
void DrawOpened(const Drawing& drawing, bool daily, Open open) {
  MenuOwner owner(drawing.source, drawing.desk.Glyphs());
  owner.daily = daily;
  SampleDevice device(drawing);
  reader::BookMenu menu(owner, device.settings, drawing.desk.Stream());
  menu.UseButtonRow(drawing.source.buttonRow);
  open(menu);
  SampleSetter setter(drawing.source.hyphenator);
  static_cast<void>(menu.Draw(drawing.drawer, drawing.desk.Glyphs(), drawing.source.margin, setter.Page()));
}

// Opens the book viewer's menu, passes it `actions` in order, and draws it. Only
// a row of buttons lets an action move the mark of a list, so the menu has that
// row, and its Library item, except during each select.
void DrawMenu(const Drawing& drawing, std::span<const Action> actions, bool daily = false) {
  DrawOpened(drawing, daily, [actions](reader::BookMenu& menu) {
    menu.Open();
    const bool buttonRow = menu.ButtonRow();
    for (const Action action : actions) {
      menu.UseButtonRow(buttonRow || action != Action::kSelect);
      static_cast<void>(menu.Take({.action = action}));
    }
    menu.UseButtonRow(buttonRow);
  });
}

// Opens the list of the row `label` in the library's Settings tab, moves the mark
// down `down` items, and draws the list. If `license`, opens the license text of
// the marked item and draws its first page, or its last page if `last`.
void DrawSettingsList(const Drawing& drawing, std::string_view label, std::size_t down = 0, bool license = false,
                      bool last = false) {
  SampleDevice device(drawing);
  reader::SettingsMenu menu(device.settings, AboutDeviceOf(drawing), drawing.desk.Stream());
  // The actions move the mark only on a device with a row of buttons.
  menu.Open(true);
  const auto press = [&menu](Action action) { static_cast<void>(menu.Take({.action = action})); };
  const auto draw = [&drawing, &menu] {
    static_cast<void>(menu.Draw(drawing.drawer, drawing.desk.Glyphs(), drawing.source.margin));
  };
  for (std::size_t row = 0; row < menu.Shown().Count() && menu.Shown().TextAt(menu.Shown().Mark()).label != label;
       ++row) {
    press(Action::kNext);
  }
  press(Action::kSelect);
  for (std::size_t item = 0; item < down; ++item) {
    press(Action::kNext);
  }
  if (license) {
    press(Action::kSelect);
  }
  menu.Shown().Lists().UseButtonRow(drawing.source.buttonRow);
  if (last) {
    // The menu cannot turn the pages of a text until it has drawn the text once.
    draw();
    drawing.desk.Glyphs().Clear();
    press(Action::kPrevious);  // Going back from the first page wraps to the last.
  }
  draw();
}

// The end of a book with a title that needs several lines.
void DrawEnd(const Drawing& drawing) {
  DrawOpened(drawing, false, [](reader::BookMenu& menu) {
    menu.OpenEnd("The Life and Strange Surprizing Adventures of Robinson Crusoe, of York, Mariner", true);
  });
}

void DrawTop(const Drawing& drawing) { DrawMenu(drawing, {}); }

// The table of contents is the first item of the top list.
void DrawContents(const Drawing& drawing) {
  constexpr std::array<Action, 1> kActions = {Action::kSelect};
  DrawMenu(drawing, kActions);
}

void DrawClock(const Drawing& drawing) { DrawSettingsList(drawing, "Date and time"); }

// Returns the actions that open the last list of reading statistics in the top
// list, followed by `then`. They go back from the first item, which wraps to the
// last item, Library, and then to that list.
std::vector<Action> OpenStatistics(std::initializer_list<Action> then = {}) {
  std::vector<Action> actions = {Action::kPrevious, Action::kPrevious, Action::kSelect};
  actions.insert(actions.end(), then);
  return actions;
}

// Reading statistics is the last of these lists when the menu has no Daily
// reading.
void DrawStatistics(const Drawing& drawing) { DrawMenu(drawing, OpenStatistics()); }

// In the next three screens, going back from a list's first item marks its last
// item, which is on the list's last page.
void DrawLifetime(const Drawing& drawing) { DrawMenu(drawing, OpenStatistics({Action::kPrevious})); }

void DrawStreaks(const Drawing& drawing) { DrawMenu(drawing, OpenStatistics({Action::kPrevious}), true); }

void DrawReset(const Drawing& drawing) {
  DrawMenu(drawing, OpenStatistics({Action::kPrevious, Action::kSelect, Action::kNext, Action::kSelect}));
}

void DrawAbout(const Drawing& drawing) { DrawSettingsList(drawing, "About"); }

// Draws the first page of ESP-IDF's license text, or its last page if `last`.
// ESP-IDF is the first project in the About list. The rows about the firmware
// and the device come before the projects.
void DrawLicense(const Drawing& drawing, bool last) {
  const std::size_t first = reader::AboutCount(AboutDeviceOf(drawing)) - reader::Acknowledgements().size();
  DrawSettingsList(drawing, "About", first, true, last);
}

// Daily reading is below Reading statistics.
void DrawDaily(const Drawing& drawing) { DrawMenu(drawing, OpenStatistics(), true); }

void DrawHistory(const Drawing& drawing) { DrawMenu(drawing, OpenStatistics({Action::kNext, Action::kSelect}), true); }

// Text is the second item of the top list. The third action marks Size, if the
// device has a row of buttons.
void DrawText(const Drawing& drawing) {
  constexpr std::array<Action, 3> kActions = {Action::kNext, Action::kSelect, Action::kNext};
  DrawMenu(drawing, std::span(kActions).first(drawing.source.buttonRow ? 3 : 2));
}

// Returns the bitmap of a sample cover, in the format of a glyph's bitmap: a
// black title and a gray square on white. The cover's edges are white, so only
// the outline that the drawer adds shows where the cover ends.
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

// Draws the first page of the library with a book open. The mark is on that
// book, or on the tabs if `onTabs`.
void DrawLibrary(const Drawing& drawing, bool onTabs) {
  std::vector<reader::ListedBook> books;
  for (std::size_t volume = 1; volume <= kVolumes; ++volume) {
    for (const std::string_view title : kTitles) {
      books.push_back({.name = std::to_string(volume) + ". " + std::string(title) + ".epub"});
    }
  }
  reader::LibraryList list;
  list.Set(books.size(), 0, books, true);
  // The open book has an exact share read. The next three have an estimated
  // share, a share of 100 percent, and no known share. The others are new, and
  // have only the names of their files.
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
  // The first two books have covers. The open book's cover is not as high as
  // the space for it, as for a book with wide pages. The third book has the
  // empty frame of a cover that the library is still making. The other rows
  // have only an empty space for a cover.
  std::vector<std::optional<ui::RowPicture>> pictures(books.size(), ui::RowPicture{.blank = true});
  for (std::size_t at = 0; at < 2; ++at) {
    ui::RowPictureSize size =
        drawing.drawer.PictureRoom(list.MenuItemAt(0, at), drawing.desk.Glyphs(), drawing.source.margin);
    size.height = static_cast<std::uint8_t>(at == 0 ? size.height - (size.height / 8) : size.height);
    pictures[at] = ui::RowPicture{.at = static_cast<std::uint32_t>(drawing.bitmaps.size()), .size = size};
    const std::vector<std::uint8_t> cover = PlainCover(size);
    drawing.bitmaps.insert(drawing.bitmaps.end(), cover.begin(), cover.end());
  }
  pictures[2] = ui::RowPicture{};
  drawing.desk.Glyphs().UseBitmaps(drawing.bitmaps);
  list.UsePictures(0, pictures);
  ui::Menu menu(list);
  menu.Open(0);
  MenuDrawer::Frame frame = TabFrame(drawing, reader::LibraryTab::kLibrary);
  frame.tabs.marked = onTabs;
  DrawList(drawing, menu, frame);
}

void DrawBooks(const Drawing& drawing) { DrawLibrary(drawing, false); }

void DrawBooksTabs(const Drawing& drawing) { DrawLibrary(drawing, true); }

void DrawNoBooks(const Drawing& drawing) {
  MenuDrawer::Spots spots;
  spots.parts = drawing.drawer.DrawNote(
      {.title = "No books", .text = "Copy EPUB files to the books folder on the memory card.", .action = "Look again"},
      drawing.desk.Glyphs(), drawing.source.margin, TabFrame(drawing, reader::LibraryTab::kLibrary));
  FindMenuTaps(drawing, [&spots](std::int32_t x, std::int32_t y) { return spots.At(x, y); });
}

// Draws Stats or Settings, the tabs beside the library.
void DrawTab(const Drawing& drawing, reader::LibraryTab tab, reader::LibraryStats stats) {
  SampleDevice device(drawing);
  reader::SettingsMenu menu(device.settings, AboutDeviceOf(drawing), drawing.desk.Stream());
  menu.Open(drawing.source.buttonRow, tab, stats);
  static_cast<void>(menu.Draw(drawing.drawer, drawing.desk.Glyphs(), drawing.source.margin));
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

// A row of kEveryRow.
struct ListRow {
  ui::MenuItem item;
  std::string_view label;
  std::string_view second = "";
  std::string_view value = "";
  bool opens = false;
  std::optional<bool> switchOn = std::nullopt;
  std::size_t indent = 0;
  bool italic = false;
};
constexpr ui::MenuItem kOneLine{};
constexpr ui::MenuItem kTwoLines{.second = true};
constexpr ui::MenuItem kFigure{.figure = true};
constexpr ui::MenuItem kInForce{.kind = ui::MenuItem::Kind::kOption, .current = true};
// Rows for most of what a row can show: a value, a mark at the end of a row
// that opens something, a switch that is on or off, and a second line, which can
// be upright, italic, or empty. Some labels and values are too long for the space
// that they have. One row is the option in force. Two rows are nested, one of
// them deeper than the drawer indents. The last row is a figure, which is not as
// high as the other rows on a touch screen. No row has a third line, a bar, or a
// picture: DrawLibrary() draws those.
//
// The rows must fit on one page of each device that the desktop simulates.
constexpr std::array<ListRow, 8> kEveryRow = {
    ListRow{.item = kTwoLines, .label = "Two lines", .second = "The second", .value = "Value", .opens = true},
    ListRow{.item = kTwoLines,
            .label = "Two lines, and both of them too long for the row",
            .second = "The second, in italics, runs as far as the value beside it",
            .value = "42%",
            .italic = true},
    ListRow{.item = kTwoLines, .label = "Room for a second line", .value = "New", .opens = true, .switchOn = true},
    ListRow{.item = kOneLine, .label = "Switched off", .switchOn = false},
    ListRow{.item = kInForce, .label = "In force, too long to fit before its value", .value = "Value"},
    ListRow{.item = kOneLine, .label = "Too long to fit in a row that has no value at its right"},
    ListRow{.item = kOneLine,
            .label = "Nested once",
            .value = "A value too long for the room that the label leaves",
            .opens = true,
            .indent = 1},
    ListRow{.item = kFigure, .label = "Nested deeper", .value = "12", .indent = MenuDrawer::kMostIndent + 1}};

// A list with a title that is too long for its bar. It has the rows of
// kEveryRow between rows that have only a label.
class EveryRow final : public ui::MenuSource {
 public:
  // `before` and `after` are how many plain rows precede and follow
  // kEveryRow's.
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
            .switchOn = row.switchOn,
            .indent = row.indent,
            .secondItalic = row.italic};
  }
  ui::MenuAfter MenuChoose(std::uint16_t /*list*/, std::size_t /*index*/) override { return ui::MenuAfter::kStay; }

 private:
  std::size_t before_;
  std::size_t after_;
};

// A list of `count` rows, each with two lines and a value.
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

// Returns the frame of a made-up list. It shows the mark on every device, as
// after a button press.
MenuDrawer::Frame MarkedFrame(const Drawing& drawing) { return {.hints = drawing.source.buttonRow}; }

// Returns the room for the rows of a made-up list.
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

// Returns how many plain rows fill a page that has a foot. With that many
// before them, the rows of kEveryRow begin the second page on a panel of any
// height.
std::size_t PlainRowsOnAPage(const ui::MenuRoom& room) {
  return static_cast<std::size_t>(room.footed / room.RowHeight(kOneLine));
}

// The first of two pages, with its first row marked and without Back.
void DrawListFirst(const Drawing& drawing) {
  EveryRow list(PlainRowsOnAPage(RoomFor(drawing)), 0);
  MenuDrawer::Frame frame = MarkedFrame(drawing);
  frame.back = false;
  DrawPageWith(drawing, list, 0, frame);
}

// The second page, with the rows of kEveryRow. The mark is on the second of
// them, which has two lines. Enough rows follow for a third page.
void DrawListMiddle(const Drawing& drawing) {
  const ui::MenuRoom room = RoomFor(drawing);
  const std::size_t before = PlainRowsOnAPage(room);
  EveryRow list(before, room.most);
  DrawPageWith(drawing, list, before + 1, MarkedFrame(drawing));
}

// Returns how many rows of two lines fill a page that has no foot.
std::size_t RowsOnAFullPage(const ui::MenuRoom& room) {
  return static_cast<std::size_t>(room.whole / room.RowHeight(kTwoLines));
}

// A list that fills its only page down to the panel's lower corners, without a
// mark.
void DrawListFull(const Drawing& drawing) {
  TwoLineRows list(RowsOnAFullPage(RoomFor(drawing)));
  MenuDrawer::Frame frame = MarkedFrame(drawing);
  frame.mark = false;
  DrawPageWith(drawing, list, 0, frame);
}

// The last of two pages, with its last row marked. The list has one row more
// than a page without a foot can hold.
void DrawListLast(const Drawing& drawing) {
  const std::size_t last = RowsOnAFullPage(RoomFor(drawing));
  TwoLineRows list(last + 1);
  DrawPageWith(drawing, list, last, MarkedFrame(drawing));
}

// The second page of a list that has just enough pages for a held button to skip
// some. The first row has the mark.
void DrawListLong(const Drawing& drawing) {
  const std::size_t rows = PlainRowsOnAPage(RoomFor(drawing));
  EveryRow list(rows * (ui::Menu::kSkipPages + 1), 0);
  DrawPageWith(drawing, list, rows, MarkedFrame(drawing));
}

// The names of the tabs over a made-up list. The last is too long for its tab.
constexpr std::array<std::string_view, 3> kTabs = {"Library", "Stats", "Settings and all the others"};

// A list with two headings. The first heading's detail responds to a tap. The
// second heading is too long to fit before its detail, which does not respond.
// The rows above the second heading have two lines, and the others one.
class GroupedRows final : public ui::MenuSource {
 public:
  // The first heading is over the row `first`, and the second heading is two
  // rows below it. With `asAbout`, the headings are like those of About: white
  // on black, and repeated on a page that begins in the middle of a group.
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

// The second page of a list in groups. It begins in the middle of a group, so
// it repeats the group's heading, white on black, over the marked first row.
void DrawListGroup(const Drawing& drawing) {
  GroupedRows list(1, 2 * ui::PartSpots::kMostRows, true);
  ui::Menu menu(list);
  menu.Open(0);
  const MenuDrawer::Frame frame = MarkedFrame(drawing);
  const ui::MenuRoom room = drawing.drawer.ListRoom(drawing.desk.Glyphs(), drawing.source.margin, frame, true);
  DrawPageWith(drawing, list, menu.PageIn(room).after, frame);
}

// The first page of a list under tabs, with the first tab open. The page has a
// title bar with a detail, one row above the first heading, and a foot.
void DrawTabsList(const Drawing& drawing) {
  GroupedRows list(1, 2 * ui::PartSpots::kMostRows);
  MenuDrawer::Frame frame = MarkedFrame(drawing);
  frame.back = false;
  frame.tabs = {.names = kTabs, .shown = 0};
  DrawPageWith(drawing, list, 0, frame);
}

// A short list under tabs, with the last tab open. The page has no title bar,
// and a heading over the marked first row.
void DrawTabsOnly(const Drawing& drawing) {
  GroupedRows list(0, 5);
  MenuDrawer::Frame frame = MarkedFrame(drawing);
  frame.tabs = {.names = kTabs, .shown = 2};
  frame.title = false;
  DrawPageWith(drawing, list, 0, frame);
}

// Light is the fourth item of the top list, after Contents, Text, and Sleep
// screen.
void DrawLight(const Drawing& drawing) {
  constexpr std::array<Action, 4> kActions = {Action::kNext, Action::kNext, Action::kNext, Action::kSelect};
  DrawMenu(drawing, kActions);
}

// Returns what a touch at `x` and `y` does on a page of `controls` that the
// drawer drew at `spots`: goes back, starts to drag a slider, or changes a
// control. Returns "nothing" after the row's name for a button that would move
// a slider past its end, and an empty string where a touch has no effect.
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

// A page with three sliders, an option, and a sample of text below them. The
// sliders are at their least value, between, and at their most. The second
// slider has the mark and a second line.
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
      "Controls", kRows, 1, drawing.desk.Glyphs(), drawing.source.margin, {.hints = drawing.source.buttonRow},
      MenuDrawer::kControlHints, {.text = kSample, .page = setter.Page(), .margin = drawing.source.margin});
  if (!drawing.source.buttonRow) {
    FindTaps(drawing,
             [&kControls, &spots](std::int32_t x, std::int32_t y) { return LandingOn(kControls, spots, x, y); });
  }
}

// A note with a title and a text that each need more than one line.
void DrawNote(const Drawing& drawing) {
  drawing.drawer.DrawNote("The Life and Strange Surprizing Adventures of Robinson Crusoe cannot be opened",
                          "This file is not a book the device can read. Copy the book to the card's books folder "
                          "again, and then open and close the menu.",
                          drawing.desk.Glyphs(), drawing.source.margin);
}

// The lines above and below a page that has no text. The chapter's title is too
// long for its room.
void DrawPageChrome(const Drawing& drawing) {
  drawing.desk.Glyphs().Clear();
  drawing.drawer.DrawPageChrome({.head = "Alice's Adventures in Wonderland",
                                 .page = "12/34",
                                 .chapter = "Chapter VII. A Mad Tea-Party, and who was at the table",
                                 .battery = "55%",
                                 .progress = "~37%"},
                                drawing.desk.Glyphs(), drawing.source.margin);
}

// The line below a cover while the device sleeps.
void DrawCaption(const Drawing& drawing) {
  static_cast<void>(drawing.drawer.DrawCaption(reader::kAsleepLine, drawing.desk.Glyphs(), drawing.source.margin));
}

// The band over a page while the device sleeps. The band replaces the line
// below the page. The drawer also removes the battery's charge above the page,
// and keeps the book's title.
void DrawBand(const Drawing& drawing) {
  DrawPageChrome(drawing);
  drawing.drawer.DrawBand(reader::kAsleepLine, drawing.desk.Glyphs(), drawing.source.margin);
}

// The band over a page when the battery is empty. Its text is longer than the
// text for sleep.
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
                                 Screen{.name = "list-long", .draw = DrawListLong},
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
    std::vector<std::uint8_t> bitmaps;
    screen.draw({.source = source, .desk = desk, .drawer = drawer, .taps = taps, .bitmaps = bitmaps});
    return desk.Show(image, error);
  }
  error = "there is no screen named " + name + "; the screens are";
  for (const Screen& screen : kScreens) {
    error += (&screen == kScreens.data() ? " " : ", ") + std::string(screen.name);
  }
  return false;
}

}  // namespace bn::tools
