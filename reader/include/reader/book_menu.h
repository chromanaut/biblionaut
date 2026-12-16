#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "core/input.h"
#include "core/light.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "layout/reading_choices.h"
#include "reader/actions.h"
#include "reader/controls.h"
#include "reader/glyph_panel.h"
#include "reader/menu.h"
#include "reader/menu_drawer.h"
#include "reader/settings_file.h"

// The book viewer's menu (reader/book_viewer.h): what its lists hold, what
// choosing an item does, the light's page, and how the viewer draws them.
//
//   Contents            for a book that has a table of contents: its entries
//   Font
//     Size              the sizes the fonts image has, by name: smallest,
//                       small, medium, large, largest
//     Typeface          serif, sans
//   Alignment           left, as in the book, justified
//   Sleep screen        the book's cover, a band over the page, a plain page
//   Light               on a device with a front light: a page with a slider
//   Books               the books on the card
//
// The menu holds none of what the reader chose. It requests that from the
// screen it belongs to (BookMenu::Owner) each time it needs a label, and it
// passes each choice to that screen, which applies it. So the menu decides
// which lists there are, what each item says and which option an index
// means, and the screen decides what a choice changes.
//
// The menu names a size by where it stands among the image's sizes, not by
// its pixels, which make a smaller size on a denser panel: the five sizes of
// an image are Smallest, Small, Medium, Large and Largest, and an image with
// more than seven sizes has them numbered. Below the sizes, the Size list
// shows a sample paragraph in the size in force. Choosing a size keeps the
// list open, drawn in that size, so that the reader can compare sizes.
//
// The screen passes the menu each press that waits for it (Take()), which
// returns whether the press changed the menu, draws the menu into its panel
// (Draw()), and tells the menu when the panel has shown it (PanelShowed())
// and when the panel is at rest with the menu on it (PanelRests()).
// A finger's event that the light's page takes as it comes (TakeLight())
// changes the menu between those calls, so the menu reports whether such a
// change is due to be drawn (RedrawDue()).
//
// Light opens a page of controls (reader/controls.h) in place of the menu's
// list, with one slider for the light's position from 0 to 100
// (core/light.h). The menu sets the light at each change of the slider, as
// the finger slides, at once, and the page is due to be drawn again only
// once no finger holds the slider: the light is what the reader watches
// while sliding. Up and Down, and Right and Left, step the slider by 5, and
// Back returns to the menu's list. A finger's events go to the page as they
// come (TakeLight()) once the panel has shown it, not with the presses that
// wait, so that the light follows the finger while the panel refreshes.

namespace bn::reader {

// A press, or a touch and where it landed (core::InputEvent), as the book
// viewer keeps one until it can handle it. A swipe down from the top of a
// page is a touch that opens the menu from a page, and does nothing in the
// menu, which is already open.
struct BookPress {
  Action action = Action::kNone;
  GlyphPanel::Press press = {};
  bool touch = false;
  bool swipe = false;
  std::uint16_t across = 0;
  std::uint16_t down = 0;
  // For a touch, where the menu's rows were on the panel as the finger landed
  // (BookMenu::RowsSeen()).
  std::uint16_t rows = 0;
};

// Logs where a touch landed, `where` (on the page or in the menu), and what
// it meant there: an action's name, or what it landed on in the menu, with
// the item's number from 1 if `item` is not zero.
void LogTouch(core::TraceStream& stream, const BookPress& touch, std::string_view where, std::string_view what,
              std::size_t item = 0) noexcept;

class BookMenu final : private MenuSource {
 public:
  // The menu's lists.
  enum List : std::uint8_t {
    kTop,
    kFont,
    kSize,
    kTypeface,
    kLines,
    kSleep,
    kBooks,
    kContents,
  };

