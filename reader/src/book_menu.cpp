#include "reader/book_menu.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <string>
#include <string_view>

#include "core/input.h"
#include "core/light.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "layout/reading_choices.h"
#include "reader/actions.h"
#include "reader/card_paths.h"
#include "reader/controls.h"
#include "reader/glyph_panel.h"
#include "reader/log_line.h"
#include "reader/menu.h"
#include "reader/menu_drawer.h"
#include "reader/settings_file.h"

namespace bn::reader {

namespace {

// The ways to justify lines, in the order the menu lists them, and the menu's
// label for each.
constexpr std::array<layout::Justification, 3> kJustifications = {
    layout::Justification::kRagged, layout::Justification::kAsTheBook, layout::Justification::kJustified};
constexpr std::array<const char*, 3> kJustificationLabels = {"Left", "As in the book", "Justified"};

// At the right of a row that opens a list or a page: U+203A.
constexpr const char* kOpens = "\xE2\x80\xBA";

// The sleep screens, in the order the menu lists them, and the menu's label
// for each.
constexpr std::array<SleepScreen, 3> kSleepScreens = {SleepScreen::kCover, SleepScreen::kBand, SleepScreen::kPlain};

const char* SleepScreenLabel(SleepScreen screen) noexcept {
  switch (screen) {
    case SleepScreen::kCover:
      return "The book's cover";
    case SleepScreen::kBand:
      return "A band over the page";
    case SleepScreen::kPlain:
      return "A plain page";
  }
  return "";
}

// The kind of face that the Typeface list's item `index` chooses.
draw::FaceRole KindAt(std::size_t index) noexcept {
  return index == 0 ? draw::FaceRole::kSerif : draw::FaceRole::kSans;
}

// The names of the sizes of a fonts image, smallest first: the first row
// for an image with one size, the second for one with two, and so on. The
// menu numbers the sizes of an image with more sizes than the last row.
// The names say how a size compares with the others, which a size in pixels
// does not: the same number of pixels is smaller on a denser panel.
constexpr std::array<std::array<const char*, 7>, 7> kSizeNames = {{
    {"Medium"},
    {"Small", "Large"},
    {"Small", "Medium", "Large"},
    {"Smallest", "Small", "Large", "Largest"},
    {"Smallest", "Small", "Medium", "Large", "Largest"},
    {"Smallest", "Smaller", "Small", "Large", "Larger", "Largest"},
    {"Smallest", "Smaller", "Small", "Medium", "Large", "Larger", "Largest"},
}};

// The Size list's label for the size at `index` of `count`: its name, or its
// number from 1.
std::string SizeLabel(std::size_t index, std::size_t count) {
  if (index >= count) {
    return {};
  }
  return count <= kSizeNames.size() ? std::string(kSizeNames[count - 1][index]) : std::to_string(index + 1);
}

std::string Lower(std::string text) {
  if (!text.empty()) {
    text[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(text[0])));
  }
  return text;
}

// The position among `sizes` of `size`, or of the size nearest it.
std::size_t SizeIndex(std::span<const std::uint16_t> sizes, std::uint16_t size) noexcept {
  std::size_t nearest = 0;
  for (std::size_t index = 1; index < sizes.size(); ++index) {
    if (std::abs(int{sizes[index]} - int{size}) < std::abs(int{sizes[nearest]} - int{size})) {
      nearest = index;
    }
  }
  return nearest;
}

// The sample that the Size list shows below its sizes, in the size in force:
// the start of Herman Melville's Moby-Dick (1851), which is in the public
// domain. Its dashes are em dashes, U+2014.
constexpr std::string_view kSizeSample =
    "Call me Ishmael. Some years ago\xE2\x80\x94"
    "never mind how long precisely\xE2\x80\x94"
    "having little or no money in my purse, and nothing particular to interest me on shore, I thought I would "
    "sail about a little and see the watery part of the world. It is a way I have of driving off the spleen, "
    "and regulating the circulation.";

}  // namespace

