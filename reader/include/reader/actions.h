#pragma once

#include <cstdint>

#include "core/input.h"

// What a reader asks of a screen, whatever device it has in hand: the next
// thing and the one before, the chapter after and the one before, the
// menu, select and back. A screen that speaks of actions works on any
// device whose buttons, or whose keys and touch, are given to these.
//
// On the X4 and the X3: Down and Up are next and previous, Right and Left
// the chapter after and before, Confirm is select (which on a page of a
// book opens the menu), and Back is back. The T5's two buttons act as Right
// and Left. The Power button belongs to the application and produces no
// action for a screen.
// An action is the press of its button: a release, and a button held, ask
// for nothing.

namespace bn::reader {

enum class Action : std::uint8_t {
  kNone,
  kNext,
  kPrevious,
  kNextChapter,
  kPreviousChapter,
  kMenu,  // Opens the menu, or closes it: no button of the X4's is it yet.
  kSelect,
  kBack,
};

// "none", "next", "previous", "next chapter", "previous chapter", "menu",
// "select", "back".
const char* ActionName(Action action) noexcept;

// What an event of the device's buttons asks for.
Action ActionOf(const core::InputEvent& event) noexcept;

}  // namespace bn::reader