  // What the reader has chosen, as the menu shows it.
  struct Chosen {
    // Serif or sans, and the size that text is laid out at, in pixels.
    draw::FaceRole kind = draw::FaceRole::kSerif;
    std::uint16_t size = 0;
    // The sizes that the fonts image has, in pixels, smallest first.
    std::span<const std::uint16_t> sizes;
    layout::Justification justification = layout::Justification::kRagged;
    SleepScreen sleepScreen = SleepScreen::kCover;
    // The books on the card, each as its file is named, and which is open.
    std::span<const std::string> books;
    std::size_t book = 0;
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
    virtual Chosen MenuChosen() const noexcept = 0;
    // Whether the fonts image has a face to lay out text of `kind` in.
    virtual bool MenuHasKind(draw::FaceRole kind) const noexcept = 0;
    virtual void MenuChooseSize(std::uint16_t size) noexcept = 0;
    // Returns false if the screen could not lay out text in `kind`, and
    // left the choice as it was: the menu then stays on its list.
    virtual bool MenuChooseKind(draw::FaceRole kind) noexcept = 0;
    virtual void MenuChooseJustification(layout::Justification justification) noexcept = 0;
    virtual void MenuChooseSleepScreen(SleepScreen screen) noexcept = 0;
    // Chooses the book at `index` of the books. The menu closes.
    virtual void MenuChooseBook(std::size_t index) noexcept = 0;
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

   protected:
    ~Owner() = default;  // Never destroyed through the interface.
  };

  // What a press did.
  enum class Took : std::uint8_t {
    kNothing,  // Nothing changed.
    kChanged,  // The menu or the light's page changed, and is to be drawn again.
    kClosed,   // The menu closed.
  };

  // `owner` and `stream` outlast the menu, which logs to `stream`.
  BookMenu(Owner& owner, core::TraceStream& stream) noexcept;
  // It holds a reference to its own slider, so it cannot be copied.
  BookMenu(const BookMenu&) = delete;
  BookMenu& operator=(const BookMenu&) = delete;
  ~BookMenu() = default;

  // The device's front light, or null if it has none: the top list then has
  // no Light. The light outlasts the menu.
  void UseLight(core::Light* light) noexcept { light_ = light; }

  // Opens the menu at its top list.
  void Open() noexcept;
  // Closes the list that the menu shows. CloseLight() also closes the
  // light's page.
  void Close() noexcept { menu_.Close(); }
  void CloseLight() noexcept { lightOpen_ = false; }
  bool IsOpen() const noexcept { return menu_.IsOpen(); }

  // Records that a finger has touched the panel: from then on the menu is
  // drawn for a touch screen, with Back in its title bar.
  void NoteTouch() noexcept { touched_ = true; }

  // Acts on a press that waited for the menu: a button's action, a tap on
  // what Draw() last drew, or a swipe, which does nothing. A touch that landed
  // before Draw() moved the rows of the list it landed on does nothing either
  // (RowsSeen()). On the light's page, a touch is a tap, which lifts where it
  // landed. Logs each touch.
  Took Take(const BookPress& press) noexcept;

  // Draws the list that the menu shows, or the light's page, into `panel`
  // with `drawer`, `margin` in from each edge of the page, as
  // MenuDrawer::Draw() does. The menu must be open.
  void Draw(MenuDrawer& drawer, GlyphPanel& panel, std::uint16_t margin) noexcept;
  // Logs what Draw() drew: the list's title, how many items it has and
  // where its mark is, or the light's position.
  void LogShown() noexcept;
  // The panel has shown what Draw() drew.
  void PanelShowed() noexcept { lightShown_ = lightShown_ || lightOpen_; }
  // The panel has finished showing what Draw() drew, so a finger that lands
  // from now on lands on that.
  void PanelRests() noexcept { rowsSeen_ = rowsDrawn_; }
  // A number for where the menu's rows are on the panel, which the screen
  // keeps with each touch as it comes (BookPress::rows). It changes when
  // Draw() draws the list that it drew last with its rows elsewhere, as it
  // draws the Size list after a choice: a touch made before the panel shows
  // that was on a row that has moved, and another size may be there now.
  std::uint16_t RowsSeen() const noexcept { return rowsSeen_; }

  // Whether an event that the light's page took as it came (TakeLight()) has
  // changed the menu since Draw(); a change that Take() returns does not
  // count here. And whether such a change is due to be drawn, which waits
  // until no finger holds the slider.
  bool Dirty() const noexcept { return dirty_; }
  bool RedrawDue() const noexcept { return dirty_ && !(lightOpen_ && lightPage_.Held()); }

