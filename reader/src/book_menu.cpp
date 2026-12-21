#include "reader/book_menu.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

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

// The ways to justify lines, in the order that the Text page's Alignment goes
// through them, and the name of each.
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

// The vibration's choices, in the order the menu lists them: on, then off.
constexpr std::array<const char*, 2> kVibrationLabels = {"On", "Off"};

const char* VibrationLabel(bool on) noexcept { return on ? kVibrationLabels[0] : kVibrationLabels[1]; }

// The kind of face that the Text page's Typeface chooses with its value
// `index`, where the image has both.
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

// The name of the size at `index` of `count`, or its number from 1 and how many
// there are.
std::string SizeLabel(std::size_t index, std::size_t count) {
  if (index >= count) {
    return {};
  }
  return count <= kSizeNames.size() ? std::string(kSizeNames[count - 1][index])
                                    : std::to_string(index + 1) + " of " + std::to_string(count);
}

// The position of `justification` among kJustifications.
std::size_t JustificationIndex(layout::Justification justification) noexcept {
  const auto at = static_cast<std::size_t>(std::ranges::find(kJustifications, justification) - kJustifications.begin());
  return at < kJustifications.size() ? at : 0;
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

// The sample that the Text page shows below its controls, in what they choose:
// the start of Herman Melville's Moby-Dick (1851), which is in the public
// domain. Its dashes are em dashes, U+2014.
constexpr std::string_view kTextSample =
    "Call me Ishmael. Some years ago\xE2\x80\x94"
    "never mind how long precisely\xE2\x80\x94"
    "having little or no money in my purse, and nothing particular to interest me on shore, I thought I would "
    "sail about a little and see the watery part of the world. It is a way I have of driving off the spleen, "
    "and regulating the circulation.";

}  // namespace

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
  lightLevel_ = light_ != nullptr ? light_->Level() : 0;
  menu_.Open(kTop);
  page_ = Page::kNone;
  spots_ = {};
}

