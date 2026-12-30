#include "ui/actions.h"

#include <cstdint>
#include <cstdlib>
#include <optional>

#include "core/input.h"

namespace bn::ui {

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
    case Action::kSkipAhead:
      return "skip ahead";
    case Action::kSkipBack:
      return "skip back";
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

Action HoldActionOf(const core::InputEvent& event) noexcept {
  if (event.kind != core::InputEventKind::kHold) {
    return Action::kNone;
  }
  switch (event.button) {
    case core::Button::kRight:
    case core::Button::kDown:
      return Action::kSkipAhead;
    case core::Button::kLeft:
    case core::Button::kUp:
      return Action::kSkipBack;
    case core::Button::kConfirm:
    case core::Button::kBack:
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

std::optional<MenuInput> MenuFinger::Read(const core::InputEvent& event, MenuGestures gestures) noexcept {
  using enum core::InputEventKind;
  if (event.kind == kHold && !gestures.paged) {
    return std::nullopt;
  }
  if (event.kind == kTouch || event.kind == kPress) {
    Cancel();
  }
  const bool list = gestures.list || gestures.paged;
  if (event.kind == kTouch && (list || (gestures.leftEdge && event.across < kSwipeEdge))) {
    landing_ = event;
    return std::nullopt;
  }
  if (!landing_ && list && core::IsFinger(event.kind)) {
    return std::nullopt;
  }
  if (!landing_ || !core::IsFinger(event.kind)) {
    return MenuInput{.event = event};
  }
  if (event.kind == kTouchCancel) {
    Cancel();
    return std::nullopt;
  }
  const auto start = *landing_;
  const int vertical = event.down - start.down;
  const int horizontal = event.across - start.across;
  if (std::abs(vertical) >= kSwipeLength || std::abs(horizontal) >= kSwipeLength) {
    Cancel();  // At most one gesture for each landing, even at the ends of the list.
    if (gestures.paged && std::abs(vertical) > std::abs(horizontal)) {
      return MenuInput{.event = start, .swipe = vertical < 0 ? Swipe::kUp : Swipe::kDown};
    }
    if (gestures.leftEdge && start.across < kSwipeEdge && horizontal > std::abs(vertical)) {
      return MenuInput{.event = start, .swipe = Swipe::kRight};
    }
    return std::nullopt;  // A drag in another direction must not choose a row.
  }
  if (event.kind == kTouchLift) {
    Cancel();
    return MenuInput{.event = start};
  }
  return std::nullopt;
}

}  // namespace bn::ui
