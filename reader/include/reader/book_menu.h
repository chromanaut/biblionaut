#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "books/book_progress.h"
#include "books/footnote.h"
#include "books/reading_stats.h"
#include "core/input.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "layout/reading_choices.h"
#include "settings/about.h"
#include "settings/device_menu.h"
#include "settings/device_settings.h"
#include "settings/license_page.h"
#include "ui/actions.h"
#include "ui/control_menu.h"
#include "ui/control_session.h"
#include "ui/controls.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/part_spots.h"
#include "ui/screen_input.h"
#include "ui/screen_text.h"

// The book viewer's menu (reader/book_viewer.h): what its lists hold, what
// choosing an item does, its pages of controls, and how the viewer draws them.
//
//   Footnotes           references on this page, opening a single one directly
//   Contents            for a book that has a table of contents: its entries
//   Text                a page of controls:
//     Typeface          reading families, serifs first
//     Size              installed sizes by name or whole pixels for a
//                       scalable family
//     Alignment         left, as in the book, justified
//     Margins           a slider for the inset on all four sides, in pixels
//   Sleep screen, Light, Vibration
//                       the device's settings, as far as it has them
//                       (settings/device_menu.h)
//   Reading statistics  time and pages, progress, speed and time left
//   Daily reading       a week, 30 days and a goal, if the date is known
//   About               the version, the commit and the credits
//                       (settings/about.h)
//     a license         the license text of an included project, as prose
//                       (settings/license_page.h)
//   Books               opens the library
//   Sleep               on a device whose power key can only wake it
//   Date and time       on a device with a clock: last, because it is rarely used
//
// About comes before Books, so one press of Up from the first row reaches Books on
// a device with no clock and no Sleep row, such as the X4.
//
// The page at the end of a book is one more list, which the screen opens by
// itself (OpenEnd()) where a press forward finds nothing after the page shown.
// Its title is "End of" and the book's title, and its rows are Books and a row
// that returns to that page. The next page and the next chapter move the mark,
// and whatever goes back on a page of the book returns to that page.
//
// The menu requests the current book choices from the screen it belongs to
// (BookMenu::Owner) each time it needs a label, and it
// passes each choice to that screen, which applies it. So the menu decides
// which lists and pages there are, what each item says and which option an
// index means, and the screen decides what a choice changes.
//
// The screen passes the menu each press that waits for it (Take()), which
// returns whether the press changed the menu, draws the menu into its panel
// (Draw()), and tells the menu when the panel has shown it (PanelShowed()).
// Text and Light open a page of controls in place of the menu's list
// (ui/control_menu.h). Once the panel has shown such a page, the screen passes
// it each event as it comes (TakeEvent()) and not with the presses that wait.
//
// Scalable families show whole pixel sizes. For installed sizes the menu
// names a size by where it stands among the image's sizes, not by
// its pixels, which make a smaller size on a denser panel: the five sizes of
// an image are Smallest, Small, Medium, Large and Largest, and an image with
// more than seven sizes has them numbered. Below the Text page's controls is a
// sample paragraph in the typeface, the size and the alignment chosen. The menu
// passes those choices to the screen only when it is drawn, or when a press
// that waited comes (Apply()): the panel is at rest then, and several steps of
// a control are one choice.
//
// The menu asks DeviceSettings to preview each slider movement immediately.
// It reports the final position when the finger lifts. Vibration changes
// take effect on the next touch.

namespace bn::reader {

class BookMenu final : private ui::ControlMenuSource {
 public:
  // The menu's own lists. The device's settings have others (DeviceMenu::List).
  enum List : std::uint8_t {
    kTop,
    kContents,
    kStatistics,
    kManage,
    kResetBook,
    kResetAll,
    kDaily,
    kHistory,
    kGoal,
    kAbout,
    kFootnotes,
    kEnd,
  };
  // The license texts of the About list's credits: the list of a credit is
  // kLicenses plus the credit's place in Acknowledgements().
  static constexpr std::uint16_t kLicenses = 0x40;
  static_assert(kEnd < kLicenses && kLicenses < DeviceMenu::kSettings);

  struct Statistics {
    ReadingStats::Snapshot totals;
    BookProgress::Page progress;
  };

  // The language of the Text page's sample.
  static constexpr std::string_view kSampleLanguage = "en";

  // What the reader has chosen, as the menu shows it.
  struct Chosen {
    // The reading family and the size that text is laid out at, in pixels.
    draw::FamilyId family;
    std::uint16_t size = 0;
    // The sizes that the fonts image has, in pixels, smallest first.
    std::span<const std::uint16_t> sizes;
    // A scalable family offers this range instead of its installed steps.
    layout::BodyRange bodySizes = {};
    layout::Justification justification = layout::Justification::kRagged;
    std::uint16_t margin = 0;
    std::uint16_t mostMargin = 0;
    // How many entries the open book's table of contents has, and which of
    // them the page shown is in. The number may become smaller while the menu
    // is open, where the card fails.
    std::size_t entries = 0;
    std::size_t entry = 0;
  };

