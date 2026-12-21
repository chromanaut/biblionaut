#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "core/haptics.h"
#include "core/input.h"
#include "core/light.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "layout/reading_choices.h"
#include "reader/actions.h"
#include "reader/book_input.h"
#include "reader/controls.h"
#include "reader/glyph_panel.h"
#include "reader/menu.h"
#include "reader/menu_drawer.h"
#include "reader/row_spots.h"
#include "reader/screen_text.h"
#include "reader/settings_file.h"

// The book viewer's menu (reader/book_viewer.h): what its lists hold, what
// choosing an item does, its pages of controls, and how the viewer draws them.
//
//   Contents            for a book that has a table of contents: its entries
//   Text                a page of controls:
//     Typeface          serif, sans
//     Size              the sizes the fonts image has, by name: smallest,
//                       small, medium, large, largest
//     Alignment         left, as in the book, justified
//     Margins           a slider for the inset on all four sides, in pixels
//   Sleep screen        the book's cover, a band over the page, a plain page
//   Light               on a device with a front light: a page with a slider
//                       for its brightness, and one for its warmth where the
//                       light has two colors
//   Vibration           on a device with a vibration motor: on, off
//   Books               opens the library
//   Sleep               on a device whose power key can only wake it
//
// The menu holds none of what the reader chose. It requests that from the
// screen it belongs to (BookMenu::Owner) each time it needs a label, and it
// passes each choice to that screen, which applies it. So the menu decides
// which lists and pages there are, what each item says and which option an
// index means, and the screen decides what a choice changes.
//
// The screen passes the menu each press that waits for it (Take()), which
// returns whether the press changed the menu, draws the menu into its panel
// (Draw()), and tells the menu when the panel has shown it (PanelShowed()).
// Text and Light open a page of controls (reader/controls.h) in place of the
// menu's list, and Back returns to the list. Once the panel has shown such a
// page, the screen passes it each event as it comes (TakeEvent()) and not with
// the presses that wait, so that a press counts and a slider follows a finger
// while the panel refreshes. Such an event changes the menu between those
// calls, so the menu reports whether the change is due to be drawn
// (RedrawDue()), which waits until no finger holds a slider.
//
// The menu names a size by where it stands among the image's sizes, not by
// its pixels, which make a smaller size on a denser panel: the five sizes of
// an image are Smallest, Small, Medium, Large and Largest, and an image with
// more than seven sizes has them numbered. Below the Text page's controls is a
// sample paragraph in the typeface, the size and the alignment chosen. The menu
// passes those choices to the screen only when it is drawn, or when a press
// that waited comes (Apply()): the panel is at rest then, and several steps of
// a control are one choice.
//
// The menu sets the light at each change of its sliders, as the finger slides,
// at once: the light is what the reader watches while sliding. It turns the
// vibration on or off as the reader chooses, at once, so that the next touch
// shows what was chosen.

namespace bn::reader {

class BookMenu final : private MenuSource {
 public:
  // The menu's lists.
  enum List : std::uint8_t {
    kTop,
    kSleep,
    kVibration,
    kContents,
  };

  // The language of the Text page's sample.
  static constexpr std::string_view kSampleLanguage = "en";

  // What the reader has chosen, as the menu shows it.
  struct Chosen {
    // Serif or sans, and the size that text is laid out at, in pixels.
    draw::FaceRole kind = draw::FaceRole::kSerif;
    std::uint16_t size = 0;
    // The sizes that the fonts image has, in pixels, smallest first.
    std::span<const std::uint16_t> sizes;
    layout::Justification justification = layout::Justification::kRagged;
    std::uint16_t margin = 0;
    std::uint16_t mostMargin = 0;
    SleepScreen sleepScreen = SleepScreen::kCover;
    std::optional<std::uint8_t> light = std::nullopt;
    // How many entries the open book's table of contents has, and which of
    // them the page shown is in. The number may become smaller while the menu
    // is open, where the card fails.
    std::size_t entries = 0;
    std::size_t entry = 0;