  // Whether the light's page takes each event as it comes (TakeLight()): it
  // is open, and the panel has shown it.
  bool LightTakesEvents() const noexcept { return lightOpen_ && lightShown_; }
  // Passes an event to the light's page, and sets the light if the slider
  // changed.
  void TakeLight(const core::InputEvent& event) noexcept;

  // The menu, and of the list it shows: its title, how many items it has,
  // and each one's text and how many levels it is nested. Call the last four
  // only while the menu is open.
  const Menu& TheMenu() const noexcept { return menu_; }
  std::string ShownTitle() const { return MenuTitle(menu_.List()); }
  std::size_t ShownCount() const { return MenuCount(menu_.List()); }
  std::string ShownLabel(std::size_t index) const { return MenuLabel(menu_.List(), index); }
  std::size_t ShownIndent(std::size_t index) const { return MenuIndent(menu_.List(), index); }
  // Where Draw() last drew the list's parts.
  const MenuDrawer::Spots& Spots() const noexcept { return spots_; }
  // Whether the menu shows the light's page, its slider's position, and
  // where Draw() last drew the slider.
  bool LightOpen() const noexcept { return lightOpen_; }
  std::uint8_t LightAt() const noexcept { return static_cast<std::uint8_t>(lightSlider_[0].value); }
  const ControlSpots& LightSpots() const noexcept { return lightSpots_; }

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
  std::string MenuLabel(std::uint16_t list, std::size_t index) const override;
  MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const override;
  std::size_t MenuIndent(std::uint16_t list, std::size_t index) const override;
  std::string_view MenuSample(std::uint16_t list) const override;
  MenuAfter MenuChoose(std::uint16_t list, std::size_t index) override;
  // What each item of the top list is, where the book may have no table of
  // contents and the device no light.
  enum class TopItem : std::uint8_t { kContents, kFont, kAlignment, kSleep, kLight, kBooks };
  TopItem TopItemAt(std::size_t index) const noexcept;

  // What a touch at `across` and `down`, in thousandths of the page, lands
  // on in the list last drawn.
  MenuTap TapAt(std::uint16_t across, std::uint16_t down) const noexcept;
  static const char* TapName(MenuTap::Kind kind) noexcept;

  // The light's page. OpenLight() opens it in place of the menu's list, at
  // the light's position now. LightEvent() passes a finger's event to the
  // page, or `action` where the event is not a finger's, sets the light if
  // the slider changed, and returns what the page did; a finger's touch
  // from the presses that waited is a tap (`tap`), which lifts where it
  // landed.
  void OpenLight() noexcept;
  ControlPage::Result LightEvent(const core::InputEvent& event, Action action, bool tap) noexcept;

  Owner& owner_;
  core::TraceStream& stream_;
  Menu menu_{*this};
  // Whether a touch has come, after which Draw() draws for a touch screen;
  // where Draw() drew the list's parts, which a touch in the menu lands on;
  // and the size of the page it drew them in, in pixels.
  bool touched_ = false;
  MenuDrawer::Spots spots_;
  std::uint16_t pageWidth_ = 0;
  std::uint16_t pageHeight_ = 0;
  // How many times Draw() has drawn the list that it drew last with its rows
  // elsewhere, now and when the panel was last at rest (RowsSeen()).
  std::uint16_t rowsDrawn_ = 0;
  std::uint16_t rowsSeen_ = 0;
  // The menu has changed since Draw().
  bool dirty_ = false;
  // Whether the top list has Contents, which Open() decides, so that the top
  // list keeps its items while the menu is open.
  bool hasContents_ = false;

  // The front light and its page: whether the menu shows the page, whether
  // the panel has shown it since it opened, and whether the slider changed
  // while a finger held it.
  core::Light* light_ = nullptr;
  bool lightOpen_ = false;
  bool lightShown_ = false;
  bool lightHeldChange_ = false;
  std::array<Slider, 1> lightSlider_{Slider{.value = 0, .most = core::kLightMost, .step = 5}};
  ControlPage lightPage_{lightSlider_};
  ControlSpots lightSpots_;
};

}  // namespace bn::reader
