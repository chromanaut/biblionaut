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

#include "core/input.h"
#include "core/log_line.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "layout/reading_choices.h"
#include "settings/about.h"
#include "settings/device_menu.h"
#include "settings/device_settings.h"
#include "ui/actions.h"
#include "ui/control_menu.h"
#include "ui/control_session.h"
#include "ui/controls.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"

namespace bn::reader {

namespace {

// The ways to justify lines, in the order that the Text page's Alignment goes
// through them, and the name of each.
constexpr std::array<layout::Justification, 3> kJustifications = {
    layout::Justification::kRagged, layout::Justification::kAsTheBook, layout::Justification::kJustified};
constexpr std::array<const char*, 3> kJustificationLabels = {"Left", "As in the book", "Justified"};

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

std::size_t SizeCount(const BookMenu::Chosen& chosen) noexcept {
  const auto range = chosen.bodySizes;
  return range.Valid() ? std::size_t{range.last} - range.first + 1 : chosen.sizes.size();
}

// The caller checks the index against SizeCount first.
std::uint16_t SizeAt(const BookMenu::Chosen& chosen, std::size_t index) noexcept {
  return chosen.bodySizes.Valid() ? static_cast<std::uint16_t>(chosen.bodySizes.first + index) : chosen.sizes[index];
}

std::string SizeLabel(const BookMenu::Chosen& chosen, std::size_t index) {
  const auto count = SizeCount(chosen);
  if (index >= count) {
    return {};
  }
  if (chosen.bodySizes.Valid()) {
    return std::to_string(SizeAt(chosen, index)) + " px";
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

// Position of the effective body size in the slider.
std::size_t SizeIndex(const BookMenu::Chosen& chosen) noexcept {
  const auto range = chosen.bodySizes;
  if (range.Valid()) {
    return static_cast<std::size_t>(std::clamp(chosen.size, range.first, range.last) - range.first);
  }
  const auto sizes = chosen.sizes;
  const auto size = chosen.size;
  std::size_t nearest = 0;
  for (std::size_t index = 1; index < sizes.size(); ++index) {
    if (std::abs(int{sizes[index]} - int{size}) < std::abs(int{sizes[nearest]} - int{size})) {
      nearest = index;
    }
  }
  return nearest;
}

// A paragraph covered by the runtime trial's small character set.
constexpr std::string_view kRuntimeSample =
    "The office was still dark when the first flight came in. A soft wind ruffled the flags on the roof.";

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

BookMenu::BookMenu(Owner& owner, DeviceSettings& device, core::TraceStream& stream) noexcept
    : owner_(owner), stream_(stream), deviceMenu_(device, menu_.Page(), stream) {}

void BookMenu::Open(std::span<const Footnote> footnotes, bool notesOnly) noexcept {
  footnotes_ = footnotes;
  chosenFootnote_.reset();
  hasContents_ = owner_.MenuChosen().entries > 0;
  hasDaily_ = owner_.MenuDay(0).number != 0;
  deviceMenu_.Open();
  static_cast<void>(deviceMenu_.SyncLight());
  license_.Follow(std::nullopt, false);
  menu_.Open(notesOnly ? kFootnotes : kTop);
}

BookMenu::Took BookMenu::Take(const ui::ScreenPress& press) noexcept {
  // What the reader chose before this press, with an event that came while the
  // panel refreshed.
  Apply();
  if (press.bezelTap) {
    return Took::kNothing;  // A queued bezel tap has already reached the menu.
  }
  if (AtEnd()) {
    return TakeAtEnd(press);
  }
  const bool swiped = press.swipe != ui::Swipe::kNone;
  if (menu_.PageOpen()) {
    SyncLight();
    const ui::Menu::Result result = menu_.Take(press);
    if (swiped) {
      ui::LogTouch(stream_, "book", press, "in the menu",
                   TapName(result == ui::Menu::Result::kLeft ? ui::MenuTap::Kind::kBack : ui::MenuTap::Kind::kNothing));
    }
    Apply();
    return TookOf(result);
  }
  if (swiped && press.action == ui::Action::kMenu) {
    // A swipe that opened the menu cannot also turn it.
    ui::LogTouch(stream_, "book", press, "in the menu", TapName(ui::MenuTap::Kind::kNothing));
    return Took::kNothing;
  }
  if (press.touch) {
    const ui::MenuTap tap = menu_.Lists().TapOf(press);
    ui::LogTouch(stream_, "book", press, "in the menu", TapName(tap.kind),
                 tap.kind == ui::MenuTap::Kind::kItem ? tap.index + 1 : 0);
  }
  const bool hadDaily = hasDaily_;
  const auto result = menu_.Take(press);
  if (hasDaily_ && !hadDaily) {
    // Setting the clock added Daily reading above Date and time, the last row,
    // which keeps the mark.
    menu_.Lists().TheMenu().MarkAt(MenuCount(kTop) - 1);
  }
  if (result == ui::Menu::Result::kEntered) {
    resetResult_ = ResetResult::kNone;
    deviceMenu_.Entered(TheMenu().List());
  }
  license_.Follow(IsOpen() ? std::optional(TheMenu().List()) : std::nullopt, result == ui::Menu::Result::kEntered);
  return TookOf(result);
}

BookMenu::Took BookMenu::TookOf(ui::Menu::Result result) noexcept {
  switch (result) {
    case ui::Menu::Result::kNothing:
      break;
    case ui::Menu::Result::kMoved:
    case ui::Menu::Result::kEntered:
    case ui::Menu::Result::kLeft:
    case ui::Menu::Result::kChosen:
      return Took::kChanged;
    case ui::Menu::Result::kClosed:
      return Took::kClosed;
  }
  return Took::kNothing;
}

void BookMenu::Draw(ui::MenuDrawer& drawer, ui::GlyphPanel& panel, std::uint16_t margin,
                    const ui::ScreenText::PageSetter& page) noexcept {
  Apply();
  SyncLight();
  ui::TextSample sample;
  if (TextOpen()) {
    const auto text = owner_.MenuChosen().bodySizes.Valid() ? kRuntimeSample : kTextSample;
    sample = {.text = text, .page = page, .margin = menu_.Page().ValueAt(kMarginRow)};
  }
  if (!menu_.PageOpen() && license_.Has(TheMenu().List())) {
    license_.Prepare(drawer, panel, margin, menu_.Lists().ListFrame());
  }
  menu_.Draw(drawer, panel, margin, sample);
}

void BookMenu::LogShown() noexcept {
  core::LogLine line;
  if (TextOpen()) {
    line.Text("book: menu: Text: ")
        .Text(TypefaceName())
        .Text(", ")
        .Text(SizeName())
        .Text(", ")
        .Text(AlignmentName())
        .Text(", margin ")
        .Number(menu_.Page().ValueAt(kMarginRow))
        .Text(" px")
        .Text(", the mark on ")
        .Number(menu_.Page().Mark() + 1);
    stream_.SendText(line.View());
    return;
  }
  if (LightOpen()) {
    line.Text("book: menu: ");
    deviceMenu_.AddLight(line);
    stream_.SendText(line.View());
    return;
  }
  if (license_.Has(TheMenu().List())) {
    line.Text("book: menu: ");
    license_.AddShown(line, TheMenu().ShownPage().first);
    stream_.SendText(line.View());
    return;
  }
  line.Text("book: menu: ")
      .Text(ShownTitle())
      .Text(", ")
      .Count(ShownCount(), " item", " items")
      .Text(", the mark on ")
      .Number(TheMenu().Mark() + 1);
  stream_.SendText(line.View());
}

const char* BookMenu::TapName(ui::MenuTap::Kind kind) noexcept {
  switch (kind) {
    case ui::MenuTap::Kind::kNothing:
      return "nothing";
    case ui::MenuTap::Kind::kItem:
      return "item";
    case ui::MenuTap::Kind::kBack:
      return "back";
    case ui::MenuTap::Kind::kEarlier:
      return "previous items";
    case ui::MenuTap::Kind::kLater:
      return "next items";
    case ui::MenuTap::Kind::kTab:
      return "tab";
    case ui::MenuTap::Kind::kDetail:
      return "detail";
  }
  return "?";
}

// ---- What the lists hold ----

std::string BookMenu::MenuTitle(std::uint16_t list) const {
  if (DeviceMenu::Has(list)) {
    return deviceMenu_.Title(list);
  }
  if (IsStatsList(list)) {
    return StatsTitle(list);
  }
  if (license_.Has(list)) {
    return std::string(license_.Title());
  }
  switch (list) {
    case kTop:
      return "Menu";
    case kFootnotes:
      return "Footnotes";
    case kContents:
      return "Contents";
    case kAbout:
      return "About";
    case kEnd:
      return EndTitle();
    default:
      break;
  }
  return {};
}

std::size_t BookMenu::MenuCount(std::uint16_t list) const {
  if (DeviceMenu::Has(list)) {
    return deviceMenu_.Count(list);
  }
  if (IsStatsList(list)) {
    return StatsCount(list);
  }
  if (license_.Has(list)) {
    return license_.Lines();
  }
  switch (list) {
    case kTop:
      // Text, Reading statistics, About and Books, plus the optional items.
      return std::size_t{4} + (footnotes_.empty() ? 0 : 1) + (hasContents_ ? 1 : 0) + (hasDaily_ ? 1 : 0) +
             deviceMenu_.Count(DeviceMenu::kSettings) + (offerSleep_ ? 1 : 0);
    case kFootnotes:
      return footnotes_.size();
    case kContents:
      return owner_.MenuChosen().entries;
    case kAbout:
      return AboutCount(aboutDevice_);
    case kEnd:
      return kEndRows;
    default:
      break;
  }
  return 0;
}

ui::MenuText BookMenu::MenuTextAt(std::uint16_t list, std::size_t index) const {
  if (DeviceMenu::Has(list)) {
    return deviceMenu_.TextAt(list, index);
  }
  if (IsStatsList(list)) {
    return StatsTextAt(list, index);
  }
  switch (list) {
    case kTop: {
      const TopRow row = TopRowAt(index);
      switch (row.item) {
        case TopItem::kText: {
          const Chosen chosen = owner_.MenuChosen();
          // The typeface, the size and the alignment in force.
          const bool numbered = !chosen.bodySizes.Valid() && chosen.sizes.size() > kSizeNames.size();
          const std::string size = Lower(SizeLabel(chosen, SizeIndex(chosen)));
          const std::string kind = FamilyLabel(chosen.family);
          return {.label = "Text",
                  .value = kind + (numbered ? ", size " : ", ") + size + ", " +
                           Lower(kJustificationLabels[JustificationIndex(chosen.justification)]),
                  .opens = true};
        }
        case TopItem::kSetting:
          return deviceMenu_.TextAt(DeviceMenu::kSettings, row.setting);
        case TopItem::kSleepNow:
          return {.label = "Sleep", .value = "On battery only"};
        case TopItem::kDaily:
          return {.label = StatsTitle(kDaily), .opens = true};
        case TopItem::kStatistics:
          return {.label = StatsTitle(kStatistics), .opens = true};
        case TopItem::kBooks:
          return {.label = "Books", .opens = true};
        case TopItem::kFootnotes:
          return {.label = footnotes_.size() == 1 ? footnotes_.front().Title() : "Footnotes", .opens = true};
        case TopItem::kContents:
          return {.label = "Contents", .opens = true};
        case TopItem::kAbout:
          return {.label = "About", .opens = true};
      }
      return {};
    }
    case kFootnotes:
      return {.label = footnotes_[index].Title(), .opens = true};
    case kContents:
      return {.label = owner_.MenuEntryLabel(index), .indent = owner_.MenuEntryDepth(index)};
    case kAbout:
      return license_.AboutTextAt(DeviceDescribed(), index);
    case kEnd:
      return EndTextAt(index);
    default:
      break;
  }
  if (license_.Has(list)) {
    return {.label = license_.LineAt(index)};
  }
  return {};
}

std::string_view BookMenu::MenuVerb(std::uint16_t list) const {
  if (DeviceMenu::Has(list)) {
    return deviceMenu_.Verb(list, TheMenu().Mark());
  }
  if (IsStatsList(list)) {
    return StatsVerb(list);
  }
  switch (list) {
    case kTop:
    case kFootnotes:
      return "Open";
    case kContents:
      return "Go";
    case kAbout:
      return LicensePage::AboutVerb(aboutDevice_, TheMenu().Mark());
    default:
      // Nothing in a license text is chosen.
      return license_.Has(list) ? std::string_view{} : "Choose";
  }
}

ui::MenuHeading BookMenu::MenuHeadingAt(std::uint16_t list, std::size_t index) const {
  if (list == kAbout) {
    return AboutHeadingAt(aboutDevice_, index);
  }
  return StatsHeadingAt(list, index);
}

ui::MenuItem BookMenu::MenuItemAt(std::uint16_t list, std::size_t index) const {
  if (DeviceMenu::Has(list)) {
    return deviceMenu_.ItemAt(list, index);
  }
  if (IsStatsList(list)) {
    return StatsItemAt(list, index);
  }
  switch (list) {
    case kTop: {
      const TopRow row = TopRowAt(index);
      switch (row.item) {
        case TopItem::kSetting:
          return deviceMenu_.ItemAt(DeviceMenu::kSettings, row.setting);
        case TopItem::kFootnotes:
          if (footnotes_.size() > 1) {
            return {.kind = ui::MenuItem::Kind::kList, .list = kFootnotes};
          }
          [[fallthrough]];
        case TopItem::kText:
        case TopItem::kBooks:
        case TopItem::kSleepNow:
          return {.kind = ui::MenuItem::Kind::kAction};
        case TopItem::kDaily:
          return {.kind = ui::MenuItem::Kind::kList, .list = kDaily};
        case TopItem::kStatistics:
          return {.kind = ui::MenuItem::Kind::kList, .list = kStatistics};
        case TopItem::kContents:
          return {.kind = ui::MenuItem::Kind::kList, .list = kContents};
        case TopItem::kAbout:
          return {.kind = ui::MenuItem::Kind::kList, .list = kAbout};
      }
      return {};
    }
    case kFootnotes:
    case kEnd:
      return {.kind = ui::MenuItem::Kind::kAction};
    case kContents:
      return {.kind = ui::MenuItem::Kind::kOption, .current = index == owner_.MenuChosen().entry};
    case kAbout:
      return license_.AboutItemAt(aboutDevice_, index);
    default:
      break;
  }
  // A line of a license text, or nothing.
  return {.kind = ui::MenuItem::Kind::kText};
}

ui::MenuAfter BookMenu::MenuChoose(std::uint16_t list, std::size_t index) {
  if (DeviceMenu::Has(list)) {
    const auto after = deviceMenu_.Choose(list, index);
    if (list == ClockMenu::kSetup && after == ui::MenuAfter::kUp) {
      hasDaily_ = owner_.MenuDay(0).number != 0;
    }
    return after;
  }
  if (IsStatsList(list)) {
    return StatsChoose(list, index);
  }
  switch (list) {
    case kTop: {
      const TopRow row = TopRowAt(index);
      switch (row.item) {
        case TopItem::kText:
          menu_.Page().Open(kTextPage, TextControls());
          return ui::MenuAfter::kStay;
        case TopItem::kSetting:
          return deviceMenu_.Choose(DeviceMenu::kSettings, row.setting);
        case TopItem::kSleepNow:
          sleepRequested_ = true;
          return ui::MenuAfter::kClose;
        case TopItem::kFootnotes:
          chosenFootnote_ = 0;
          return ui::MenuAfter::kClose;
        case TopItem::kBooks:
          owner_.MenuBooks();
          return ui::MenuAfter::kClose;
        case TopItem::kDaily:
        case TopItem::kStatistics:
        case TopItem::kContents:
        case TopItem::kAbout:
          break;  // Each opens its list.
      }
      return ui::MenuAfter::kStay;
    }
    case kFootnotes:
      chosenFootnote_ = index;
      return ui::MenuAfter::kClose;
    case kContents:
      return owner_.MenuChooseEntry(index) ? ui::MenuAfter::kClose : ui::MenuAfter::kStay;
    case kEnd:
      return EndChoose(index);
    default:
      break;
  }
  return ui::MenuAfter::kStay;
}

BookMenu::TopRow BookMenu::TopRowAt(std::size_t index) const noexcept {
  if (!footnotes_.empty()) {
    if (index == 0) {
      return {.item = TopItem::kFootnotes};
    }
    --index;
  }
  if (hasContents_) {
    if (index == 0) {
      return {.item = TopItem::kContents};
    }
    --index;
  }
  if (index == 0) {
    return {.item = TopItem::kText};
  }
  --index;
  // Date and time, the last of the settings, is the last row of all.
  const bool hasClock = deviceMenu_.HasClock();
  const std::size_t settings = deviceMenu_.Count(DeviceMenu::kSettings) - (hasClock ? 1 : 0);
  if (index < settings) {
    return {.item = TopItem::kSetting, .setting = index};
  }
  index -= settings;
  if (index == 0) {
    return {.item = TopItem::kStatistics};
  }
  if (hasDaily_) {
    if (index == 1) {
      return {.item = TopItem::kDaily};
    }
    --index;
  }
  if (index == 1) {
    return {.item = TopItem::kAbout};
  }
  if (offerSleep_ && index == 3) {
    return {.item = TopItem::kSleepNow};
  }
  if (hasClock && index > 2) {
    return {.item = TopItem::kSetting, .setting = settings};
  }
  return {.item = TopItem::kBooks};
}

// ---- The pages of controls ----

std::string BookMenu::PageTitle(std::uint16_t page) const {
  return page == kTextPage ? "Text" : std::string(DeviceMenu::kLightTitle);
}

std::string_view BookMenu::PageLeave(std::uint16_t page) const {
  return page == kTextPage ? "Done" : ControlMenuSource::PageLeave(page);
}

ui::MenuText BookMenu::PageTextAt(std::uint16_t page, std::size_t row) const {
  if (page != kTextPage) {
    return deviceMenu_.LightText(row);
  }
  switch (row) {
    case kTypefaceRow:
      return {.label = "Typeface",
              .second = menu_.Page().Controls()[kTypefaceRow].most == 0 ? "The only one on this device" : "",
              .value = TypefaceName()};
    case kSizeRow:
      return {.label = "Size", .value = SizeName()};
    case kAlignmentRow:
      return {.label = "Alignment", .value = AlignmentName()};
    case kMarginRow:
      return {.label = "Margins", .value = std::to_string(menu_.Page().ValueAt(kMarginRow)) + " px"};
    default:
      break;
  }
  return {};
}

void BookMenu::PageDid(std::uint16_t page, const ui::ControlSession::Done& done) {
  if (page != kTextPage) {
    deviceMenu_.SetLight(done);
  } else if (done.result == ui::ControlPage::Result::kChanged) {
    textChosen_[done.row] = true;
  }
}

std::array<ui::Control, BookMenu::kTextRows> BookMenu::TextControls() const noexcept {
  const Chosen chosen = owner_.MenuChosen();
  const std::size_t serifs = owner_.MenuFamilies(draw::FaceRole::kSerif);
  const std::size_t families = serifs + owner_.MenuFamilies(draw::FaceRole::kSans);
  const std::size_t selected = chosen.family.number + (chosen.family.kind == draw::FaceRole::kSans ? serifs : 0);
  const auto choices = [](std::size_t value, std::size_t count, ui::Control::Kind kind) {
    return ui::Control{.value = static_cast<std::uint16_t>(value),
                       .most = static_cast<std::uint16_t>(std::max<std::size_t>(count, 1) - 1),
                       .kind = kind};
  };
  std::array<ui::Control, kTextRows> controls;
  controls[kTypefaceRow] = choices(selected, families, ui::Control::Kind::kOption);
  controls[kSizeRow] = choices(SizeIndex(chosen), SizeCount(chosen), ui::Control::Kind::kSlider);
  controls[kAlignmentRow] =
      choices(JustificationIndex(chosen.justification), kJustifications.size(), ui::Control::Kind::kOption);
  controls[kMarginRow] = {.value = chosen.margin, .most = chosen.mostMargin};
  return controls;
}

void BookMenu::SyncLight() noexcept {
  // Only the top list and the light's page say where the light is.
  const bool says = menu_.PageOpen() ? LightOpen() : IsOpen() && TheMenu().List() == kTop;
  if (says && deviceMenu_.SyncLight()) {
    menu_.NoteChange();
  }
}

draw::FamilyId BookMenu::FamilyAt(std::uint16_t index) const noexcept {
  const auto serifs = owner_.MenuFamilies(draw::FaceRole::kSerif);
  if (index < serifs) {
    return {draw::FaceRole::kSerif, static_cast<std::uint8_t>(index)};
  }
  return {draw::FaceRole::kSans, static_cast<std::uint8_t>(index - serifs)};
}

std::string BookMenu::FamilyLabel(draw::FamilyId family) const {
  const auto name = owner_.MenuFamilyName(family);
  if (!name.empty()) {
    return std::string(name);
  }
  return family.kind == draw::FaceRole::kSans ? "Sans" : "Serif";
}

std::string BookMenu::TypefaceName() const { return FamilyLabel(FamilyAt(menu_.Page().ValueAt(kTypefaceRow))); }

std::string BookMenu::SizeName() const { return SizeLabel(owner_.MenuChosen(), menu_.Page().ValueAt(kSizeRow)); }

std::string BookMenu::AlignmentName() const { return kJustificationLabels[menu_.Page().ValueAt(kAlignmentRow)]; }

void BookMenu::Apply() noexcept {
  if (std::ranges::none_of(textChosen_, std::identity())) {
    return;
  }
  const std::array<bool, kTextRows> changed = textChosen_;
  textChosen_ = {};
  // The size before the typeface, which may come in other sizes.
  const auto chosen = owner_.MenuChosen();
  const std::size_t size = menu_.Page().ValueAt(kSizeRow);
  if (changed[kSizeRow] && size < SizeCount(chosen)) {
    owner_.MenuChooseSize(SizeAt(chosen, size));
  }
  if (changed[kTypefaceRow]) {
    static_cast<void>(owner_.MenuChooseFamily(FamilyAt(menu_.Page().ValueAt(kTypefaceRow))));
  }
  if (changed[kAlignmentRow]) {
    owner_.MenuChooseJustification(kJustifications[menu_.Page().ValueAt(kAlignmentRow)]);
  }
  if (changed[kMarginRow]) {
    owner_.MenuChooseMargin(menu_.Page().ValueAt(kMarginRow));
  }
  if (TextOpen() && !menu_.Page().Held()) {
    // What the owner made of it.
    std::ranges::copy(TextControls(), menu_.Page().Controls().begin());
  }
}

void BookMenu::TakeEvent(const core::InputEvent& event) noexcept {
  SyncLight();
  menu_.TakeEvent(event);
}

}  // namespace bn::reader
