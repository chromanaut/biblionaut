#pragma once

#include <cstdint>
#include <optional>

#include "core/input.h"

// An action is a request from the reader to a screen, such as the next page or
// the menu. A screen that handles actions works with the buttons of every
// device. docs/menus.md lists the action of each button.
//
// A button's press produces its action (ActionOf()). Releasing the button
// produces none. Holding Right or Left produces another action, which only a
// list of several pages uses (HoldActionOf()). The application handles the Power
// button, which has no action.
//
// On a device with a touch screen, the position of a tap on a book's page
// decides the action (PageTouchAction()), and a swipe down from the top edge
// opens the menu (SwipedDown()). In a menu, a tap acts on the part under the
// finger (Menu::Tap()).

namespace bn::ui {

enum class Action : std::uint8_t {
  kNone,
  kNext,
  kPrevious,
  kNextChapter,
  kPreviousChapter,
  kMenu,  // Opens the menu, or closes it. No button produces it, only a swipe down or the menu key.
  kSelect,
  kBack,
  kSkipAhead,  // Right or Down, held in a list of several pages (HoldActionOf()).
  kSkipBack,   // Left or Up, held in such a list.
};

// Returns the action's name for a log, such as "next chapter".
const char* ActionName(Action action) noexcept;

// Returns the action of a button's press, and kNone for any other event.
Action ActionOf(const core::InputEvent& event) noexcept;

// Returns kSkipAhead for a hold of Right or Down, kSkipBack for a hold of Left or
// Up, and kNone for any other event. The press of the button has already produced
// its own action. Menu ignores the hold if that action turned no page.
Action HoldActionOf(const core::InputEvent& event) noexcept;

// Returns the action of a tap on a book's page: kPrevious on the left third,
// and kNext elsewhere. `across` is in thousandths of the page's width, in
// reading orientation.
Action PageTouchAction(std::uint16_t across) noexcept;

// The height of the top edge, where a swipe down can begin, in thousandths of
// the page's height. Also the width of the left edge, where a swipe back can
// begin in a menu, in thousandths of the page's width.
constexpr std::uint16_t kSwipeEdge = 100;
// How far a finger must slide to make a swipe, in thousandths of the page's
// width or height.
constexpr std::uint16_t kSwipeLength = 100;

// The height of the top edge, and the least length of a swipe down.
struct SwipeChoices {
  std::uint16_t edge = kSwipeEdge;
  std::uint16_t length = kSwipeLength;
};

// Returns whether a finger that lands `down` thousandths below the page's top
// is on the top edge.
bool OnSwipeEdge(std::uint16_t down, const SwipeChoices& choices = {}) noexcept;

// Returns whether a finger that moved from the first position to the second has
// swiped down: at least the swipe's length down, and farther down than across.
bool SwipedDown(std::uint16_t fromAcross, std::uint16_t fromDown, std::uint16_t across, std::uint16_t down,
                const SwipeChoices& choices = {}) noexcept;

enum class Swipe : std::uint8_t { kNone, kUp, kDown, kRight };

// The gestures that a page of the menu accepts.
struct MenuGestures {
  bool list = false;      // The page has rows, so a tap counts only when the finger lifts.
  bool paged = false;     // A swipe up or down turns the pages of the list.
  bool leftEdge = false;  // A swipe to the right from the left edge goes back.
};

// An event for the menu. For a swipe, and for a tap that counts when the finger
// lifts, `event` is the landing.
struct MenuInput {
  core::InputEvent event;
  Swipe swipe = Swipe::kNone;
};

// Recognizes taps and swipes in a menu. docs/menus.md describes the gestures.
//
// In a list, Read() returns a tap when the finger lifts. On a page of controls,
// Read() returns each event immediately, so that a slider can follow the
// finger. The exception is a finger that lands at the left edge, where a swipe
// to go back can begin. Read() returns nothing while a gesture is not complete,
// or if a drag is not a swipe. It also returns
// nothing for a held button, except in a list of several pages.
class MenuFinger final {
 public:
  std::optional<MenuInput> Read(const core::InputEvent& event, MenuGestures gestures) noexcept;
  void Cancel() noexcept { landing_.reset(); }

 private:
  std::optional<core::InputEvent> landing_;
};

}  // namespace bn::ui