void LogTouch(core::TraceStream& stream, const BookPress& touch, std::string_view where, std::string_view what,
              std::size_t item) noexcept {
  LogLine line;
  line.Text(touch.swipe ? "book: a swipe down from " : "book: a touch at ")
      .Number(touch.across)
      .Text("/")
      .Number(touch.down)
      .Text(" ")
      .Text(where)
      .Text(": ")
      .Text(what);
  if (item != 0) {
    line.Text(" ").Number(item);
  }
  stream.SendText(line.View());
}

BookMenu::BookMenu(Owner& owner, core::TraceStream& stream) noexcept : owner_(owner), stream_(stream) {}

const char* BookMenu::KindName(draw::FaceRole kind) noexcept {
  return kind == draw::FaceRole::kSans ? "sans" : "serif";
}

std::string_view BookMenu::BookLabel(std::string_view file) noexcept {
  if (file.size() > kBookEnding.size()) {
    file.remove_suffix(kBookEnding.size());
  }
  return file;
}

void BookMenu::Open() noexcept {
  hasContents_ = owner_.MenuChosen().entries > 0;
  menu_.Open(kTop);
  lightOpen_ = false;
  spots_ = {};
}

BookMenu::Took BookMenu::Take(const BookPress& press) noexcept {
  if (press.swipe) {
    // A swipe asked for the menu, which is open, so it does nothing more:
    // a second swipe made before the panel showed the menu does not land
    // on Back and close it.
    LogTouch(stream_, press, "in the menu", TapName(MenuTap::Kind::kNothing));
    return Took::kNothing;
  }
  if (lightOpen_) {
    // A touch from the presses that waited is a tap: the finger has lifted
    // since, and its moves are gone.
    const core::InputEvent event = {.timeUs = press.press.atUs,
                                    .button = press.press.button,
                                    .kind = press.touch ? core::InputEventKind::kTouch : core::InputEventKind::kPress,
                                    .across = press.across,
                                    .down = press.down};
    const ControlPage::Result result = LightEvent(event, press.action, true);
    if (result == ControlPage::Result::kLeft) {
      lightOpen_ = false;
    }
    return result != ControlPage::Result::kNothing ? Took::kChanged : Took::kNothing;
  }
  Menu::Result result = Menu::Result::kNothing;
  if (press.touch) {
    const MenuTap tap = TapAt(press.across, press.down);
    LogTouch(stream_, press, "in the menu", TapName(tap.kind), tap.kind == MenuTap::Kind::kItem ? tap.index + 1 : 0);
    result = menu_.Tap(tap);
  } else {
    result = menu_.Act(press.action);
    if (!marked_ && result == Menu::Result::kNothing) {
      result = Menu::Result::kMoved;  // The mark shows from now on.
    }
    marked_ = true;
  }
  switch (result) {
    case Menu::Result::kNothing:
      break;
    case Menu::Result::kMoved:
    case Menu::Result::kEntered:
    case Menu::Result::kLeft:
    case Menu::Result::kChosen:
      return Took::kChanged;
    case Menu::Result::kClosed:
      return Took::kClosed;
  }
  return Took::kNothing;
}

void BookMenu::Draw(MenuDrawer& drawer, GlyphPanel& panel, std::uint16_t margin) noexcept {
  pageWidth_ = panel.PageWidth();
  pageHeight_ = panel.PageHeight();
  dirty_ = false;
  MenuDrawer::Frame frame{.touch = touched_, .hints = buttonRow_, .mark = marked_};
  if (!lightOpen_) {
    spots_ = drawer.Draw(menu_, panel, margin, frame);
    menu_.UseRoom(spots_.room);
    return;
  }
  frame.mark = false;  // The page has one slider.
  std::array<char, 8> text{};
  std::snprintf(text.data(), text.size(), "%u", unsigned{lightSlider_[0].value});
  const std::array<MenuDrawer::Row, 1> rows = {
      MenuDrawer::Row{.label = "Brightness", .value = text.data(), .slider = lightSlider_[0]}};
  lightSpots_ = drawer.DrawRows("Light", rows, lightPage_.Mark(), panel, margin, frame,
                                {"Back", {}, MenuDrawer::kSliderHints[2], MenuDrawer::kSliderHints[3]});
}

