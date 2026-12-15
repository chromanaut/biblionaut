#include "reader/actions.h"

#include <cstdint>

#include "core/input.h"

namespace bn::reader {

const char* ActionName(Action action) noexcept {
  switch (action) {
    case Action::kNone:
      return "none";
    case Action::kNext:
      return "next";
    case Action::kPrevious:
      return "previous";
    case Action::kNextChapter:
      return "next chapter";
    case Action::kPreviousChapter:
      return "previous chapter";
    case Action::kMenu:
      return "menu";
    case Action::kSelect:
      return "select";
    case Action::kBack:
      return "back";
  }
  return "?";
}

Action ActionOf(const core::InputEvent& event) noexcept {
  if (event.kind != core::InputEventKind::kPress) {
    return Action::kNone;
  }
  switch (event.button) {
    case core::Button::kDown:
      return Action::kNext;
    case core::Button::kUp:
      return Action::kPrevious;
    case core::Button::kRight:
      return Action::kNextChapter;
    case core::Button::kLeft:
      return Action::kPreviousChapter;
    case core::Button::kConfirm:
      return Action::kSelect;
    case core::Button::kBack:
      return Action::kBack;
    case core::Button::kPower:
      break;
  }
  return Action::kNone;
}

Action PageTouchAction(std::uint16_t across, std::uint16_t down) noexcept {
  constexpr std::uint16_t kThird = 333;
  constexpr std::uint16_t kTwoThirds = 667;
  if (across >= kThird && across < kTwoThirds && down >= kThird && down < kTwoThirds) {
    return Action::kMenu;
  }
  return across < kThird ? Action::kPrevious : Action::kNext;
}

bool OnSwipeEdge(std::uint16_t down, const SwipeChoices& choices) noexcept { return down < choices.edge; }

bool SwipedDown(std::uint16_t fromAcross, std::uint16_t fromDown, std::uint16_t across, std::uint16_t down,
                const SwipeChoices& choices) noexcept {
  if (down < fromDown) {
    return false;
  }
  const int slidDown = down - fromDown;
  const int slidAcross = across > fromAcross ? across - fromAcross : fromAcross - across;
  return slidDown >= choices.length && slidDown > slidAcross;
}

core::Button TouchButton(std::uint16_t across, std::uint16_t down) noexcept {
  switch (PageTouchAction(across, down)) {
    case Action::kMenu:
      return core::Button::kConfirm;
    case Action::kPrevious:
      return core::Button::kUp;
    case Action::kNone:
    case Action::kNext:
    case Action::kNextChapter:
    case Action::kPreviousChapter:
    case Action::kSelect:
    case Action::kBack:
      break;
  }
  return core::Button::kDown;
}

}  // namespace bn::reader
