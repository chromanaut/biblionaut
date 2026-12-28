#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/input.h"
#include "ui/actions.h"
#include "ui/controls.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/menu_session.h"
#include "ui/part_spots.h"
#include "ui/screen_input.h"

namespace bn::ui {

// A page of controls (ui/controls.h) as a screen shows and uses it in place
// of its menu's list: the controls, where the drawer last drew them, and the
// step from a press, a tap or a finger's event to a control. A page is a number
// that the screen assigns, as a list of its menu is.
//
// The page is used as the menu's list is (MenuSession::Frame()): what a finger
// or a button does here also decides whether the list has Back and its mark.
//
// The screen says what the page's rows are and what each control sets. It
// passes a press that waited for the panel to Take(). Once the panel has shown
// the page (PanelShowed()), it passes each event as it comes to TakeEvent()
// instead, so that a slider follows a finger while the panel refreshes.
class ControlSession final {
 public:
  // The most controls that a page has.
  static constexpr std::size_t kMostControls = 4;

  // What a press or an event did.
  struct Done {
    ControlPage::Result result = ControlPage::Result::kNothing;
    // The control that changed, or that a finger let go of. A button can move
    // the mark while a finger holds a slider, so this may not be the marked one.
    std::size_t row = 0;
    bool byFinger = false;
    // The control is where the reader left it. A slider that a finger holds is
    // not, until the finger lifts.
    bool settled = false;
    // The page, or the list in its place once it is left, is due to be drawn.
    bool redraw = false;
  };

  // `menu` outlasts the session.
  explicit ControlSession(MenuSession& menu) noexcept : menu_(menu) {}
  // Its page refers to its own controls, so it cannot be copied.
  ControlSession(const ControlSession&) = delete;
  ControlSession& operator=(const ControlSession&) = delete;
  ~ControlSession() = default;

  // Opens `page`, which is not 0, with `controls`, at most kMostControls of
  // them. On a device without a row of buttons, select changes the marked
  // control: such a device may have no Left and Right to change it with.
  void Open(std::uint16_t page, std::span<const Control> controls) noexcept;
  void Close() noexcept { open_ = 0; }
  bool IsOpen() const noexcept { return open_ != 0; }
  bool Shows(std::uint16_t page) const noexcept { return IsOpen() && open_ == page; }
  // The page open, or 0.
  std::uint16_t Number() const noexcept { return open_; }

  // The controls of the page opened last, which the screen may set again, and
  // the marked one.
  std::span<Control> Controls() noexcept { return page_.Controls(); }
  std::span<const Control> Controls() const noexcept { return page_.Controls(); }
  // The value of the control `row`, or 0 where that page has no such control.
  std::uint16_t ValueAt(std::size_t row) const noexcept { return row < Controls().size() ? Controls()[row].value : 0; }
  std::size_t Mark() const noexcept { return page_.Mark(); }
  // Whether a finger holds a slider of the page open.
  bool Held() const noexcept { return IsOpen() && page_.Held().has_value(); }

  // Whether the page takes each event as it comes: it is open, and the panel has
  // shown it since.
  bool TakesEvents() const noexcept { return IsOpen() && shown_; }
  void PanelShowed() noexcept { shown_ = shown_ || IsOpen(); }
  // The gestures that a finger can make on the page last drawn.
  MenuGestures Gestures() const noexcept { return {.leftEdge = spots_.Has(PartSpots::Part::kBack)}; }

  // Acts on a press that waited: a button's action; a touch, which is a tap,
  // since the finger has lifted; or a swipe, which leaves the page where that is
  // Back's and otherwise does nothing. The page must be open. It closes where
  // that is what the press asks for (ControlPage::Result::kLeft).
  Done Take(const ScreenPress& press) noexcept;
  // Acts on an event as it comes, as Take() does on a press. A change is due to
  // be drawn once no finger holds a slider.
  Done TakeEvent(const core::InputEvent& event) noexcept;

  // What the page says: its title, the text of each control's row, what Back
  // does, for the hint over its button, and a sample below the rows.
  struct Words {
    std::string_view title;
    std::span<const MenuText> rows;
    std::string_view leave = MenuDrawer::kControlHints[0];
    TextSample sample = {};
  };
  // Draws the page (MenuDrawer::DrawRows()), and keeps where its parts are. A
  // page of one control has no mark, and no hint for moving it.
  void Draw(MenuDrawer& drawer, GlyphPanel& panel, std::uint16_t margin, const Words& words) noexcept;
  const PartSpots& Spots() const noexcept { return spots_; }

 private:
  // Passes the page a finger's event, or `action` where the event is not a
  // finger's. A finger's landing that is a tap (`tap`) lifts where it landed.
  Done Act(const core::InputEvent& event, Action action, bool tap) noexcept;
  bool HasMark() const noexcept { return Controls().size() > 1; }

  MenuSession& menu_;
  std::uint16_t open_ = 0;
  // The panel has shown the page since it opened.
  bool shown_ = false;
  // The page has changed while a finger holds a slider.
  bool changed_ = false;
  std::array<Control, kMostControls> controls_{};
  ControlPage page_{std::span<Control>()};
  PartSpots spots_;
};

}  // namespace bn::ui
