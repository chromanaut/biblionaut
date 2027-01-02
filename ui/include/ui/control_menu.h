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

// The screen that owns a ControlMenu. It supplies the lists (MenuSource) and
// the texts of the pages of controls, and applies what the reader changes
// there. The screen assigns each page a number other than 0.
class ControlMenuSource : public MenuSource {
 public:
  virtual std::string PageTitle(std::uint16_t page) const = 0;
  // Returns the text of a control's row. The control's value comes from
  // ControlMenu::Page().
  virtual MenuText PageTextAt(std::uint16_t page, std::size_t row) const = 0;
  // Returns what Back does on the page, for the hint over the Back button.
  virtual std::string_view PageLeave(std::uint16_t /*page*/) const { return MenuDrawer::kControlHints[0]; }
  // Receives the effect of a press or of a finger's event on `page`. If the
  // result is ControlPage::Result::kLeft, the page has closed.
  virtual void PageDid(std::uint16_t page, const ControlSession::Done& done) = 0;

 protected:
  ~ControlMenuSource() = default;  // Never destroyed through the interface.
};

// A menu in which an item can open a page of controls in place of the list. It
// has a MenuSession for the lists and a ControlSession for the page, and passes
// each press to the list or the page, whichever is open. docs/controls.md
// explains the design.
//
// To open a page, the screen's MenuChoose() calls Page().Open() and returns
// MenuAfter::kStay. Back on the page returns to the list.
//
// The screen passes presses from its queue to Take(), and draws the menu again
// if the result is not kNothing. If TakesEvents() is true, it passes each event
// to TakeEvent() immediately, and draws the menu again once RedrawDue() is
// true. After the panel has shown the menu, the screen calls PanelShowed().
class ControlMenu final {
 public:
  // `source` must outlast the menu.
  explicit ControlMenu(ControlMenuSource& source) noexcept : source_(source), session_(source) {}
  // page_ refers to session_, so the menu cannot be copied.
  ControlMenu(const ControlMenu&) = delete;
  ControlMenu& operator=(const ControlMenu&) = delete;
  ~ControlMenu() = default;

  // Opens the menu at the list `top`. Ignores touches until Draw().
  void Open(std::uint16_t top) noexcept;
  // Closes the menu and its page of controls.
  void Close() noexcept;
  bool IsOpen() const noexcept { return session_.TheMenu().IsOpen(); }
  // Returns whether a page of controls is open in place of the list.
  bool PageOpen() const noexcept { return page_.IsOpen(); }

  MenuSession& Lists() noexcept { return session_; }
  const MenuSession& Lists() const noexcept { return session_; }
  ControlSession& Page() noexcept { return page_; }
  const ControlSession& Page() const noexcept { return page_; }

  // Acts on a press from the screen's queue. On a page of controls, returns
  // kLeft if the page closed, and kMoved if the page must be drawn again for
  // another reason.
  Menu::Result Take(const ScreenPress& press) noexcept;
  // Returns whether to pass each event to TakeEvent(): a page of controls is
  // open, and the panel has shown it.
  bool TakesEvents() const noexcept { return page_.TakesEvents(); }
  // Acts on an event immediately. Does nothing if no page is open.
  void TakeEvent(const core::InputEvent& event) noexcept;
  // The gestures that the last drawn page or list accepts.
  MenuGestures Gestures() const noexcept;

  // Draws the open page or list. `sample` is a paragraph below the rows of a
  // page of controls. The menu must be open. Returns whether this is another
  // page or list than before (MenuSession::Draw()). A page of controls with new
  // values is still the same page, so a second tap on a slider's button counts.
  [[nodiscard]] bool Draw(MenuDrawer& drawer, GlyphPanel& panel, std::uint16_t margin,
                          const TextSample& sample = {}) noexcept;
  // Call this when the panel has shown what Draw() drew.
  void PanelShowed() noexcept { page_.PanelShowed(); }

  // Call this if a text in the menu changed for another reason than Take() or
  // TakeEvent(), such as a key that sets the front light.
  void NoteChange() noexcept { changed_ = true; }
  // Changed() returns whether TakeEvent() or NoteChange() has changed the menu
  // since Draw(). A drag counts when the finger lifts. RedrawDue() returns the
  // same, except that it returns false while a finger holds a slider. Neither
  // reports a change that Take() returned.
  bool Changed() const noexcept { return changed_; }
  bool RedrawDue() const noexcept { return changed_ && !page_.Held(); }

  // The title, the number of rows, the text of a row, and the index of the
  // marked row, of the open page or list. The menu must be open.
  std::string Title() const;
  std::size_t Count() const;
  MenuText TextAt(std::size_t row) const;
  std::size_t Mark() const noexcept { return PageOpen() ? page_.Mark() : session_.TheMenu().Mark(); }

 private:
  ControlMenuSource& source_;
  MenuSession session_;
  ControlSession page_{session_};
  // The number of the page of controls that Draw() drew last, or 0 if it drew a
  // list.
  std::uint16_t drawnPage_ = 0;
  // Whether TakeEvent() or NoteChange() has changed the menu since Draw().
  bool changed_ = false;
};

}  // namespace bn::ui