    // Several dim positions give the same current. Prefer the exact choice
    // while it still matches the light, including after an off/on toggle.
    std::uint8_t LightPosition(std::uint16_t level) const noexcept {
      return light && core::LightAt(*light) == level ? *light : core::LightPosition(level);
    }
  };

  // The screen that a menu belongs to: what the reader has chosen, and what
  // choosing does. The menu calls a function that chooses even where the
  // choice is the one in force, because any choice makes the settings the
  // reader's own.
  class Owner {
   public:
    virtual Chosen MenuChosen() const noexcept = 0;
    // Whether the fonts image has a face to lay out text of `kind` in.
    virtual bool MenuHasKind(draw::FaceRole kind) const noexcept = 0;
    virtual void MenuChooseSize(std::uint16_t size) noexcept = 0;
    virtual void MenuChooseMargin(std::uint16_t margin) noexcept = 0;
    // Returns false if the screen could not lay out text in `kind`, and
    // left the choice as it was.
    virtual bool MenuChooseKind(draw::FaceRole kind) noexcept = 0;
    virtual void MenuChooseJustification(layout::Justification justification) noexcept = 0;
    virtual void MenuChooseSleepScreen(SleepScreen screen) noexcept = 0;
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
    // Keeps the position that the reader left the light's slider at, from 0
    // to core::kLightMost. The menu has set the light already.
    virtual void MenuKeepLight(std::uint8_t position) noexcept = 0;
    // The menu switched the light to this level in thousandths.
    virtual void MenuKeepLightSwitch(std::uint16_t level) noexcept = 0;
    // Keeps the warmth that the reader left the light's Warmth slider at, from
    // 0 to core::kWarmthMost. The menu has set the light's warmth already.
    virtual void MenuKeepWarmth(std::uint8_t warmth) noexcept = 0;
    // Keeps whether a touch buzzes the vibration motor. The menu has turned
    // the buzz on or off already.
    virtual void MenuKeepVibration(bool on) noexcept = 0;

   protected:
    ~Owner() = default;  // Never destroyed through the interface.
  };

  // What a press did.
  enum class Took : std::uint8_t {
    kNothing,  // Nothing changed.
    kChanged,  // The menu or its page of controls changed, and is to be drawn again.
    kClosed,   // The menu closed.
  };

  // `owner` and `stream` outlast the menu, which logs to `stream`.
  BookMenu(Owner& owner, core::TraceStream& stream) noexcept;
  // It holds a reference to its own controls, so it cannot be copied.
  BookMenu(const BookMenu&) = delete;
  BookMenu& operator=(const BookMenu&) = delete;
  ~BookMenu() = default;

  // The device's front light, or null if it has none: the top list then has
  // no Light. The light outlasts the menu.
  void UseLight(core::Light* light) noexcept { light_ = light; }
  // The device's vibration motor, or null if it has none: the top list then
  // has no Vibration. The motor outlasts the menu.
  void UseHaptics(core::Haptics* haptics) noexcept { haptics_ = haptics; }

  // Offer Sleep separately from the choice of sleep screen. The reader
  // consumes each request once, even when USB power prevents sleep.
  void OfferSleep(bool offer) noexcept { offerSleep_ = offer; }
  bool TakeSleepRequest() noexcept { return std::exchange(sleepRequested_, false); }

  // Opens the menu at its top list.
  void Open() noexcept;
  // Closes the list that the menu shows. ClosePage() also closes its page of
  // controls.
  void Close() noexcept { menu_.Close(); }
  void ClosePage() noexcept { page_ = Page::kNone; }
  bool IsOpen() const noexcept { return menu_.IsOpen(); }
  MenuGestures Gestures() const noexcept {
    if (!IsOpen()) {
      return {};
    }
    return page_ == Page::kNone ? spots_.Gestures() : MenuGestures{.leftEdge = pageSpots_.back};
  }

