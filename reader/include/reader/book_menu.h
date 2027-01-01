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

namespace bn::reader {

// The menu that the book viewer shows over a book, and the list at the end of a
// book. docs/book-menu.md describes the lists and explains the design.
//
// The viewer implements Owner, which supplies the current choices and applies
// new ones. It calls Open() or OpenEnd(), and then Draw(). After the panel has
// shown the menu, it calls PanelShowed(). The viewer passes each press that
// waited to Take() while the panel is at rest, and draws the menu again if
// Take() returns kChanged. While TakesEvents() is true and no press waits, it
// passes each event to TakeEvent() as it comes, even during a refresh, and
// draws the menu again once RedrawDue() is true.
//
// Used by one task.
class BookMenu final : private ui::ControlMenuSource {
 public:
  // The menu's own lists. The lists of the device's settings have larger
  // numbers (DeviceMenu::List). The lists from kStatistics to kGoal stay
  // together (IsStatsList()).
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
  // The first list number of the license texts. The list of a credit is
  // kLicenses plus the credit's index in Acknowledgements().
  static constexpr std::uint16_t kLicenses = 0x40;
  static_assert(kEnd < kLicenses && kLicenses < DeviceMenu::kSettings);

  struct Statistics {
    ReadingStats::Snapshot totals;
    BookProgress::Page progress;
  };

  // The language of the Text page's sample.
  static constexpr std::string_view kSampleLanguage = "en";

  // The current choices, and the open book's table of contents.
  struct Chosen {
    // The family and the size, in pixels, of the book's text.
    draw::FamilyId family;
    std::uint16_t size = 0;
    // The sizes of the fonts image, in pixels, smallest first.
    std::span<const std::uint16_t> sizes;
    // If valid, the family comes in every size of this range, and the menu
    // ignores `sizes`.
    layout::BodyRange bodySizes = {};
    layout::Justification justification = layout::Justification::kRagged;
    std::uint16_t margin = 0;
    std::uint16_t mostMargin = 0;
    // The number of entries in the table of contents, and the index of the
    // entry for the page shown. The number may fall while the menu is open, if
    // the card fails.
    std::size_t entries = 0;
    std::size_t entry = 0;
  };

  // Supplies the current choices and applies new ones. The book viewer
  // implements it. The menu reports a choice even if it matches the current
  // value, because the settings then record it as the reader's own choice.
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
    // Returns false if the owner cannot lay out text in `family`, and keeps the
    // previous family.
    virtual bool MenuChooseFamily(draw::FamilyId family) noexcept = 0;
    virtual void MenuChooseJustification(layout::Justification justification) noexcept = 0;
    // Opens the library. The menu closes.
    virtual void MenuBooks() noexcept = 0;
    // The label of entry `index` of the table of contents, and the number of
    // entries that it is nested under.
    virtual std::string MenuEntryLabel(std::size_t index) noexcept = 0;
    virtual std::size_t MenuEntryDepth(std::size_t index) noexcept = 0;
    // Goes to the page where entry `index` begins. The menu then closes.
    // Returns false if the entry leads to no page. The menu then stays on its
    // list.
    virtual bool MenuChooseEntry(std::size_t index) noexcept = 0;

   protected:
    ~Owner() = default;  // Never destroyed through the interface.
  };

  // The effect of a press.
  enum class Took : std::uint8_t {
    kNothing,
    kChanged,  // The list or the page of controls changed. Draw the menu again.
    kClosed,
  };

  // The owner, the device settings, and the stream must outlast the menu.
  BookMenu(Owner& owner, DeviceSettings& device, core::TraceStream& stream) noexcept;
  // Cannot be copied, because deviceMenu_ refers to the controls in menu_.
  BookMenu(const BookMenu&) = delete;
  BookMenu& operator=(const BookMenu&) = delete;
  ~BookMenu() = default;

  // Sets whether the top list has Sleep. Use it if the firmware cannot read the
  // power key.
  void OfferSleep(bool offer) noexcept { offerSleep_ = offer; }
  // Returns whether the reader has chosen Sleep since the last call.
  bool TakeSleepRequest() noexcept { return std::exchange(sleepRequested_, false); }
  // Sets the device's values for the About list.
  void DescribeDevice(const AboutDevice& device) noexcept { aboutDevice_ = device; }
  AboutDevice DeviceDescribed() const noexcept {
    auto device = aboutDevice_;
    device.bodySizes = owner_.MenuChosen().bodySizes;
    return device;
  }

