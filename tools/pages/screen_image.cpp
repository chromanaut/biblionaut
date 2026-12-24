#include "screen_image.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/haptics.h"
#include "core/light.h"
#include "draw/font.h"
#include "layout/line_breaker.h"
#include "layout/paragraph_setter.h"
#include "layout/reading_choices.h"
#include "reader/actions.h"
#include "reader/book_menu.h"
#include "reader/book_progress.h"
#include "reader/book_viewer.h"
#include "reader/device_settings.h"
#include "reader/glyph_panel.h"
#include "reader/library_index.h"
#include "reader/library_screen.h"
#include "reader/listed_book.h"
#include "reader/menu.h"
#include "reader/menu_drawer.h"
#include "reader/sleep_drawer.h"

namespace bn::tools {

namespace {

using reader::Action;
using reader::MenuDrawer;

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
// The book that is open.
constexpr std::size_t kOpenBook = 21;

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
  MenuOwner(const ScreenSource& source, const reader::GlyphPanel& panel)
      : source_(source), mostMargin_(reader::BookViewer::MostMargin(panel.PageWidth(), panel.PageHeight())) {}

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
};

// Opens the book viewer's menu, has it take each of `actions` in turn, and
// draws what it shows then.
void DrawMenu(const Drawing& drawing, std::span<const Action> actions) {
  MenuOwner owner(drawing.source, drawing.desk.Glyphs());
  SteadyLight light;
  SteadyHaptics haptics;
  reader::DeviceSettings device(drawing.desk.Stream());
  reader::BookMenu menu(owner, device, drawing.desk.Stream());
  if (drawing.source.light) {
    device.UseLight(&light);
  }
  if (drawing.source.haptics) {
    device.UseHaptics(&haptics);
  }
  menu.UseButtonRow(drawing.source.buttonRow);
  menu.Open();
  for (const Action action : actions) {
    static_cast<void>(menu.Take({.action = action}));
  }
  if (drawing.source.touch) {
    menu.NoteTouch();  // After the presses, which show the mark.
  }
  std::vector<layout::LineBreaker::Node> nodes(layout::LineBreaker::kUsualNodes);
  std::vector<layout::ParagraphSetter::Record> records(layout::ParagraphSetter::kUsualRecords);
  layout::ParagraphSetter setter(nodes, records);
  menu.Draw(drawing.drawer, drawing.desk.Glyphs(), drawing.source.margin,
            {.setter = &setter, .hyphenator = drawing.source.hyphenator});
}

// The menu's top list.
void DrawTop(const Drawing& drawing) { DrawMenu(drawing, {}); }

// The contents: the first item of the top list.
void DrawContents(const Drawing& drawing) {
  constexpr std::array<Action, 1> kActions = {Action::kSelect};
  DrawMenu(drawing, kActions);
}

// The Text page, with Size marked: Text, the second item of the top list.
void DrawText(const Drawing& drawing) {
  constexpr std::array<Action, 3> kActions = {Action::kNext, Action::kSelect, Action::kNext};
  DrawMenu(drawing, kActions);
}

// The library, with the mark on the open book.
void DrawBooks(const Drawing& drawing) {
  std::vector<reader::ListedBook> books;
  for (std::size_t volume = 1; volume <= kVolumes; ++volume) {
    for (const std::string_view title : kTitles) {
      books.push_back({.name = std::to_string(volume) + ". " + std::string(title) + ".epub"});
    }
  }
  reader::LibraryList list;
  list.Set(books.size(), 0, books, kOpenBook);
  // One of each kind of row: a share that is exact, one that is an estimate, a
  // book that has been read, one whose share is not known, and new ones, which
  // have only their file's name.
  std::vector<reader::BookRow> rows(books.size());
  for (std::size_t at = 0; at < rows.size(); ++at) {
    using Share = reader::BookProgress::Share;
    constexpr std::array<std::optional<Share>, 4> kShares = {Share{.percent = 42, .exact = true},
                                                             Share{.percent = 8, .exact = false},
                                                             Share{.percent = 100, .exact = true}, std::nullopt};
    if (at % 6 < kShares.size()) {
      rows[at] = {
          .known = true, .title = kTitles[at % kTitles.size()], .author = "An Author", .share = kShares[at % 6]};
    }
  }
  for (reader::BookRow& row : rows) {
    row.isNew = !row.known;
  }
  list.UseRows(0, rows);
  reader::Menu menu(list);
  menu.Open(0);
  static_cast<void>(drawing.drawer.Draw(
      menu, drawing.desk.Glyphs(), drawing.source.margin,
      {.touch = drawing.source.touch, .hints = drawing.source.buttonRow, .mark = !drawing.source.touch}));
}

// Light follows Contents, Text and Sleep screen.
void DrawLight(const Drawing& drawing) {
  constexpr std::array<Action, 4> kActions = {Action::kNext, Action::kNext, Action::kNext, Action::kSelect};
  DrawMenu(drawing, kActions);
}

// A page of three sliders, at their least, between and at their most, with
// the second marked.
void DrawControls(const Drawing& drawing) {
  constexpr std::array<MenuDrawer::Row, 3> kRows = {
      MenuDrawer::Row{.label = "Light", .value = "0", .control = reader::Control{.value = 0, .most = 100, .step = 5}},
      MenuDrawer::Row{.label = "Warmth", .value = "3", .control = reader::Control{.value = 3, .most = 10, .step = 1}},
      MenuDrawer::Row{.label = "Contrast", .value = "4", .control = reader::Control{.value = 4, .most = 4, .step = 1}}};
  static_cast<void>(drawing.drawer.DrawRows("Controls", kRows, 1, drawing.desk.Glyphs(), drawing.source.margin,
                                            {.touch = drawing.source.touch, .hints = drawing.source.buttonRow},
                                            MenuDrawer::kControlHints));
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
void DrawPageLines(const Drawing& drawing) {
  drawing.desk.Glyphs().Clear();
  drawing.drawer.DrawPageLines({.head = "Alice's Adventures in Wonderland",
                                .page = "12/34",
                                .chapter = "Chapter VII. A Mad Tea-Party, and who was at the table",
                                .battery = "55%",
                                .progress = "~37%"},
                               drawing.desk.Glyphs(), drawing.source.margin);
}

// The line at the foot of the sleep screen that shows a cover.
void DrawCaption(const Drawing& drawing) {
  static_cast<void>(
      drawing.drawer.DrawCaption(reader::SleepDrawer::kAsleepLine, drawing.desk.Glyphs(), drawing.source.margin));
}

// The band over a page, which leaves out the line below the page and the
// battery's charge above it, and keeps the book's title.
void DrawBand(const Drawing& drawing) {
  DrawPageLines(drawing);
  drawing.drawer.DrawBand(reader::SleepDrawer::kAsleepLine, drawing.desk.Glyphs(), drawing.source.margin);
}

struct Screen {
  std::string_view name;
  void (*draw)(const Drawing& drawing);
  bool needsLight = false;
};

constexpr std::array<Screen, 10> kScreens = {Screen{.name = "menu", .draw = DrawTop},
                                             Screen{.name = "menu-contents", .draw = DrawContents},
                                             Screen{.name = "menu-text", .draw = DrawText},
                                             Screen{.name = "menu-books", .draw = DrawBooks},
                                             Screen{.name = "menu-light", .draw = DrawLight, .needsLight = true},
                                             Screen{.name = "controls", .draw = DrawControls},
                                             Screen{.name = "note", .draw = DrawNote},
                                             Screen{.name = "page-lines", .draw = DrawPageLines},
                                             Screen{.name = "sleep-caption", .draw = DrawCaption},
                                             Screen{.name = "sleep-band", .draw = DrawBand}};

}  // namespace

bool DrawScreen(const std::string& name, const ScreenSource& source, const ImagePanel& panel, PanelImage& image,
                std::string& error) {
  for (const Screen& screen : kScreens) {
    if (screen.name != name) {
      continue;
    }
    if (screen.needsLight && !source.light) {
      error = "the device has no light";
      return false;
    }
    ImageDesk desk(panel, source.fonts);
    if (!desk.Start()) {
      error = "not enough memory to draw the screen";
      return false;
    }
    MenuDrawer drawer(source.setting, source.measure);
    screen.draw({.source = source, .desk = desk, .drawer = drawer});
    return desk.Show(image, error);
  }
  error = "there is no screen named " + name + "; the screens are";
  for (const Screen& screen : kScreens) {
    error += (&screen == kScreens.data() ? " " : ", ") + std::string(screen.name);
  }
  return false;
}

}  // namespace bn::tools