BookMenu::Took BookMenu::Take(const BookPress& press) noexcept {
  // What the reader chose before this press, with an event that came while the
  // panel refreshed.
  Apply();
  if (press.bezelTap) {
    return Took::kNothing;  // A queued bezel tap has already reached the menu.
  }
  if (press.swipe == Swipe::kRight && page_ != Page::kNone && pageSpots_.back) {
    LogTouch(stream_, press, "in the menu", TapName(MenuTap::Kind::kBack));
    page_ = Page::kNone;
    return Took::kChanged;
  }
  if (press.swipe != Swipe::kNone && (press.action == Action::kMenu || page_ != Page::kNone)) {
    // A swipe that opened the menu cannot also turn it. A queued list
    // swipe cannot act on a control that has since replaced the list.
    LogTouch(stream_, press, "in the menu", TapName(MenuTap::Kind::kNothing));
    return Took::kNothing;
  }
  if (page_ != Page::kNone) {
    // A touch from the presses that waited is a tap: the finger has lifted
    // since, and its moves are gone.
    const core::InputEvent event = {.timeUs = press.press.atUs,
                                    .button = press.press.button,
                                    .kind = press.touch ? core::InputEventKind::kTouch : core::InputEventKind::kPress,
                                    .across = press.across,
                                    .down = press.down};
    const ControlPage::Result result = PageEvent(event, press.action, true);
    // A page of more than one control has a mark, which shows from now on.
    const bool shown = !press.touch && !marked_ && controlPage_.Controls().size() > 1;
    marked_ = marked_ || !press.touch;
    Apply();
    if (result == ControlPage::Result::kLeft) {
      page_ = Page::kNone;
    }
    return result != ControlPage::Result::kNothing || shown ? Took::kChanged : Took::kNothing;
  }
  Menu::Result result = Menu::Result::kNothing;
  if (press.touch) {
    const MenuTap tap = press.swipe == Swipe::kNone ? TapAt(press.across, press.down) : spots_.ForSwipe(press.swipe);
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

void BookMenu::Draw(MenuDrawer& drawer, GlyphPanel& panel, std::uint16_t margin,
                    const ScreenText::PageSetter& page) noexcept {
  Apply();
  SyncLight();
  pageWidth_ = panel.PageWidth();
  pageHeight_ = panel.PageHeight();
  dirty_ = false;
  MenuDrawer::Frame frame{.touch = touched_, .hints = buttonRow_, .mark = marked_};
  if (page_ == Page::kNone) {
    spots_ = drawer.Draw(menu_, panel, margin, frame);
    menu_.UseRoom(spots_.room);
    return;
  }
  std::array<MenuText, kTextRows> texts;
  std::array<MenuDrawer::Row, kTextRows> rows;
  const std::size_t count = ShownCount();
  for (std::size_t index = 0; index < count; ++index) {
    texts[index] = ShownText(index);
    rows[index] = {.label = texts[index].label,
                   .second = texts[index].second,
                   .value = texts[index].value,
                   .control = controls_[index]};
  }
  MenuDrawer::Hints hints = MenuDrawer::kControlHints;
  TextSample sample;
  if (page_ == Page::kText) {
    hints[0] = "Done";
    sample = {.text = kTextSample, .page = page, .margin = controls_[kMarginRow].value};
  }
  if (count == 1) {
    // There is no other control to mark.
    hints[1] = {};
    frame.mark = false;
  }
  pageSpots_ = drawer.DrawRows(ShownTitle(), std::span(rows).first(count), controlPage_.Mark(), panel, margin, frame,
                               hints, sample);
}

void BookMenu::LogShown() noexcept {
  LogLine line;
  switch (page_) {
    case Page::kText:
      line.Text("book: menu: Text: ")
          .Text(TypefaceName())
          .Text(", ")
          .Text(SizeName())
          .Text(", ")
          .Text(AlignmentName())
          .Text(", margin ")
          .Number(controls_[kMarginRow].value)
          .Text(" px")
          .Text(", the mark on ")
          .Number(controlPage_.Mark() + 1);
      stream_.SendText(line.View());
      return;
    case Page::kLight:
      line.Text("book: menu: Light, at ").Number(LightAt());
      if (controlPage_.Controls().size() == kLightRows) {
        line.Text(", warmth ").Number(WarmthAt());
      }
      stream_.SendText(line.View());
      return;
    case Page::kNone:
      break;
  }
  line.Text("book: menu: ")
      .Text(MenuTitle(menu_.List()))
      .Text(", ")
      .Count(MenuCount(menu_.List()), " item", " items")
      .Text(", the mark on ")
      .Number(menu_.Mark() + 1);
  stream_.SendText(line.View());
}

std::string BookMenu::ShownTitle() const {
  switch (page_) {
    case Page::kText:
      return "Text";
    case Page::kLight:
      return "Light";
    case Page::kNone:
      break;
  }
  return MenuTitle(menu_.List());
}

std::size_t BookMenu::ShownCount() const {
  return page_ == Page::kNone ? MenuCount(menu_.List()) : controlPage_.Controls().size();
}

MenuText BookMenu::ShownText(std::size_t index) const {
  switch (page_) {
    case Page::kText:
      switch (index) {
        case kTypefaceRow:
          return {.label = "Typeface",
                  .second = controls_[kTypefaceRow].most == 0 ? "The only one on this device" : "",
                  .value = TypefaceName()};
        case kSizeRow:
          return {.label = "Size", .value = SizeName()};
        case kAlignmentRow:
          return {.label = "Alignment", .value = AlignmentName()};
        case kMarginRow:
          return {.label = "Margins", .value = std::to_string(controls_[kMarginRow].value) + " px"};
        default:
          break;
      }
      return {};
    case Page::kLight:
      if (index == kWarmthRow) {
        return {.label = "Warmth", .value = std::to_string(WarmthAt())};
      }
      return {.label = "Brightness", .value = std::to_string(LightAt())};
    case Page::kNone:
      break;
  }
  return MenuTextAt(menu_.List(), index);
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
    case kSleep:
      return "Sleep screen";
    case kVibration:
      return "Vibration";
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
      return std::size_t{3} + (hasContents_ ? 1 : 0) + (light_ != nullptr ? 2 : 0) + (haptics_ != nullptr ? 1 : 0) +
             (offerSleep_ ? 1 : 0);
    case kSleep:
      return kSleepScreens.size();
    case kVibration:
      return kVibrationLabels.size();
    case kContents:
      return owner_.MenuChosen().entries;
    default:
      break;
  }
  return 0;
}

MenuText BookMenu::MenuTextAt(std::uint16_t list, std::size_t index) const {
  const Chosen chosen = owner_.MenuChosen();
  switch (list) {
    case kTop:
      switch (TopItemAt(index)) {
        case TopItem::kText: {
          // The typeface, the size and the alignment in force.
          const std::size_t count = chosen.sizes.size();
          const std::string size = Lower(SizeLabel(SizeIndex(chosen.sizes, chosen.size), count));
          const std::string kind = chosen.kind == draw::FaceRole::kSans ? "Sans" : "Serif";
          return {.label = "Text",
                  .second = kind + (count <= kSizeNames.size() ? ", " : ", size ") + size + ", " +
                            Lower(kJustificationLabels[JustificationIndex(chosen.justification)]),
                  .value = kOpens};
        }
        case TopItem::kSleep:
          return {.label = "Sleep screen", .second = SleepScreenLabel(chosen.sleepScreen), .value = kOpens};
        case TopItem::kLight:
          return {.label = "Light", .second = std::to_string(chosen.LightPosition(lightLevel_)), .value = kOpens};
        case TopItem::kToggleLight:
          return {.label = lightLevel_ == 0 ? "Turn light on" : "Turn light off"};
        case TopItem::kVibration:
          return {
              .label = "Vibration", .second = VibrationLabel(haptics_ != nullptr && haptics_->On()), .value = kOpens};
        case TopItem::kSleepNow:
          return {.label = "Sleep", .second = "On battery only"};
        case TopItem::kBooks:
          return {.label = "Books", .value = kOpens};
        case TopItem::kContents:
          return {.label = "Contents", .value = kOpens};
      }
      return {};
    case kSleep:
      return {.label = index < kSleepScreens.size() ? SleepScreenLabel(kSleepScreens[index]) : ""};
    case kVibration:
      return {.label = index < kVibrationLabels.size() ? kVibrationLabels[index] : ""};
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
        case TopItem::kText:
        case TopItem::kLight:
        case TopItem::kSleepNow:
          return {.kind = MenuItem::Kind::kAction, .second = true};
        case TopItem::kSleep:
          return {.kind = MenuItem::Kind::kList, .list = kSleep, .second = true};
        case TopItem::kVibration:
          return {.kind = MenuItem::Kind::kList, .list = kVibration, .second = true};
        case TopItem::kToggleLight:
        case TopItem::kBooks:
          return {.kind = MenuItem::Kind::kAction};
        case TopItem::kContents:
          return {.kind = MenuItem::Kind::kList, .list = kContents};
      }
      return {};
    case kSleep:
      return {.kind = MenuItem::Kind::kOption,
              .current = index < kSleepScreens.size() && kSleepScreens[index] == chosen.sleepScreen};
    case kVibration:
      return {.kind = MenuItem::Kind::kOption,
              .current = haptics_ != nullptr && index < kVibrationLabels.size() && (index == 0) == haptics_->On()};
    case kContents:
      return {.kind = MenuItem::Kind::kOption, .current = index == chosen.entry};
    default:
      break;
  }
  return {};
}