  // Opens the top list, or only the list of references if `notesOnly` is true.
  // `footnotes` holds the references on the page shown. Its elements must stay
  // valid while the menu is open.
  void Open(std::span<const Footnote> footnotes = {}, bool notesOnly = false) noexcept;
  // Opens the list at the end of the book. `book` is the book's title, or empty
  // if the book has none. Its bytes must stay valid while the menu is open.
  // `fromLastPage` is whether the press came from the book's last page, which
  // determines the label of the item that returns there.
  void OpenEnd(std::string_view book, bool fromLastPage) noexcept;
  // Returns whether the menu shows the list at the end of the book.
  bool AtEnd() const noexcept { return IsOpen() && TheMenu().List() == kEnd; }
  // The index of the reference that the reader chose since the menu opened.
  std::optional<std::size_t> ChosenFootnote() const noexcept { return chosenFootnote_; }
  // Closes the menu and its page of controls.
  void Close() noexcept {
    menu_.Close();
    license_.Follow(std::nullopt, false);
  }
  bool IsOpen() const noexcept { return menu_.IsOpen(); }
  // Returns the gestures that the open list or page of controls accepts. The
  // list at the end of a book accepts only the swipe back, so that a tap acts
  // when the finger lands, as on a page of the book.
  ui::MenuGestures Gestures() const noexcept;

  // Records that a finger has touched the panel. This hides the mark until the
  // reader presses a button.
  void NoteTouch() noexcept { static_cast<void>(menu_.Lists().NoteTouch()); }

  // Sets whether the device has a row of four buttons below the page. If it
  // does, the menu labels them. If not, Draw() draws the menu for a finger, and
  // the select action changes the marked control, because such a device may
  // have no Left and Right buttons.
  void UseButtonRow(bool has) noexcept { menu_.Lists().UseButtonRow(has); }
  bool ButtonRow() const noexcept { return menu_.Lists().Frame().hints; }

  // Handles a press that waited for the panel: a button, a tap on the last
  // drawing, or a swipe. Calls Apply() first. Call only while the panel is at
  // rest.
  Took Take(const ui::ScreenPress& press) noexcept;

  // Calls Apply(), and draws the open list or page of controls into `panel`,
  // with `margin` pixels at each edge. `page` lays out the sample on the Text
  // page, and its hyphenator must be for kSampleLanguage. The menu must be
  // open.
  void Draw(ui::MenuDrawer& drawer, ui::GlyphPanel& panel, std::uint16_t margin,
            const ui::ScreenText::PageSetter& page = {}) noexcept;
  // Logs the open list or page of controls. Call it after Draw().
  void LogShown() noexcept;
  // Call this when the panel has shown the last drawing.
  void PanelShowed() noexcept { menu_.PanelShowed(); }

  // Passes new choices on the Text page to the owner. Take() and Draw() call
  // it. Call it before you close the menu for another reason, such as sleep.
  // Call only while the panel is at rest or has failed, because the owner then
  // releases the faces of the previous choice.
  void Apply() noexcept;

  // Reads the light's level again, because a button shortcut may have changed
  // it. If the level has changed and the top list or the light's page is open,
  // Dirty() becomes true. Call it in each turn of the loop while the menu is
  // open.
  void SyncLight() noexcept;

  // Returns whether TakeEvent() or SyncLight() has changed the menu since
  // Draw(). A change that Take() reported does not count.
  bool Dirty() const noexcept { return menu_.Changed(); }
  // Returns whether the viewer should draw the change that Dirty() reports.
  // False while a finger holds a slider.
  bool RedrawDue() const noexcept { return menu_.RedrawDue(); }

  // Returns whether a page of controls is open and the panel has shown it. The
  // viewer then passes events to TakeEvent().
  bool TakesEvents() const noexcept { return menu_.TakesEvents(); }
  // Passes an event to the page of controls. Sets the light if its slider
  // changed.
  void TakeEvent(const core::InputEvent& event) noexcept;

  // The title, the number of rows, the text of each row, and the marked row of
  // the open list or page of controls. Call the functions that begin with Shown
  // only while the menu is open.
  const ui::Menu& TheMenu() const noexcept { return menu_.Lists().TheMenu(); }
  std::string ShownTitle() const { return menu_.Title(); }
  std::size_t ShownCount() const { return menu_.Count(); }
  ui::MenuText ShownText(std::size_t index) const { return menu_.TextAt(index); }
  std::string ShownLabel(std::size_t index) const { return ShownText(index).label; }
  std::size_t ShownMark() const noexcept { return menu_.Mark(); }
  // The areas of the last drawing that a tap can act on: of a list, and of a
  // page of controls.
  const ui::MenuDrawer::Spots& Spots() const noexcept { return menu_.Lists().Spots(); }
  const ui::PartSpots& PageSpots() const noexcept { return menu_.Page().Spots(); }
  // TextOpen() and LightOpen() return whether the Text page or the light's page
  // is open. While the light's page is open, LightAt() and WarmthAt() return
  // the values of its sliders.
  bool TextOpen() const noexcept { return menu_.Page().Shows(kTextPage); }
  bool LightOpen() const noexcept { return deviceMenu_.LightOpen(); }
  std::uint8_t LightAt() const noexcept { return deviceMenu_.LightAt(); }
  std::uint8_t WarmthAt() const noexcept { return deviceMenu_.WarmthAt(); }

