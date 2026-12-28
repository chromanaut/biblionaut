#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/input.h"
#include "ui/actions.h"
#include "ui/control_session.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/menu_session.h"
#include "ui/screen_input.h"

namespace bn::ui {

// The screen that a menu with pages of controls is for: what its lists hold
// (MenuSource), what its pages say, and what the reader's changes there do. A
// page is a number that the screen assigns, and is not 0.
class ControlMenuSource : public MenuSource {
 public:
  virtual std::string PageTitle(std::uint16_t page) const = 0;
  // The text of the row of a control. Its value is what the control is set to
  // (ControlMenu::Page()).
  virtual MenuText PageTextAt(std::uint16_t page, std::size_t row) const = 0;
  // What Back does on the page, for the hint over its button.
  virtual std::string_view PageLeave(std::uint16_t /*page*/) const { return MenuDrawer::kControlHints[0]; }
  // A press or a finger's event did `done` on `page`, which is closed by now
  // where that is what it did.
  virtual void PageDid(std::uint16_t page, const ControlSession::Done& done) = 0;

 protected:
  ~ControlMenuSource() = default;  // Never destroyed through the interface.
};

// A menu some of whose items open a page of controls in place of its list, as a
// screen shows and uses it: the lists (ui/menu_session.h), the page
// (ui/control_session.h), and which of the two a press goes to and is drawn.
//
// The screen opens a page from MenuSource::MenuChoose(), with Page().Open(), and
// returns MenuAfter::kStay. Back on the page returns to the list.
//
// A press that waited for the panel goes to Take(), and the screen draws the
// menu again where that changed it. Once the panel has shown a page of controls
// (PanelShowed()), the screen passes each event as it comes to TakeEvent()
// instead, so that a press counts and a slider follows a finger while the panel
// refreshes. Such an event changes the menu between two drawings, so the menu
// keeps whether it has changed since (Changed()) and whether it is due to be
// drawn (RedrawDue()), which waits until no finger holds a slider.
class ControlMenu final {
 public:
  // `source` outlasts the menu.
  explicit ControlMenu(ControlMenuSource& source) noexcept : source_(source), session_(source) {}
  // Its page refers to its own lists, so it cannot be copied.
  ControlMenu(const ControlMenu&) = delete;
  ControlMenu& operator=(const ControlMenu&) = delete;
  ~ControlMenu() = default;

  // Opens the menu at the list `top`. A touch acts on nothing until the menu is
  // drawn.
  void Open(std::uint16_t top) noexcept;
  // Closes the menu, and the page of controls that it shows.
  void Close() noexcept;
  bool IsOpen() const noexcept { return session_.TheMenu().IsOpen(); }
  // Whether a page of controls is open in place of the list.
  bool PageOpen() const noexcept { return page_.IsOpen(); }

  // The lists, and the page of controls.
  MenuSession& Lists() noexcept { return session_; }
  const MenuSession& Lists() const noexcept { return session_; }
  ControlSession& Page() noexcept { return page_; }
  const ControlSession& Page() const noexcept { return page_; }

  // Acts on a press that waited for the panel, on the page or the list that is
  // open. Returns what the menu did. On a page of controls, that is kLeft where
  // the page closed, and kMoved for any other change that is to be drawn.
  Menu::Result Take(const ScreenPress& press) noexcept;
  // Whether the menu takes each event as it comes: a page of controls is open,
  // and the panel has shown it.
  bool TakesEvents() const noexcept { return page_.TakesEvents(); }
  // Acts on an event as it comes. Does nothing where no page is open.
  void TakeEvent(const core::InputEvent& event) noexcept;
  // The gestures that a finger can make on what was last drawn.
  MenuGestures Gestures() const noexcept;

  // Draws the page or the list that is open into `panel` with `drawer`, `margin`
  // in from each edge. `sample` goes below the rows of a page of controls. The
  // menu must be open.
  void Draw(MenuDrawer& drawer, GlyphPanel& panel, std::uint16_t margin, const TextSample& sample = {}) noexcept;
  // The panel has shown what Draw() drew.
  void PanelShowed() noexcept { page_.PanelShowed(); }

  // Records that what the menu says has changed, other than by Take().
  void NoteChange() noexcept { changed_ = true; }
  // Whether an event (TakeEvent()) or NoteChange() has changed the menu since
  // Draw(), and whether such a change is due to be drawn. A change that Take()
  // returns does not count: the screen draws that itself.
  bool Changed() const noexcept { return changed_; }
  bool RedrawDue() const noexcept { return changed_ && !page_.Held(); }

  // The page or the list that is open: its title, how many rows it has, the text
  // of each, and which is marked. The menu must be open.
  std::string Title() const;
  std::size_t Count() const;
  MenuText TextAt(std::size_t row) const;
  std::size_t Mark() const noexcept { return PageOpen() ? page_.Mark() : session_.TheMenu().Mark(); }

 private:
  ControlMenuSource& source_;
  MenuSession session_;
  ControlSession page_{session_};
  // The menu has changed since Draw().
  bool changed_ = false;
};

}  // namespace bn::ui
