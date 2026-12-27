#pragma once

#include <cstdint>
#include <optional>

#include "core/input.h"

// What the person reading requests from a screen, on whatever device: the next
// thing and the one before it, the next chapter and the one before it, the
// menu, select and back. A screen written in terms of actions works on any
// device whose buttons, or whose keys and touch, are mapped to them.
//
// On the X4 and the X3: Down and Up are next and previous, Right and Left
// the next and previous chapter, Confirm is select (which on a page of a
// book opens the menu), and Back is back. The T5's two buttons act as Right
// and Left. The Power button belongs to the application and produces no
// action for a screen.
// An action is the press of its button: a release, and a held button,
// produce no action.
//
// On a touch screen that reports where a finger lands (the T5, PaperS3
// and Metalio), a touch on a page of a book produces an action by where it lands
// (PageTouchAction()), and a touch in a menu acts on what it lands on
// (Menu::Tap()). A finger that lands on the top edge of a page and slides
// down opens the menu (SwipedDown()).

namespace bn::ui {

enum class Action : std::uint8_t {
  kNone,
  kNext,
  kPrevious,
  kNextChapter,
  kPreviousChapter,
  kMenu,  // Opens the menu, or closes it: a swipe down from the top of a page produces it, and no button yet.
  kSelect,
  kBack,
};

// "none", "next", "previous", "next chapter", "previous chapter", "menu",
// "select", "back".
const char* ActionName(Action action) noexcept;

// The action that an event of the device's buttons produces. A touch
// produces none.
Action ActionOf(const core::InputEvent& event) noexcept;

// A tap turns back on the left third and forward everywhere else.
// Across is in thousandths of the page width in reading orientation.
Action PageTouchAction(std::uint16_t across) noexcept;

// The top edge of a page, in thousandths of the page down from its top: a
// finger that lands there may be beginning a swipe down.
constexpr std::uint16_t kSwipeEdge = 100;
// How far down a finger slides from where it landed, in thousandths of the
// page, to be a swipe.
constexpr std::uint16_t kSwipeLength = 100;

// Where a swipe down from the top of a page begins, and how long it is.
struct SwipeChoices {
  std::uint16_t edge = kSwipeEdge;
  std::uint16_t length = kSwipeLength;
};

// Whether a finger that lands `down` thousandths of the page from its top
// lands on the top edge, where it may begin a swipe.
bool OnSwipeEdge(std::uint16_t down, const SwipeChoices& choices = {}) noexcept;

// Whether a finger that landed at `fromAcross` and `fromDown` and is now at
// `across` and `down` has swiped down: it has slid at least the swipe's
// length down, and further down than across.
bool SwipedDown(std::uint16_t fromAcross, std::uint16_t fromDown, std::uint16_t across, std::uint16_t down,
                const SwipeChoices& choices = {}) noexcept;

enum class Swipe : std::uint8_t { kNone, kUp, kDown, kRight };

struct MenuGestures {
  bool list = false;  // Even a single page of rows must distinguish taps from drags.
  bool paged = false;
  bool leftEdge = false;
};

// A press or tap, or the landing and direction of a menu swipe.
struct MenuInput {
  core::InputEvent event;
  Swipe swipe = Swipe::kNone;
};

// List taps resolve on lift. Paged lists also accept vertical swipes. Track rightward swipes from the
// left edge separately so that the menu can check for a visible Back
// button. Other touches pass through immediately for live sliders.
class MenuFinger final {
 public:
  std::optional<MenuInput> Read(const core::InputEvent& event, MenuGestures gestures) noexcept;
  void Cancel() noexcept { landing_.reset(); }

 private:
  std::optional<core::InputEvent> landing_;
};

}  // namespace bn::ui