 private:
  // The lists of reading statistics (book_menu_stats.cpp).
  static bool IsStatsList(std::uint16_t list) noexcept { return list >= kStatistics && list <= kGoal; }
  // Returns the first row after the days in Daily reading, where the week's
  // totals begin.
  std::size_t SummaryStart() const noexcept;
  static std::string StatsTitle(std::uint16_t list);
  std::size_t StatsCount(std::uint16_t list) const;
  ui::MenuText StatsTextAt(std::uint16_t list, std::size_t index) const;
  std::string_view StatsVerb(std::uint16_t list) const;
  ui::MenuItem StatsItemAt(std::uint16_t list, std::size_t index) const;
  ui::MenuAfter StatsChoose(std::uint16_t list, std::size_t index);
  ui::MenuHeading StatsHeadingAt(std::uint16_t list, std::size_t index) const;

  // The list at the end of a book (book_menu_end.cpp).
  static constexpr std::size_t kEndRows = 2;
  std::string EndTitle() const;
  ui::MenuText EndTextAt(std::size_t index) const;
  ui::MenuAfter EndChoose(std::size_t index);
  Took TakeAtEnd(const ui::ScreenPress& press) noexcept;

  // MenuSource.
  std::string MenuTitle(std::uint16_t list) const override;
  // The title at the end of a book contains the book's title, which can be
  // long.
  bool MenuWrapsTitle(std::uint16_t list) const override { return list == kEnd; }
  std::size_t MenuCount(std::uint16_t list) const override;
  // Returns whether every row of the list has one line, without a heading, a
  // bar, or a figure. The menu divides such a list into pages without visiting
  // each row, which matters for a table of contents with thousands of entries.
  bool MenuSingleLine(std::uint16_t list) const override {
    return list != kResetBook && list != kResetAll && list != kStatistics && list != kDaily && list != kHistory &&
           list != kAbout;
  }
  ui::MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const override;
  ui::MenuText MenuTextAt(std::uint16_t list, std::size_t index) const override;
  ui::MenuHeading MenuHeadingAt(std::uint16_t list, std::size_t index) const override;
  // The credits fill several pages. Each page repeats the heading of its group.
  bool MenuRepeatsHeadings(std::uint16_t list) const override { return list == kAbout; }
  bool MenuInvertsHeadings(std::uint16_t list) const override { return list == kAbout; }
  bool MenuProse(std::uint16_t list) const override { return license_.Has(list); }
  std::string_view MenuVerb(std::uint16_t list) const override;
  ui::MenuAfter MenuChoose(std::uint16_t list, std::size_t index) override;
  // ControlMenuSource.
  std::string PageTitle(std::uint16_t page) const override;
  ui::MenuText PageTextAt(std::uint16_t page, std::size_t row) const override;
  std::string_view PageLeave(std::uint16_t page) const override;
  void PageDid(std::uint16_t page, const ui::ControlSession::Done& done) override;
  // The items of the top list.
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
    std::size_t setting = 0;  // For kSetting, the row in DeviceMenu::kSettings.
  };
  TopRow TopRowAt(std::size_t index) const noexcept;

  static Took TookOf(ui::Menu::Result result) noexcept;
  static const char* TapName(ui::MenuTap::Kind kind) noexcept;

  // The number of the Text page, which must differ from DeviceMenu::kLightPage.
  static constexpr std::uint16_t kTextPage = 1;
  enum TextRow : std::uint8_t { kTypefaceRow, kSizeRow, kAlignmentRow, kMarginRow, kTextRows };
  static_assert(std::size_t{kTextRows} <= ui::ControlSession::kMostControls);
  // Returns the Text page's controls, set to the owner's current choices.
  std::array<ui::Control, kTextRows> TextControls() const noexcept;
  // Returns the family at a position of the Typeface control.
  draw::FamilyId FamilyAt(std::uint16_t index) const noexcept;
  std::string FamilyLabel(draw::FamilyId family) const;
  // Return the texts for the current values of the Text page's controls.
  std::string TypefaceName() const;
  std::string SizeName() const;
  std::string AlignmentName() const;

  Owner& owner_;
  core::TraceStream& stream_;
  ui::ControlMenu menu_{*this};
  DeviceMenu deviceMenu_;
  std::span<const Footnote> footnotes_;
  std::optional<std::size_t> chosenFootnote_;
  // The arguments of OpenEnd().
  std::string_view endBook_;
  bool endFromLastPage_ = false;
  // Whether the top list has Contents and Daily reading. Open() sets both, so
  // that the items stay in place while the menu is open. Setting the clock can
  // add Daily reading.
  bool hasContents_ = false;
  bool hasDaily_ = false;
  enum class ResetResult : std::uint8_t { kNone, kFailed, kBook, kAll };
  ResetResult resetResult_ = ResetResult::kNone;
  bool offerSleep_ = false;
  bool sleepRequested_ = false;
  AboutDevice aboutDevice_;
  LicensePage license_{kLicenses};

  // Whether the reader has changed each control of the Text page since Apply().
  std::array<bool, kTextRows> textChosen_{};
};

}  // namespace bn::reader