MenuAfter BookMenu::MenuChoose(std::uint16_t list, std::size_t index) {
  // An index that the list does not have chooses what is in force.
  const Chosen chosen = owner_.MenuChosen();
  switch (list) {
    case kTop: {
      const TopItem item = TopItemAt(index);
      if (item == TopItem::kToggleLight && light_ != nullptr) {
        const bool wasOn = light_->Level() != 0;
        const std::uint16_t level = light_->Toggle();
        if ((level != 0) != wasOn) {
          owner_.MenuKeepLightSwitch(level);
        }
        return MenuAfter::kClose;
      }
      if (item == TopItem::kSleepNow) {
        sleepRequested_ = true;
        return MenuAfter::kClose;
      }
      if (item == TopItem::kBooks) {
        owner_.MenuBooks();
        return MenuAfter::kClose;
      }
      if (item == TopItem::kText) {
        ReadText();
        OpenPage(Page::kText, kTextRows);
      } else if (item == TopItem::kLight) {
        ReadLight();
        // Warmth only where the light has two colors.
        OpenPage(Page::kLight, light_ != nullptr && light_->HasWarmth() ? std::size_t{kLightRows} : std::size_t{1});
      }
      return MenuAfter::kStay;
    }
    case kSleep:
      owner_.MenuChooseSleepScreen(index < kSleepScreens.size() ? kSleepScreens[index] : chosen.sleepScreen);
      return MenuAfter::kUp;
    case kVibration:
      if (haptics_ != nullptr) {
        const bool on = index < kVibrationLabels.size() ? index == 0 : haptics_->On();
        haptics_->SetOn(on);
        owner_.MenuKeepVibration(on);
      }
      return MenuAfter::kUp;
    case kContents:
      return owner_.MenuChooseEntry(index) ? MenuAfter::kClose : MenuAfter::kStay;
    default:
      break;
  }
  return MenuAfter::kStay;
}