  // Records that a finger has touched the panel: from then on the menu is
  // drawn for a touch screen, with Back in its title bar, and with no mark
  // until a button is pressed.
  void NoteTouch() noexcept {
    touched_ = true;
    marked_ = false;
  }

  // Whether the device has a row of four buttons below the page, which the menu
  // then labels. Without them, the select action changes the marked control of a
  // page: such a device may have no Left and Right to change it with.
  void UseButtonRow(bool has) noexcept { buttonRow_ = has; }
  bool Touched() const noexcept { return touched_; }
  bool ButtonRow() const noexcept { return buttonRow_; }

  // Acts on a press that waited for the menu: a button's action, a tap on
  // what Draw() last drew, or a swipe on a long list. On a page of
  // controls, a touch is a tap, which lifts where it landed. Logs each touch on
  // a list. Call only while the panel is at rest.
  Took Take(const BookPress& press) noexcept;

  // Draws the list that the menu shows, or its page of controls, into `panel`
  // with `drawer`, `margin` in from each edge of the page, as
  // MenuDrawer::Draw() does, after it passes the owner what the reader chose
  // (Apply()). The Text page's sample is laid out with `page`, whose hyphenator
  // is for kSampleLanguage. The menu must be open.
  void Draw(MenuDrawer& drawer, GlyphPanel& panel, std::uint16_t margin,
            const ScreenText::PageSetter& page = {}) noexcept;
  // Logs what Draw() drew: the list's title, how many items it has and
  // where its mark is, or what a page of controls shows.
  void LogShown() noexcept;
  // The panel has shown what Draw() drew.
  void PanelShowed() noexcept { pageShown_ = pageShown_ || page_ != Page::kNone; }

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
  bool Dirty() const noexcept { return dirty_; }
  bool RedrawDue() const noexcept { return dirty_ && (page_ == Page::kNone || !controlPage_.Held()); }

  // Whether the menu takes each event as it comes (TakeEvent()): a page of
  // controls is open, and the panel has shown it.
  bool TakesEvents() const noexcept { return page_ != Page::kNone && pageShown_; }
  // Passes an event to the page of controls, and sets the light if its slider
  // changed.
  void TakeEvent(const core::InputEvent& event) noexcept;

  // The menu; and of the list or the page of controls that it shows: its title,
  // how many items or rows it has, each one's text, and which is marked. Call
  // the last five only while the menu is open.
  const Menu& TheMenu() const noexcept { return menu_; }
  std::string ShownTitle() const;
  std::size_t ShownCount() const;
  MenuText ShownText(std::size_t index) const;
  std::string ShownLabel(std::size_t index) const { return ShownText(index).label; }
  std::size_t ShownMark() const noexcept { return page_ == Page::kNone ? menu_.Mark() : controlPage_.Mark(); }
  // Where Draw() last drew a list's parts, and a page's.
  const MenuDrawer::Spots& Spots() const noexcept { return spots_; }
  const RowSpots& PageSpots() const noexcept { return pageSpots_; }
  // Whether the menu shows the Text page, or the light's page; and the light's
  // position and warmth while it shows the light's.
  bool TextOpen() const noexcept { return page_ == Page::kText; }
  bool LightOpen() const noexcept { return page_ == Page::kLight; }
  std::uint8_t LightAt() const noexcept { return static_cast<std::uint8_t>(controls_[kBrightnessRow].value); }
  std::uint8_t WarmthAt() const noexcept { return static_cast<std::uint8_t>(controls_[kWarmthRow].value); }

  // "serif" or "sans": what the menu and the viewer's log call a kind of
  // face.
  static const char* KindName(draw::FaceRole kind) noexcept;
  // A book's name as its owner named its file, without .epub, in any case:
  // how the Books list and the notes about a book name it.
  static std::string_view BookLabel(std::string_view file) noexcept;