void BookMenu::LogShown() noexcept {
  LogLine line;
  if (lightOpen_) {
    line.Text("book: menu: Light, at ").Number(lightSlider_[0].value);
    stream_.SendText(line.View());
    return;
  }
  line.Text("book: menu: ")
      .Text(MenuTitle(menu_.List()))
      .Text(", ")
      .Count(MenuCount(menu_.List()), " item", " items")
      .Text(", the mark on ")
      .Number(menu_.Mark() + 1);
  stream_.SendText(line.View());
}

const char* BookMenu::TapName(MenuTap::Kind kind) noexcept {
  switch (kind) {
    case MenuTap::Kind::kNothing:
      return "nothing";
    case MenuTap::Kind::kItem:
      return "item";
    case MenuTap::Kind::kBack:
      return "back";
    case MenuTap::Kind::kEarlier:
      return "previous items";
    case MenuTap::Kind::kLater:
      return "next items";
  }
  return "?";
}

MenuTap BookMenu::TapAt(std::uint16_t across, std::uint16_t down) const noexcept {
  constexpr std::int32_t kWhole = 1000;
  return spots_.At(across * std::int32_t{pageWidth_} / kWhole, down * std::int32_t{pageHeight_} / kWhole);
}

std::string BookMenu::MenuTitle(std::uint16_t list) const {
  switch (list) {
    case kTop:
      return "Menu";
    case kFont:
      return "Font";
    case kSize:
      return "Size";
    case kTypeface:
      return "Typeface";
    case kLines:
      return "Alignment";
    case kSleep:
      return "Sleep screen";
    case kBooks:
      return "Books";
    case kContents:
      return "Contents";
    default:
      break;
  }
  return {};
}

std::size_t BookMenu::MenuCount(std::uint16_t list) const {
  switch (list) {
    case kTop:
      return std::size_t{4} + (hasContents_ ? 1 : 0) + (light_ != nullptr ? 1 : 0);
    case kFont:
    case kTypeface:
      return 2;
    case kSize:
      return owner_.MenuChosen().sizes.size();
    case kLines:
      return kJustifications.size();
    case kSleep:
      return kSleepScreens.size();
    case kBooks:
      return owner_.MenuChosen().books.size();
    case kContents:
      return owner_.MenuChosen().entries;
    default:
      break;
  }
  return 0;
}

MenuText BookMenu::MenuTextAt(std::uint16_t list, std::size_t index) const {
  const Chosen chosen = owner_.MenuChosen();
  // The size in force: its name, or its number of how many.
  const std::size_t count = chosen.sizes.size();
  const std::size_t inForce = SizeIndex(chosen.sizes, chosen.size);
  const bool named = count <= kSizeNames.size();
  std::string size = SizeLabel(inForce, count);
  if (!named) {
    size += " of " + std::to_string(count);
  }
  const std::string kind = KindAt(0) == chosen.kind ? "Serif" : "Sans";
  switch (list) {
    case kTop:
      switch (TopItemAt(index)) {
        case TopItem::kFont:
          return {.label = "Font", .second = kind + (named ? ", " + Lower(size) : ", size " + size), .value = kOpens};
        case TopItem::kAlignment: {
          const auto at =
              static_cast<std::size_t>(std::find(kJustifications.begin(), kJustifications.end(), chosen.justification) -
                                       kJustifications.begin());
          return {.label = "Alignment",
                  .second = at < kJustificationLabels.size() ? kJustificationLabels[at] : "",
                  .value = kOpens};
        }
        case TopItem::kSleep:
          return {.label = "Sleep screen", .second = SleepScreenLabel(chosen.sleepScreen), .value = kOpens};
        case TopItem::kLight:
          return {.label = "Light",
                  .second = std::to_string(light_ != nullptr ? core::LightPosition(light_->Level()) : 0),
                  .value = kOpens};
        case TopItem::kBooks:
          return {.label = "Books", .value = kOpens};
        case TopItem::kContents:
          return {.label = "Contents", .value = kOpens};
      }
      return {};
    case kFont:
      return {.label = index == 0 ? "Size" : "Typeface", .second = index == 0 ? size : kind, .value = kOpens};
    case kSize:
      return {.label = SizeLabel(index, count)};
    case kTypeface:
      // A typeface for which the image has no face says so, and choosing it does
      // nothing.
      return {.label = index == 0 ? "Serif" : "Sans",
              .value = owner_.MenuHasKind(KindAt(index)) ? "" : "Not available"};
    case kLines:
      return {.label = index < kJustificationLabels.size() ? kJustificationLabels[index] : ""};
    case kSleep:
      return {.label = index < kSleepScreens.size() ? SleepScreenLabel(kSleepScreens[index]) : ""};
    case kBooks:
      return {.label = index < chosen.books.size() ? std::string(BookLabel(chosen.books[index])) : std::string()};
    case kContents:
      return {.label = owner_.MenuEntryLabel(index), .indent = owner_.MenuEntryDepth(index)};
    default:
      break;
  }
  return {};
}