  // The screen that a menu belongs to: what the reader has chosen, and what
  // choosing does. The menu calls a function that chooses even where the
  // choice is the one in force, because any choice makes the settings the
  // reader's own.
  class Owner {
   public:
    virtual ReadingStats::Day MenuDay(std::size_t daysAgo) const noexcept = 0;
    virtual bool MenuResetStats(ReadingStats::Scope scope) noexcept = 0;
    virtual ReadingStats::Week MenuWeek() const noexcept = 0;
    virtual void MenuChooseGoal(std::uint8_t minutes) noexcept = 0;
    virtual Statistics MenuStatistics() const noexcept = 0;
    virtual Chosen MenuChosen() const noexcept = 0;
    virtual std::uint8_t MenuFamilies(draw::FaceRole kind) const noexcept = 0;
    virtual std::string_view MenuFamilyName(draw::FamilyId family) const noexcept = 0;
    virtual void MenuChooseSize(std::uint16_t size) noexcept = 0;
    virtual void MenuChooseMargin(std::uint16_t margin) noexcept = 0;
    // Returns false if the screen could not lay out text in `family`, and
    // left the choice as it was.
    virtual bool MenuChooseFamily(draw::FamilyId family) noexcept = 0;
    virtual void MenuChooseJustification(layout::Justification justification) noexcept = 0;
    // Closes the menu to open the library.
    virtual void MenuBooks() noexcept = 0;
    // The label of the entry at `index` of the table of contents, and how many
    // levels it is nested under other entries.
    virtual std::string MenuEntryLabel(std::size_t index) noexcept = 0;
    virtual std::size_t MenuEntryDepth(std::size_t index) noexcept = 0;
    // Goes to the page where the entry at `index` begins. The menu closes.
    // Returns false if the entry leads to no page: the menu then stays on its
    // list.
    virtual bool MenuChooseEntry(std::size_t index) noexcept = 0;

   protected:
    ~Owner() = default;  // Never destroyed through the interface.
  };

  // What a press did.
  enum class Took : std::uint8_t {
    kNothing,  // Nothing changed.
    kChanged,  // The menu or its page of controls changed, and is to be drawn again.
    kClosed,   // The menu closed.
  };

  // The owner, device settings and stream outlast the menu.
  BookMenu(Owner& owner, DeviceSettings& device, core::TraceStream& stream) noexcept;
  // It holds a reference to its own controls, so it cannot be copied.
  BookMenu(const BookMenu&) = delete;
  BookMenu& operator=(const BookMenu&) = delete;
  ~BookMenu() = default;

  // Offer Sleep separately from the choice of sleep screen. The reader
  // consumes each request once, even when USB power prevents sleep.
  void OfferSleep(bool offer) noexcept { offerSleep_ = offer; }
  bool TakeSleepRequest() noexcept { return std::exchange(sleepRequested_, false); }
  // Sets what the About list shows about the device.
  void DescribeDevice(const AboutDevice& device) noexcept { aboutDevice_ = device; }
  AboutDevice DeviceDescribed() const noexcept {
    auto device = aboutDevice_;
    device.bodySizes = owner_.MenuChosen().bodySizes;
    return device;
  }

  // Opens the top list, or just the references when reading a note.
  // The references on the displayed page outlast the menu.
  void Open(std::span<const Footnote> footnotes = {}, bool notesOnly = false) noexcept;
  // Opens the page at the end of the book. `book` is the book's title, whose
  // bytes outlast the menu, or empty where the book has none. `fromLastPage`
  // states whether the press was made on the book's last page, which is then what
  // the second row says that it returns to.
  void OpenEnd(std::string_view book, bool fromLastPage) noexcept;
  // Whether the menu shows that page.
  bool AtEnd() const noexcept { return IsOpen() && TheMenu().List() == kEnd; }
  std::optional<std::size_t> ChosenFootnote() const noexcept { return chosenFootnote_; }
  // Closes the menu, and its page of controls.
  void Close() noexcept {
    menu_.Close();
    license_.Follow(std::nullopt, false);
  }
  bool IsOpen() const noexcept { return menu_.IsOpen(); }
  // The gestures of a finger on what the menu shows. The page at the end of a
  // book has those of a page of the book, where a tap acts as the finger lands
  // and a swipe down from the top edge opens the menu, and the swipe back.
  ui::MenuGestures Gestures() const noexcept;