BookMenu::TopItem BookMenu::TopItemAt(std::size_t index) const noexcept {
  constexpr std::array<TopItem, 8> kItems = {TopItem::kContents, TopItem::kText,        TopItem::kSleep,
                                             TopItem::kLight,    TopItem::kToggleLight, TopItem::kVibration,
                                             TopItem::kBooks,    TopItem::kSleepNow};
  for (const TopItem item : kItems) {
    if ((item == TopItem::kContents && !hasContents_) ||
        ((item == TopItem::kLight || item == TopItem::kToggleLight) && light_ == nullptr) ||
        (item == TopItem::kVibration && haptics_ == nullptr) || (item == TopItem::kSleepNow && !offerSleep_)) {
      continue;
    }
    if (index == 0) {
      return item;
    }
    --index;
  }
  return TopItem::kBooks;
}

// ---- The pages of controls ----

void BookMenu::OpenPage(Page page, std::size_t count) noexcept {
  controlPage_ = ControlPage(std::span(controls_).first(count),
                             buttonRow_ ? ControlPage::Select::kNext : ControlPage::Select::kChange);
  page_ = page;
  pageShown_ = false;
  pageHeldChange_ = false;
}

void BookMenu::ReadText() noexcept {
  const Chosen chosen = owner_.MenuChosen();
  // Where the image has one kind of face only, there is nothing to choose.
  const bool both = owner_.MenuHasKind(draw::FaceRole::kSerif) && owner_.MenuHasKind(draw::FaceRole::kSans);
  const auto option = [](std::size_t value, std::size_t choices) {
    return Control{.value = static_cast<std::uint16_t>(value),
                   .most = static_cast<std::uint16_t>(std::max<std::size_t>(choices, 1) - 1),
                   .kind = Control::Kind::kOption};
  };
  controls_[kTypefaceRow] = option(both && chosen.kind == KindAt(1) ? 1 : 0, both ? 2 : 1);
  controls_[kSizeRow] = option(SizeIndex(chosen.sizes, chosen.size), chosen.sizes.size());
  controls_[kSizeRow].kind = Control::Kind::kSlider;
  controls_[kAlignmentRow] = option(JustificationIndex(chosen.justification), kJustifications.size());
  controls_[kMarginRow] = {.value = chosen.margin, .most = chosen.mostMargin};
}

void BookMenu::SyncLight() noexcept {
  if (light_ == nullptr || (page_ != Page::kLight && (page_ != Page::kNone || menu_.List() != kTop))) {
    return;
  }
  const auto level = light_->Level();
  if (level != lightLevel_) {
    lightLevel_ = level;
    if (page_ == Page::kLight) {
      controls_[kBrightnessRow].value = owner_.MenuChosen().LightPosition(level);
    }
    dirty_ = true;
  }
}

void BookMenu::ReadLight() noexcept {
  static_assert(std::to_underlying(kLightRows) <= std::to_underlying(kTextRows),
                "the light's page uses the first of the menu's controls");
  // The shortcut can switch the light off without moving its saved position.
  lightLevel_ = light_ != nullptr ? light_->Level() : 0;
  controls_[kBrightnessRow] = {
      .value = owner_.MenuChosen().LightPosition(lightLevel_), .most = core::kLightMost, .step = 5};
  controls_[kWarmthRow] = {
      .value = light_ != nullptr ? light_->Warmth() : std::uint8_t{0}, .most = core::kWarmthMost, .step = 5};
}

std::string BookMenu::TypefaceName() const {
  const draw::FaceRole kind =
      controls_[kTypefaceRow].most == 0 ? owner_.MenuChosen().kind : KindAt(controls_[kTypefaceRow].value);
  return kind == draw::FaceRole::kSans ? "Sans" : "Serif";
}

std::string BookMenu::SizeName() const {
  return SizeLabel(controls_[kSizeRow].value, std::size_t{controls_[kSizeRow].most} + 1);
}

std::string BookMenu::AlignmentName() const { return kJustificationLabels[controls_[kAlignmentRow].value]; }

