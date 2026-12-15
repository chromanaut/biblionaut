#pragma once

#include <cstdint>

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
// On a touch screen that reports where a finger lands (the T5 and the
// PaperS3), a touch on a page of a book produces an action by where it lands
// (PageTouchAction()), and a touch in a menu acts on what it lands on
// (Menu::Tap()). A finger that lands on the top edge of a page and slides
// down opens the menu (SwipedDown()).

namespace bn::reader {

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

// The action that a touch on a page produces, where it lands in thousandths
// of the page across and down (core::InputEvent): the menu in the middle of
// the page (its middle third across and down), previous on the rest of its
// left third, and next everywhere else.
Action PageTouchAction(std::uint16_t across, std::uint16_t down) noexcept;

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

// The X4's button that a touch at `across` and `down` stands for, for a
// screen that reads buttons and not touches: the button of the action that
// PageTouchAction() returns there (Confirm in the middle of the page, Up on
// the rest of its left third, and Down everywhere else).
core::Button TouchButton(std::uint16_t across, std::uint16_t down) noexcept;

}  // namespace bn::reader
