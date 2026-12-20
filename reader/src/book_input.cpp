#include "reader/book_input.h"

#include <cstddef>
#include <optional>
#include <string_view>

#include "reader/log_line.h"

namespace bn::reader {

void LogTouch(core::TraceStream& stream, const BookPress& touch, std::string_view where, std::string_view what,
              std::size_t item) noexcept {
  LogLine line;
  line.Text(touch.swipe == Swipe::kUp     ? "book: a swipe up from "
            : touch.swipe == Swipe::kDown ? "book: a swipe down from "
                                          : "book: a touch at ")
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

BookInput::EdgeResult BookInput::FollowEdge(const core::InputEvent& event) noexcept {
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

std::optional<BookPress> BookInput::Read(const core::InputEvent& input, bool onPage, bool pagedMenu) noexcept {
  const auto gesture = menuFinger_.Read(input, pagedMenu);
  if (!gesture) {
    return std::nullopt;
  }
  const auto& event = gesture->event;
  if (event.kind == core::InputEventKind::kBezelTap) {
    if (!onPage) {
      return std::nullopt;
    }
    return BookPress{.action = Action::kMenu, .press = {.atUs = event.timeUs}, .bezelTap = true};
  }
  const bool touch = event.kind == core::InputEventKind::kTouch;
  const Action action = ActionOf(event);
  if (action == Action::kNone && !touch) {
    return std::nullopt;
  }
  const BookPress press = {.action = action,
                           .press = {.atUs = event.timeUs, .button = event.button},
                           .touch = touch,
                           .swipe = gesture->swipe,
                           .across = event.across,
                           .down = event.down};
  if (touch && onPage && OnSwipeEdge(event.down)) {
    edge_ = Edge::kLanded;
    landing_ = press;
    return std::nullopt;
  }
  return press;
}

bool BookInput::Push(const BookPress& press) noexcept {
  if (count_ == kCapacity) {
    return false;
  }
  waiting_[(at_ + count_) % kCapacity] = press;
  ++count_;
  return true;
}

BookPress BookInput::Pop() noexcept {
  const BookPress oldest = waiting_[at_];
  at_ = (at_ + 1) % kCapacity;
  --count_;
  return oldest;
}

BookPress BookInput::PopForPage(core::TraceStream& stream) noexcept {
  BookPress oldest = Pop();
  if (oldest.touch) {
    if (oldest.swipe == Swipe::kNone) {
      oldest.action = PageTouchAction(oldest.across);
    }
    LogTouch(stream, oldest, "on the page", ActionName(oldest.action));
  }
  return oldest;
}

std::optional<core::InputEvent> BookInput::NextInput() noexcept {
  // A swipe belongs to the previous screen. Never hand it to the
  // library as a tap on a book.
  while (!Empty() && waiting_[at_].swipe != Swipe::kNone) {
    Pop();
  }
  if (Empty()) {
    return std::nullopt;
  }
  const BookPress next = Pop();
  if (next.bezelTap) {
    return core::InputEvent{.timeUs = next.press.atUs, .kind = core::InputEventKind::kBezelTap};
  }
  return core::InputEvent{.timeUs = next.press.atUs,
                          .button = next.press.button,
                          .kind = next.touch ? core::InputEventKind::kTouch : core::InputEventKind::kPress,
                          .across = next.across,
                          .down = next.down};
}

}  // namespace bn::reader