  // Records that a finger has touched the panel: from then on the menu is
  // drawn for a touch screen, with Back in its title bar, and with no mark
  // until a button is pressed.
  void NoteTouch() noexcept { static_cast<void>(menu_.Lists().NoteTouch()); }

  // Whether the device has a row of four buttons below the page, which the menu
  // then labels. Without them, the select action changes the marked control of a
  // page: such a device may have no Left and Right to change it with.
  void UseButtonRow(bool has) noexcept { menu_.Lists().UseButtonRow(has); }
  bool Touched() const noexcept { return menu_.Lists().Frame().touch; }
  bool ButtonRow() const noexcept { return menu_.Lists().Frame().hints; }

  // Acts on a press that waited for the menu: a button's action, a tap on
  // what Draw() last drew, or a swipe on a long list. On a page of
  // controls, a touch is a tap, which lifts where it landed. Logs each touch on
  // a list. Call only while the panel is at rest.
  Took Take(const ui::ScreenPress& press) noexcept;

  // Draws the list that the menu shows, or its page of controls, into `panel`
  // with `drawer`, `margin` in from each edge of the page, as
  // MenuDrawer::Draw() does, after it passes the owner what the reader chose
  // (Apply()). The Text page's sample is laid out with `page`, whose hyphenator
  // is for kSampleLanguage. The menu must be open.
  void Draw(ui::MenuDrawer& drawer, ui::GlyphPanel& panel, std::uint16_t margin,
            const ui::ScreenText::PageSetter& page = {}) noexcept;
  // Logs what Draw() drew: the list's title, how many items it has and
  // where its mark is, or what a page of controls shows.
  void LogShown() noexcept;
  // The panel has shown what Draw() drew.
  void PanelShowed() noexcept { menu_.PanelShowed(); }

  // Passes the owner what the reader has chosen on the Text page since the last
  // call. Call only while the panel is at rest: the owner lays text out in other
  // faces from then on. Take() and Draw() call it; the screen calls it itself
  // before it does anything else with those choices.
  void Apply() noexcept;

  // Follow a hardware shortcut while the list or brightness slider is visible.
  void SyncLight() noexcept;

  // Whether a shortcut or an event taken as it came (TakeEvent()) has
  // changed the menu since Draw(); a change that Take() returns does not
  // count here. And whether such a change is due to be drawn, which waits
  // until no finger holds a slider.
  bool Dirty() const noexcept { return menu_.Changed(); }
  bool RedrawDue() const noexcept { return menu_.RedrawDue(); }

  // Whether the menu takes each event as it comes (TakeEvent()): a page of
  // controls is open, and the panel has shown it.
  bool TakesEvents() const noexcept { return menu_.TakesEvents(); }
  // Passes an event to the page of controls, and sets the light if its slider
  // changed.
  void TakeEvent(const core::InputEvent& event) noexcept;

  // The menu; and of the list or the page of controls that it shows: its title,
  // how many items or rows it has, each one's text, and which is marked. Call
  // the last five only while the menu is open.
  const ui::Menu& TheMenu() const noexcept { return menu_.Lists().TheMenu(); }
  std::string ShownTitle() const { return menu_.Title(); }
  std::size_t ShownCount() const { return menu_.Count(); }
  ui::MenuText ShownText(std::size_t index) const { return menu_.TextAt(index); }
  std::string ShownLabel(std::size_t index) const { return ShownText(index).label; }
  std::size_t ShownMark() const noexcept { return menu_.Mark(); }
  // Where Draw() last drew a list's parts, and a page's.
  const ui::MenuDrawer::Spots& Spots() const noexcept { return menu_.Lists().Spots(); }
  const ui::PartSpots& PageSpots() const noexcept { return menu_.Page().Spots(); }
  // Whether the menu shows the Text page, or the light's page; and the light's
  // position and warmth while it shows the light's.
  bool TextOpen() const noexcept { return menu_.Page().Shows(kTextPage); }
  bool LightOpen() const noexcept { return deviceMenu_.LightOpen(); }
  std::uint8_t LightAt() const noexcept { return deviceMenu_.LightAt(); }
  std::uint8_t WarmthAt() const noexcept { return deviceMenu_.WarmthAt(); }

 private:
  // Statistics lists and their rows (book_menu_stats.cpp).
  static bool IsStatsList(std::uint16_t list) noexcept { return list >= kStatistics && list <= kGoal; }
  std::size_t SummaryStart() const noexcept;
  static std::string StatsTitle(std::uint16_t list);
  std::size_t StatsCount(std::uint16_t list) const;
  ui::MenuText StatsTextAt(std::uint16_t list, std::size_t index) const;
  std::string_view StatsVerb(std::uint16_t list) const;
  ui::MenuItem StatsItemAt(std::uint16_t list, std::size_t index) const;
  ui::MenuAfter StatsChoose(std::uint16_t list, std::size_t index);
  ui::MenuHeading StatsHeadingAt(std::uint16_t list, std::size_t index) const;