std::string_view BookMenu::MenuVerb(std::uint16_t list) const {
  switch (list) {
    case kTop:
    case kFont:
    case kBooks:
      return "Open";
    case kContents:
      return "Go";
    default:
      return "Choose";
  }
}

MenuItem BookMenu::MenuItemAt(std::uint16_t list, std::size_t index) const {
  const Chosen chosen = owner_.MenuChosen();
  switch (list) {
    case kTop:
      switch (TopItemAt(index)) {
        case TopItem::kFont:
          return {.kind = MenuItem::Kind::kList, .list = kFont, .second = true};
        case TopItem::kAlignment:
          return {.kind = MenuItem::Kind::kList, .list = kLines, .second = true};
        case TopItem::kSleep:
          return {.kind = MenuItem::Kind::kList, .list = kSleep, .second = true};
        case TopItem::kLight:
          return {.kind = MenuItem::Kind::kAction, .second = true};
        case TopItem::kBooks:
          return {.kind = MenuItem::Kind::kList, .list = kBooks};
        case TopItem::kContents:
          return {.kind = MenuItem::Kind::kList, .list = kContents};
      }
      return {};
    case kFont:
      return {.kind = MenuItem::Kind::kList,
              .list = static_cast<std::uint16_t>(index == 0 ? kSize : kTypeface),
              .second = true};
    case kSize:
      return {.kind = MenuItem::Kind::kOption,
              .current = index < chosen.sizes.size() && chosen.sizes[index] == chosen.size};
    case kTypeface:
      return {.kind = MenuItem::Kind::kOption, .current = KindAt(index) == chosen.kind};
    case kLines:
      return {.kind = MenuItem::Kind::kOption,
              .current = index < kJustifications.size() && kJustifications[index] == chosen.justification};
    case kSleep:
      return {.kind = MenuItem::Kind::kOption,
              .current = index < kSleepScreens.size() && kSleepScreens[index] == chosen.sleepScreen};
    case kBooks:
      return {.kind = MenuItem::Kind::kOption, .current = index == chosen.book};
    case kContents:
      return {.kind = MenuItem::Kind::kOption, .current = index == chosen.entry};
    default:
      break;
  }
  return {};
}

std::string_view BookMenu::MenuSample(std::uint16_t list) const { return list == kSize ? kSizeSample : ""; }

MenuAfter BookMenu::MenuChoose(std::uint16_t list, std::size_t index) {
  // An index that the list does not have chooses what is in force.
  const Chosen chosen = owner_.MenuChosen();
  switch (list) {
    case kTop:
      // Light is the top list's only action.
      if (TopItemAt(index) == TopItem::kLight) {
        OpenLight();
      }
      return MenuAfter::kStay;
    case kSize:
      // The list stays, drawn in the size chosen, so that the reader sees
      // its sample in that size and can try another.
      owner_.MenuChooseSize(index < chosen.sizes.size() ? chosen.sizes[index] : chosen.size);
      return MenuAfter::kStay;
    case kTypeface:
      // Where the image has no face of that kind, the list stays.
      return owner_.MenuChooseKind(KindAt(index)) ? MenuAfter::kUp : MenuAfter::kStay;
    case kLines:
      owner_.MenuChooseJustification(index < kJustifications.size() ? kJustifications[index] : chosen.justification);
      return MenuAfter::kUp;
    case kSleep:
      owner_.MenuChooseSleepScreen(index < kSleepScreens.size() ? kSleepScreens[index] : chosen.sleepScreen);
      return MenuAfter::kUp;
    case kBooks:
      owner_.MenuChooseBook(index);
      return MenuAfter::kClose;
    case kContents:
      return owner_.MenuChooseEntry(index) ? MenuAfter::kClose : MenuAfter::kStay;
    default:
      break;
  }
  return MenuAfter::kStay;
}

