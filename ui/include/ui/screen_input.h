#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "core/input.h"
#include "core/trace_stream.h"
#include "ui/actions.h"
#include "ui/glyph_panel.h"

namespace bn::ui {

// A button's press, a tap, or a swipe that waits in the queue. A tap and a
// swipe have the position and the time of the finger's landing. A swipe down
// from the top of a book's page has the action kMenu, and a swipe in a menu has
// the action kNone.
struct ScreenPress {
  Action action = Action::kNone;
  GlyphPanel::Press press = {};
  bool touch = false;
  Swipe swipe = Swipe::kNone;
  bool bezelTap = false;  // From the menu key, without a position.
  std::uint16_t across = 0;
  std::uint16_t down = 0;
};

// Returns the event from which Read() made `press`. For a swipe, this is the
// finger's landing.
core::InputEvent EventOf(const ScreenPress& press) noexcept;

// Logs a touch, in a line that begins with `who`, the name of the screen.
// `where` is what the panel showed, such as "on the page". `what` is the
// action, or the part of the menu under the finger. `item` is the number of the
// menu's item, from 1, or 0 for no item.
void LogTouch(core::TraceStream& stream, std::string_view who, const ScreenPress& touch, std::string_view where,
              std::string_view what, std::size_t item = 0) noexcept;

// Recognizes a finger's gestures, and queues presses, taps, and swipes until
// the screen can act on them. docs/screen-input.md explains the order of the
// calls.
//
// Pass each event to FollowEdge(), and then to FollowMenu(). Pass the event
// that FollowMenu() returns to a page of controls, if the page takes events, or
// else to Read(). Push() each press that FollowEdge() and Read() return. A
// screen without a book's page does not call FollowEdge(), and passes false for
// `onPage`.
//
// Used by one task.
class ScreenInput final {
 public:
  static constexpr std::size_t kCapacity = 16;

  // If `press` has a value, push it. If `consumed` is false, the caller must
  // still handle the event, even if `press` has a value. Both occur together if
  // the touch panel did not report a lift: the next landing then completes the
  // previous tap.
  struct EdgeResult {
    bool consumed = false;
    std::optional<ScreenPress> press;
  };
  [[nodiscard]] EdgeResult FollowEdge(const core::InputEvent& event) noexcept;
  void CancelEdge() noexcept { edge_ = Edge::kNone; }
  // Recognizes taps and swipes in a menu. Returns nothing while the gesture is
  // not complete. Call this before a control can act on the event.
  std::optional<MenuInput> FollowMenu(const core::InputEvent& event, MenuGestures gestures) noexcept {
    return menuFinger_.Read(event, gestures);
  }
  // Returns the press for a button's press or for a landing, and nothing for
  // other events. `onPage` is whether the panel shows a book's page. Read()
  // then also returns a press for a tap of the menu key. It returns nothing for
  // a landing on the top edge, and FollowEdge() follows the finger.
  [[nodiscard]] std::optional<ScreenPress> Read(const core::InputEvent& event, bool onPage,
                                                Swipe swipe = Swipe::kNone) noexcept;

  bool Empty() const noexcept { return count_ == 0; }
  bool TouchNext() const noexcept { return !Empty() && waiting_[at_].touch; }
  [[nodiscard]] bool Push(const ScreenPress& press) noexcept;
  // Removes the oldest press and returns it. The queue must not be empty.
  ScreenPress Pop() noexcept;
  // The touch panel can report one swipe as two contacts. After a swipe that
  // leads to another list or page, call SwipedTo(). DiscardEarlyTap() then
  // removes a tap that landed before the panel first showed the destination
  // (Shown()).
  enum class Destination : std::uint8_t { kList, kPage };
  void SwipedTo(Destination where) noexcept { pending_ = where; }
  bool WaitingForPage() const noexcept { return pending_ == Destination::kPage; }
  void Shown(Destination where, std::uint64_t shownAtUs) noexcept;
  bool DiscardEarlyTap() noexcept;
  // Removes the oldest press, returns it, and logs it if it is a touch. A tap
  // gets the action of its position on a book's page (PageTouchAction()).
  ScreenPress PopForPage(core::TraceStream& stream, std::string_view who) noexcept;
  std::optional<core::InputEvent> NextInput() noexcept;
  // Empties the queue, but still follows a finger on the top edge: when it
  // lifts, it can restart a panel that failed.
  void ClearQueue() noexcept {
    menuFinger_.Cancel();
    pending_.reset();
    tapsFromUs_ = 0;
    at_ = 0;
    count_ = 0;
  }

 private:
  std::array<ScreenPress, kCapacity> waiting_{};
  std::size_t at_ = 0;
  std::size_t count_ = 0;
  enum class Edge : std::uint8_t { kNone, kLanded, kSwiped };
  Edge edge_ = Edge::kNone;
  ScreenPress landing_;
  MenuFinger menuFinger_;
  std::uint64_t tapsFromUs_ = 0;
  std::optional<Destination> pending_;
};

}  // namespace bn::ui
