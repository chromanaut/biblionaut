#include "ui/screen_input.h"

#include <cstddef>
#include <optional>
#include <string_view>

#include "core/log_line.h"

namespace bn::ui {

core::InputEvent EventOf(const ScreenPress& press) noexcept {
  if (press.bezelTap) {
    return {.timeUs = press.press.atUs, .kind = core::InputEventKind::kBezelTap};
  }
  return {.timeUs = press.press.atUs,
          .button = press.press.button,
          .kind = press.touch ? core::InputEventKind::kTouch : core::InputEventKind::kPress,
          .across = press.across,
          .down = press.down};
}

void LogTouch(core::TraceStream& stream, std::string_view who, const ScreenPress& touch, std::string_view where,
              std::string_view what, std::size_t item) noexcept {
  core::LogLine line;
  line.Text(who)
      .Text(touch.swipe == Swipe::kRight  ? ": a swipe right from "
            : touch.swipe == Swipe::kUp   ? ": a swipe up from "
            : touch.swipe == Swipe::kDown ? ": a swipe down from "
                                          : ": a touch at ")
      .Number(touch.across)
      .Text("/")
      .Number(touch.down)
      .Text(" ")
      .Text(where)
      .Text(": ")
      .Text(what);
  if (item != 0) {
    line.Text(" ").Number(item);
  }
  stream.SendText(line.View());
}

ScreenInput::EdgeResult ScreenInput::FollowEdge(const core::InputEvent& event) noexcept {
  if (edge_ == Edge::kNone || !core::IsFinger(event.kind)) {
    return {};
  }
  if (event.kind == core::InputEventKind::kTouchCancel) {
    CancelEdge();
    return {.consumed = true, .press = std::nullopt};
  }
  if (event.kind == core::InputEventKind::kTouch) {
    const bool tap = edge_ == Edge::kLanded;
    CancelEdge();
    return tap ? EdgeResult{.press = landing_} : EdgeResult{};
  }
  const bool lift = event.kind == core::InputEventKind::kTouchLift;
  if (edge_ == Edge::kLanded) {
    if (SwipedDown(landing_.across, landing_.down, event.across, event.down)) {
      edge_ = lift ? Edge::kNone : Edge::kSwiped;
      landing_.action = Action::kMenu;
      landing_.swipe = Swipe::kDown;
      return {.consumed = true, .press = landing_};
    }
    if (lift) {
      CancelEdge();
      return {.consumed = true, .press = landing_};
    }
  } else if (lift) {
    CancelEdge();
  }
  return {.consumed = true, .press = std::nullopt};
}

std::optional<ScreenPress> ScreenInput::Read(const core::InputEvent& event, bool onPage, Swipe swipe) noexcept {
  if (event.kind == core::InputEventKind::kBezelTap) {
    if (!onPage) {
      return std::nullopt;
    }
    return ScreenPress{.action = Action::kMenu, .press = {.atUs = event.timeUs}, .bezelTap = true};
  }
  const bool touch = event.kind == core::InputEventKind::kTouch;
  const Action action = ActionOf(event);
  if (action == Action::kNone && !touch) {
    return std::nullopt;
  }
  const ScreenPress press = {.action = action,
                             .press = {.atUs = event.timeUs, .button = event.button},
                             .touch = touch,
                             .swipe = swipe,
                             .across = event.across,
                             .down = event.down};
  if (touch && onPage && OnSwipeEdge(event.down)) {
    edge_ = Edge::kLanded;
    landing_ = press;
    return std::nullopt;
  }
  return press;
}

bool ScreenInput::Push(const ScreenPress& press) noexcept {
  if (count_ == kCapacity) {
    return false;
  }
  waiting_[(at_ + count_) % kCapacity] = press;
  ++count_;
  return true;
}

ScreenPress ScreenInput::Pop() noexcept {
  const ScreenPress oldest = waiting_[at_];
  at_ = (at_ + 1) % kCapacity;
  --count_;
  return oldest;
}

void ScreenInput::Shown(Destination where, std::uint64_t shownAtUs) noexcept {
  // While the screen waits for a list, the panel may first show a page from a
  // page turn that was already in progress. That page does not end the wait.
  // While the screen waits for a page, a button may open a list instead, which
  // does end the wait.
  if (pending_ && (*pending_ == where || where == Destination::kList)) {
    tapsFromUs_ = shownAtUs;
    pending_.reset();
  }
}

bool ScreenInput::DiscardEarlyTap() noexcept {
  if (!TouchNext() || waiting_[at_].swipe != Swipe::kNone || waiting_[at_].press.atUs >= tapsFromUs_) {
    return false;
  }
  Pop();
  return true;
}

ScreenPress ScreenInput::PopForPage(core::TraceStream& stream, std::string_view who) noexcept {
  ScreenPress oldest = Pop();
  if (oldest.touch) {
    if (oldest.swipe == Swipe::kNone) {
      oldest.action = PageTouchAction(oldest.across);
    }
    LogTouch(stream, who, oldest, "on the page", ActionName(oldest.action));
  }
  return oldest;
}

std::optional<core::InputEvent> ScreenInput::NextInput() noexcept {
  // The reader made a swipe for the previous screen. As an event, it would
  // become a tap, which could open a book in the library.
  while (!Empty() && waiting_[at_].swipe != Swipe::kNone) {
    Pop();
  }
  if (Empty()) {
    return std::nullopt;
  }
  return EventOf(Pop());
}

}  // namespace bn::ui
