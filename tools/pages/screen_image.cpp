#include "screen_image.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/light.h"
#include "draw/font.h"
#include "layout/reading_choices.h"
#include "reader/actions.h"
#include "reader/book_menu.h"
#include "reader/glyph_panel.h"
#include "reader/menu_drawer.h"
#include "reader/settings_file.h"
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

// A front light at the position 40 of 100.
class SteadyLight final : public core::Light {
 public:
  std::uint16_t Level() noexcept override { return core::LightAt(40); }
  void Set(std::uint16_t thousandths) noexcept override { static_cast<void>(thousandths); }
};

// The screen that the menu belongs to: the reader reads in the typeface and
// the size that the screens are drawn in, and has chosen nothing else.
class MenuOwner final : public reader::BookMenu::Owner {
 public:
  explicit MenuOwner(const ScreenSource& source) : source_(source) {
    for (std::size_t volume = 1; volume <= kVolumes; ++volume) {
      for (const std::string_view title : kTitles) {
        books_.push_back(std::to_string(volume) + ". " + std::string(title) + ".epub");
      }
    }
  }

  reader::BookMenu::Chosen MenuChosen() const noexcept override {
    return {.kind = source_.kind,
            .size = source_.setting.Size(),
            .sizes = source_.setting.Steps(),
            .books = books_,
            .book = kOpenBook};
  }
  bool MenuHasKind(draw::FaceRole kind) const noexcept override { return kind == source_.kind; }
  void MenuChooseSize(std::uint16_t size) noexcept override { static_cast<void>(size); }
  bool MenuChooseKind(draw::FaceRole kind) noexcept override { return kind == source_.kind; }
  void MenuChooseJustification(layout::Justification justification) noexcept override {
    static_cast<void>(justification);
  }
  void MenuChooseSleepScreen(reader::SleepScreen screen) noexcept override { static_cast<void>(screen); }
  void MenuChooseBook(std::size_t index) noexcept override { static_cast<void>(index); }
  void MenuKeepLight(std::uint8_t position) noexcept override { static_cast<void>(position); }

 private:
  const ScreenSource& source_;
  std::vector<std::string> books_;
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
  MenuOwner owner(drawing.source);
  SteadyLight light;
  reader::BookMenu menu(owner, drawing.desk.Stream());
  if (drawing.source.light) {
    menu.UseLight(&light);
  }
  if (drawing.source.touch) {
    menu.NoteTouch();
  }
  menu.Open();
  for (const Action action : actions) {
    static_cast<void>(menu.Take({.action = action}));
  }
  menu.Draw(drawing.drawer, drawing.desk.Glyphs(), drawing.source.margin);
}

// The menu's top list.
void DrawTop(const Drawing& drawing) { DrawMenu(drawing, {}); }

// The sizes, with their sample: Font, the first item of the top list, and
// Size, the first of Font.
void DrawSizes(const Drawing& drawing) {
  constexpr std::array<Action, 2> kActions = {Action::kSelect, Action::kSelect};
  DrawMenu(drawing, kActions);
}

// The books: the last item of the top list.
void DrawBooks(const Drawing& drawing) {
  constexpr std::array<Action, 2> kActions = {Action::kPrevious, Action::kSelect};
  DrawMenu(drawing, kActions);
}

// The light's page: the item before the last, on a device with a light.
void DrawLight(const Drawing& drawing) {
  constexpr std::array<Action, 3> kActions = {Action::kPrevious, Action::kPrevious, Action::kSelect};
  DrawMenu(drawing, kActions);
}

// A page of three sliders, at their least, between and at their most, with
// the second marked.
void DrawControls(const Drawing& drawing) {
  constexpr std::array<MenuDrawer::ControlRow, 3> kRows = {
      MenuDrawer::ControlRow{.label = "Light", .text = "0", .slider = {.value = 0, .most = 100, .step = 5}},
      MenuDrawer::ControlRow{.label = "Warmth", .text = "3", .slider = {.value = 3, .most = 10, .step = 1}},
      MenuDrawer::ControlRow{.label = "Contrast", .text = "4", .slider = {.value = 4, .most = 4, .step = 1}}};
  static_cast<void>(drawing.drawer.DrawControls("Controls", kRows, 1, drawing.desk.Glyphs(), drawing.source.margin,
                                                drawing.source.touch));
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
                                .battery = "55%"},
                               drawing.desk.Glyphs(), drawing.source.margin);
}

// The line at the foot of the sleep screen that shows a cover.
void DrawCaption(const Drawing& drawing) {
  static_cast<void>(
      drawing.drawer.DrawCaption(reader::SleepDrawer::kAsleepLine, drawing.desk.Glyphs(), drawing.source.margin));
}

// The band over a page, which leaves out the line below the page, and not
// the one above it.
void DrawBand(const Drawing& drawing) {
  DrawPageLines(drawing);
  drawing.drawer.DrawBand(reader::SleepDrawer::kAsleepLine, drawing.desk.Glyphs(), drawing.source.margin);
}

struct Screen {
  std::string_view name;
  void (*draw)(const Drawing& drawing);
  bool needsLight = false;
};

constexpr std::array<Screen, 9> kScreens = {Screen{.name = "menu", .draw = DrawTop},
                                            Screen{.name = "menu-sizes", .draw = DrawSizes},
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
