#include "reader/actions.h"

#include <cstdint>
#include <cstdlib>
#include <optional>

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

Action PageTouchAction(std::uint16_t across) noexcept {
  constexpr std::uint16_t kThird = 333;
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

std::optional<MenuInput> MenuFinger::Read(const core::InputEvent& event, bool paged) noexcept {
  using enum core::InputEventKind;
  if (!paged || !core::IsFinger(event.kind)) {
    if (!paged || event.kind == kPress) {
      Cancel();
    }
    return MenuInput{.event = event};
  }
  if (event.kind == kTouch) {
    landing_ = event;
    return std::nullopt;
  }
  if (event.kind == kTouchCancel || !landing_) {
    Cancel();
    return std::nullopt;
  }
  const auto start = *landing_;
  const int vertical = event.down - start.down;
  const int horizontal = std::abs(event.across - start.across);
  if (std::abs(vertical) >= kSwipeLength && std::abs(vertical) > horizontal) {
    Cancel();  // Further moves and the lift cannot turn a second page.
    return MenuInput{.event = start, .swipe = vertical < 0 ? Swipe::kUp : Swipe::kDown};
  }
  if (horizontal >= kSwipeLength) {
    Cancel();  // A sideways drag must not choose the row it started on.
  } else if (event.kind == kTouchLift) {
    Cancel();
    return MenuInput{.event = start};
  }
  return std::nullopt;
}

}  // namespace bn::reader