  // The page at the end of a book (book_menu_end.cpp).
  static constexpr std::size_t kEndRows = 2;
  std::string EndTitle() const;
  ui::MenuText EndTextAt(std::size_t index) const;
  ui::MenuAfter EndChoose(std::size_t index);
  Took TakeAtEnd(const ui::ScreenPress& press) noexcept;

  // What the lists hold (MenuSource).
  std::string MenuTitle(std::uint16_t list) const override;
  // The title of a book can be long, and is what the page at its end says.
  bool MenuWrapsTitle(std::uint16_t list) const override { return list == kEnd; }
  std::size_t MenuCount(std::uint16_t list) const override;
  // The contents can have thousands of rows. The menu divides a list
  // without headings, bars, figures or second lines into pages without visiting
  // each row.
  bool MenuSingleLine(std::uint16_t list) const override {
    return list != kResetBook && list != kResetAll && list != kStatistics && list != kDaily && list != kHistory &&
           list != kAbout;
  }
  ui::MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const override;
  ui::MenuText MenuTextAt(std::uint16_t list, std::size_t index) const override;
  ui::MenuHeading MenuHeadingAt(std::uint16_t list, std::size_t index) const override;
  // The credits fill several pages, and each says which kind it lists.
  bool MenuRepeatsHeadings(std::uint16_t list) const override { return list == kAbout; }
  bool MenuInvertsHeadings(std::uint16_t list) const override { return list == kAbout; }
  bool MenuProse(std::uint16_t list) const override { return license_.Has(list); }
  std::string_view MenuVerb(std::uint16_t list) const override;
  ui::MenuAfter MenuChoose(std::uint16_t list, std::size_t index) override;
  // What its pages of controls hold (ControlMenuSource).
  std::string PageTitle(std::uint16_t page) const override;
  ui::MenuText PageTextAt(std::uint16_t page, std::size_t row) const override;
  std::string_view PageLeave(std::uint16_t page) const override;
  void PageDid(std::uint16_t page, const ui::ControlSession::Done& done) override;
  // What each row of the top list is. The device's settings are among them, and
  // `setting` says which one (DeviceMenu::kSettings).
  enum class TopItem : std::uint8_t {
    kFootnotes,
    kContents,
    kText,
    kSetting,
    kStatistics,
    kDaily,
    kAbout,
    kBooks,
    kSleepNow
  };
  struct TopRow {
    TopItem item = TopItem::kBooks;
    std::size_t setting = 0;
  };
  TopRow TopRowAt(std::size_t index) const noexcept;

  static Took TookOf(ui::Menu::Result result) noexcept;
  static const char* TapName(ui::MenuTap::Kind kind) noexcept;

  // The Text page's number among the pages of controls, which the light's is
  // not (DeviceMenu::kLightPage), and its rows.
  static constexpr std::uint16_t kTextPage = 1;
  enum TextRow : std::uint8_t { kTypefaceRow, kSizeRow, kAlignmentRow, kMarginRow, kTextRows };
  static_assert(std::size_t{kTextRows} <= ui::ControlSession::kMostControls);
  // The Text page's controls, set to what the owner has.
  std::array<ui::Control, kTextRows> TextControls() const noexcept;
  // The names of what the Text page's controls are set to.
  draw::FamilyId FamilyAt(std::uint16_t index) const noexcept;
  std::string FamilyLabel(draw::FamilyId family) const;
  std::string TypefaceName() const;
  std::string SizeName() const;
  std::string AlignmentName() const;

  Owner& owner_;
  core::TraceStream& stream_;
  // The lists and the pages of controls, and the device's settings, which are
  // some of each.
  ui::ControlMenu menu_{*this};
  DeviceMenu deviceMenu_;
  // The references and optional rows stay the same while the menu is open.
  std::span<const Footnote> footnotes_;
  std::optional<std::size_t> chosenFootnote_;
  // What the page at the end of a book was opened with (OpenEnd()).
  std::string_view endBook_;
  bool endFromLastPage_ = false;
  bool hasContents_ = false;
  bool hasDaily_ = false;
  enum class ResetResult : std::uint8_t { kNone, kFailed, kBook, kAll };
  ResetResult resetResult_ = ResetResult::kNone;
  bool offerSleep_ = false;
  bool sleepRequested_ = false;
  AboutDevice aboutDevice_;
  // The license texts that About's rows open, and the lines of the one shown.
  LicensePage license_{kLicenses};

  // Which of the Text page's controls the reader has changed since the menu last
  // passed the owner what it chose (Apply()).
  std::array<bool, kTextRows> textChosen_{};
};

}  // namespace bn::reader