void BookMenu::Apply() noexcept {
  if (std::ranges::none_of(textChosen_, std::identity())) {
    return;
  }
  const std::array<bool, kTextRows> changed = textChosen_;
  textChosen_ = {};
  // The size before the typeface, which may come in other sizes.
  const std::span<const std::uint16_t> sizes = owner_.MenuChosen().sizes;
  const std::size_t size = controls_[kSizeRow].value;
  if (changed[kSizeRow] && size < sizes.size()) {
    owner_.MenuChooseSize(sizes[size]);
  }
  if (changed[kTypefaceRow]) {
    static_cast<void>(owner_.MenuChooseKind(KindAt(controls_[kTypefaceRow].value)));
  }
  if (changed[kAlignmentRow]) {
    owner_.MenuChooseJustification(kJustifications[controls_[kAlignmentRow].value]);
  }
  if (changed[kMarginRow]) {
    owner_.MenuChooseMargin(controls_[kMarginRow].value);
  }
  if (page_ == Page::kText && !controlPage_.Held()) {
    // What the owner made of it.
    ReadText();
  }
}

ControlPage::Result BookMenu::PageEvent(const core::InputEvent& event, Action action, bool tap) noexcept {
  SyncLight();
  ControlPage::Result result = ControlPage::Result::kNothing;
  // Whether a finger let a slider go.
  bool released = false;
  // A button can move the mark while a finger holds another slider. Keep
  // the row from before Finger() releases it on a lift.
  const auto held = controlPage_.Held();
  const bool byFinger = core::IsFinger(event.kind);
  const bool dragging = byFinger && event.kind != core::InputEventKind::kTouch;
  if (byFinger) {
    constexpr std::int32_t kWhole = 1000;
    const std::int32_t x = event.across * std::int32_t{pageWidth_} / kWhole;
    const std::int32_t y = event.down * std::int32_t{pageHeight_} / kWhole;
    result = controlPage_.Finger(event, x, y, pageSpots_);
    if (tap && event.kind == core::InputEventKind::kTouch && controlPage_.Held()) {
      // A lift where the finger landed changes nothing more.
      core::InputEvent lift = event;
      lift.kind = core::InputEventKind::kTouchLift;
      static_cast<void>(controlPage_.Finger(lift, x, y, pageSpots_));
      released = true;
    } else {
      released = held && !controlPage_.Held();
    }
  } else {
    result = controlPage_.Act(action);
  }
  if (page_ == Page::kLight) {
    SetLight(result, byFinger, released, dragging && held ? *held : controlPage_.Mark());
  } else if (result == ControlPage::Result::kChanged) {
    textChosen_[controlPage_.Mark()] = true;
  }
  return result;
}

void BookMenu::SetLight(ControlPage::Result result, bool byFinger, bool released, std::size_t row) noexcept {
  const bool warmth = row == kWarmthRow;
  const std::uint8_t value = warmth ? WarmthAt() : LightAt();
  if (result == ControlPage::Result::kChanged && light_ != nullptr) {
    if (warmth) {
      light_->SetWarmth(value);
    } else {
      lightLevel_ = core::LightAt(value);
      light_->Set(lightLevel_);
    }
  }
  // A tap on minus or plus completes on landing. Only a drag needs to
  // wait for the finger to lift before saving its value.
  if (released || (result == ControlPage::Result::kChanged && (!byFinger || !controlPage_.Held()))) {
    // The settings keep where the reader left the light, even over settings
    // that the viewer could not read.
    if (warmth) {
      owner_.MenuKeepWarmth(value);
    } else {
      owner_.MenuKeepLight(value);
    }
    LogLine line;
    line.Text(warmth ? "book: warmth set to " : "book: light set to ")
        .Number(value)
        .Text(byFinger ? " by a finger" : " by a button");
    stream_.SendText(line.View());
  }
}

void BookMenu::TakeEvent(const core::InputEvent& event) noexcept {
  const Action action = ActionOf(event);
  // A page of more than one control has a mark, which a touch hides and a
  // button's press shows; and the title bar has Back once a finger has come.
  const bool marks = controlPage_.Controls().size() > 1;
  if (core::IsFinger(event.kind)) {
    pageHeldChange_ = pageHeldChange_ || !touched_ || (marks && marked_);
    NoteTouch();
  } else if (action != Action::kNone) {
    pageHeldChange_ = pageHeldChange_ || (marks && !marked_);
    marked_ = true;
  }
  const ControlPage::Result result = PageEvent(event, action, false);
  if (result == ControlPage::Result::kLeft) {
    page_ = Page::kNone;
    dirty_ = true;
    return;
  }
  if (result != ControlPage::Result::kNothing) {
    pageHeldChange_ = true;
  }
  if (!controlPage_.Held()) {
    dirty_ = dirty_ || pageHeldChange_;
    pageHeldChange_ = false;
  }
}

}  // namespace bn::reader
