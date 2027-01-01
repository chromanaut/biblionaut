#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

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

// Shows a page of controls (ui/controls.h) in place of a menu's list, and
// applies presses and a finger's events to the controls. docs/controls.md
// explains the design.
//
// The screen assigns each page a number other than 0. It opens the page with
// Open(), draws it with Draw(), and calls PanelShowed() when the panel has
// shown it. Before that, the screen passes presses from its queue to Take().
// After that, it passes each event to TakeEvent() immediately, so that a slider
// follows a finger while the panel refreshes.
//
// The page shares the mark of the menu's list (MenuSession::Frame()): a touch
// hides the mark on both, and a button's press shows it on both.
class ControlSession final {
 public:
  // The most controls on a page.
  static constexpr std::size_t kMostControls = 4;

  // The effect of a press or an event.
  struct Done {
    ControlPage::Result result = ControlPage::Result::kNothing;
    // The control that changed, or the slider that the finger released. This
    // may not be the marked control, because a button can move the mark while a
    // finger holds a slider.
    std::size_t row = 0;
    bool byFinger = false;
    // Whether the reader has finished changing the control. A drag is finished
    // when the finger lifts.
    bool settled = false;
    // Whether the screen must draw the page, or the list if the page closed.
    bool redraw = false;
  };

  // `menu` must outlast the session.
  explicit ControlSession(MenuSession& menu) noexcept : menu_(menu) {}
  // page_ refers to controls_, so the session cannot be copied.
  ControlSession(const ControlSession&) = delete;
  ControlSession& operator=(const ControlSession&) = delete;
  ~ControlSession() = default;

  // Opens page `page` with a copy of the first kMostControls of `controls`. On
  // a device without a row of buttons, only a finger moves the mark, and every
  // button changes the marked control (ControlPage::MarkedBy).
  void Open(std::uint16_t page, std::span<const Control> controls) noexcept;
  void Close() noexcept { open_ = 0; }
  bool IsOpen() const noexcept { return open_ != 0; }
  bool Shows(std::uint16_t page) const noexcept { return IsOpen() && open_ == page; }
  // The number of the open page, or 0.
  std::uint16_t Number() const noexcept { return open_; }

  // The controls of the page that was opened last, whose values the screen may
  // change, and the index of the marked one.
  std::span<Control> Controls() noexcept { return page_.Controls(); }
  std::span<const Control> Controls() const noexcept { return page_.Controls(); }
  // Returns the value of control `row`, or 0 if the page has no such control.
  std::uint16_t ValueAt(std::size_t row) const noexcept { return row < Controls().size() ? Controls()[row].value : 0; }
  std::size_t Mark() const noexcept { return page_.Mark(); }
  // Returns whether a finger holds a slider of the open page.
  bool Held() const noexcept { return IsOpen() && page_.Held().has_value(); }

  // Returns whether to pass each event to TakeEvent(): a page is open, and the
  // panel has shown it.
  bool TakesEvents() const noexcept { return IsOpen() && shown_; }
  void PanelShowed() noexcept { shown_ = shown_ || IsOpen(); }
  // The gestures that Draw()'s last page accepts.
  MenuGestures Gestures() const noexcept { return {.leftEdge = spots_.Has(PartSpots::Part::kBack)}; }

  // Acts on a press from the screen's queue. A touch is a complete tap, because
  // the finger has lifted. A swipe to the right closes the page if the page has
  // Back, and other swipes do nothing. A page must be open.
  Done Take(const ScreenPress& press) noexcept;
  // Acts on an event immediately. While a finger holds a slider, `redraw` stays
  // false. The event that releases the slider then reports the change.
  Done TakeEvent(const core::InputEvent& event) noexcept;

  // The texts of a page: the title, the text of each control's row, the hint
  // for the Back button, and a sample paragraph below the rows.
  struct Words {
    std::string_view title;
    std::span<const MenuText> rows;
    std::string_view leave = MenuDrawer::kControlHints[0];
    TextSample sample = {};
  };
  // Draws the page (MenuDrawer::DrawRows()), and stores the positions of its
  // parts. A page with one control shows no mark, and no hint to move it.
  void Draw(MenuDrawer& drawer, GlyphPanel& panel, std::uint16_t margin, const Words& words) noexcept;
  const PartSpots& Spots() const noexcept { return spots_; }

 private:
  // Passes a finger's event to the page, or `action` if the event is a
  // button's. If `tap` is set, a landing also counts as a lift in the same
  // place.
  Done Act(const core::InputEvent& event, Action action, bool tap) noexcept;
  bool HasMark() const noexcept { return Controls().size() > 1; }
  // Shows or hides the mark. Returns whether this changes the page. A page with
  // one control has no mark.
  bool ShowMark(bool show) noexcept { return std::exchange(markShows_, show) != show && HasMark(); }

  MenuSession& menu_;
  std::uint16_t open_ = 0;
  // Whether the panel has shown the page since Open().
  bool shown_ = false;
  // Whether the marked control has its outline.
  bool markShows_ = true;
  // Whether the page has changed since TakeEvent() last set `redraw`.
  bool changed_ = false;
  std::array<Control, kMostControls> controls_{};
  ControlPage page_{std::span<Control>()};
  PartSpots spots_;
};

}  // namespace bn::ui