 private:
  // What the menu's lists hold (MenuSource).
  std::string MenuTitle(std::uint16_t list) const override;
  std::size_t MenuCount(std::uint16_t list) const override;
  MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const override;
  MenuText MenuTextAt(std::uint16_t list, std::size_t index) const override;
  std::string_view MenuVerb(std::uint16_t list) const override;
  MenuAfter MenuChoose(std::uint16_t list, std::size_t index) override;
  // What each item of the top list is, where the book may have no table of
  // contents and the device no light or vibration motor.
  enum class TopItem : std::uint8_t { kContents, kText, kSleep, kLight, kToggleLight, kVibration, kBooks, kSleepNow };
  TopItem TopItemAt(std::size_t index) const noexcept;

  // What a touch at `across` and `down`, in thousandths of the page, lands
  // on in the list last drawn.
  MenuTap TapAt(std::uint16_t across, std::uint16_t down) const noexcept;
  static const char* TapName(MenuTap::Kind kind) noexcept;

  // A page of controls in place of the menu's list, and the rows of the Text
  // page and of the light's, which has Warmth only where the light has two
  // colors.
  enum class Page : std::uint8_t { kNone, kText, kLight };
  enum TextRow : std::uint8_t { kTypefaceRow, kSizeRow, kAlignmentRow, kMarginRow, kTextRows };
  enum LightRow : std::uint8_t { kBrightnessRow, kWarmthRow, kLightRows };
  // Opens `page`, with its first `count` controls.
  void OpenPage(Page page, std::size_t count) noexcept;
  // Sets the Text page's controls to what the owner has, and the light's to the
  // light's position now.
  void ReadText() noexcept;
  void ReadLight() noexcept;
  // The names of what the Text page's controls are set to.
  std::string TypefaceName() const;
  std::string SizeName() const;
  std::string AlignmentName() const;
  // Passes a finger's event to the page, or `action` where the event is not a
  // finger's, sets the light if its slider changed, and returns what the page
  // did. A finger's touch from the presses that waited is a tap (`tap`), which
  // lifts where it landed.
  ControlPage::Result PageEvent(const core::InputEvent& event, Action action, bool tap) noexcept;
  // Sets the light after PageEvent(), its level or its warmth as the slider
  // at `row` says: `result` is what the page did, and `released` whether a
  // finger let the slider go.
  void SetLight(ControlPage::Result result, bool byFinger, bool released, std::size_t row) noexcept;

  Owner& owner_;
  core::TraceStream& stream_;
  Menu menu_{*this};
  // Whether a touch has come, after which Draw() draws for a touch screen;
  // whether the device has a row of buttons to label; whether the marked item
  // shows, which it does until a touch comes and again once a button is
  // pressed; where Draw() drew the list's parts, which a touch in the menu
  // lands on; and the size of the page it drew them in, in pixels.
  bool touched_ = false;
  bool buttonRow_ = false;
  bool marked_ = true;
  MenuDrawer::Spots spots_;
  std::uint16_t pageWidth_ = 0;
  std::uint16_t pageHeight_ = 0;
  // The menu has changed since Draw().
  bool dirty_ = false;
  // Whether the top list has Contents, which Open() decides, so that the top
  // list keeps its items while the menu is open.
  bool hasContents_ = false;
  bool offerSleep_ = false;
  bool sleepRequested_ = false;
  // The vibration motor.
  core::Haptics* haptics_ = nullptr;

  // The front light. The page of controls that the menu shows, if it shows one,
  // whether the panel has shown it since it opened, and whether it changed while
  // a finger held a slider; its controls, of which a page uses the first few,
  // and where Draw() drew them; and which of the Text page's the reader has
  // changed since the menu last passed the owner what it chose (Apply()).
  core::Light* light_ = nullptr;
  std::uint16_t lightLevel_ = 0;
  Page page_ = Page::kNone;
  bool pageShown_ = false;
  bool pageHeldChange_ = false;
  std::array<Control, kTextRows> controls_{};
  ControlPage controlPage_{std::span<Control>()};
  RowSpots pageSpots_;
  std::array<bool, kTextRows> textChosen_{};
};

}  // namespace bn::reader