BookMenu::TopItem BookMenu::TopItemAt(std::size_t index) const noexcept {
  constexpr std::array<TopItem, 6> kItems = {TopItem::kContents, TopItem::kFont,  TopItem::kAlignment,
                                             TopItem::kSleep,    TopItem::kLight, TopItem::kBooks};
  for (const TopItem item : kItems) {
    if ((item == TopItem::kContents && !hasContents_) || (item == TopItem::kLight && light_ == nullptr)) {
      continue;
    }
    if (index == 0) {
      return item;
    }
    --index;
  }
  return kItems.back();
}

// ---- The light's page ----

void BookMenu::OpenLight() noexcept {
  // The slider starts where the light is now, which the T5's key may have
  // changed.
  lightSlider_[0].value = light_ != nullptr ? core::LightPosition(light_->Level()) : 0;
  lightPage_ = ControlPage(lightSlider_);
  lightOpen_ = true;
  lightShown_ = false;
  lightHeldChange_ = false;
}

ControlPage::Result BookMenu::LightEvent(const core::InputEvent& event, Action action, bool tap) noexcept {
  ControlPage::Result result = ControlPage::Result::kNothing;
  // Whether a finger let the slider go.
  bool released = false;
  if (core::IsFinger(event.kind)) {
    constexpr std::int32_t kWhole = 1000;
    const std::int32_t x = event.across * std::int32_t{pageWidth_} / kWhole;
    const std::int32_t y = event.down * std::int32_t{pageHeight_} / kWhole;
    const bool held = lightPage_.Held().has_value();
    result = lightPage_.Finger(event, x, y, lightSpots_);
    if (tap && event.kind == core::InputEventKind::kTouch && lightPage_.Held()) {
      // A lift where the finger landed changes nothing more.
      core::InputEvent lift = event;
      lift.kind = core::InputEventKind::kTouchLift;
      static_cast<void>(lightPage_.Finger(lift, x, y, lightSpots_));
      released = true;
    } else {
      released = held && !lightPage_.Held();
    }
  } else {
    result = lightPage_.Act(action);
  }
  const std::uint8_t position = static_cast<std::uint8_t>(lightSlider_[0].value);
  if (result == ControlPage::Result::kChanged && light_ != nullptr) {
    light_->Set(core::LightAt(position));
  }
  const bool byButton = !core::IsFinger(event.kind) && result == ControlPage::Result::kChanged;
  if (byButton || released) {
    // The settings keep where the reader left the light, even over settings
    // that the viewer could not read.
    owner_.MenuKeepLight(position);
    LogLine line;
    line.Text("book: light set to ").Number(position).Text(byButton ? " by a button" : " by a finger");
    stream_.SendText(line.View());
  }
  return result;
}

void BookMenu::TakeLight(const core::InputEvent& event) noexcept {
  if (core::IsFinger(event.kind) && !touched_) {
    // The title bar gains Back.
    touched_ = true;
    lightHeldChange_ = true;
  }
  const ControlPage::Result result = LightEvent(event, ActionOf(event), false);
  if (result == ControlPage::Result::kLeft) {
    lightOpen_ = false;
    dirty_ = true;
    return;
  }
  if (result != ControlPage::Result::kNothing) {
    lightHeldChange_ = true;
  }
  if (!lightPage_.Held()) {
    dirty_ = dirty_ || lightHeldChange_;
    lightHeldChange_ = false;
  }
}

}  // namespace bn::reader
