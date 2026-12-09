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

namespace bn::reader {

enum class Action : std::uint8_t {
  kNone,
  kNext,
  kPrevious,
  kNextChapter,
  kPreviousChapter,
  kMenu,  // Opens the menu, or closes it: no button on the X4 produces it yet.
  kSelect,
  kBack,
};

// "none", "next", "previous", "next chapter", "previous chapter", "menu",
// "select", "back".
const char* ActionName(Action action) noexcept;

// The action that an event of the device's buttons produces.
Action ActionOf(const core::InputEvent& event) noexcept;

}  // namespace bn::reader
