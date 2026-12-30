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

// A button's press, a held button, a tap, or a swipe that waits in the queue. A
// held button follows its own press, and has the action kSkipAhead or kSkipBack.
// A tap and a swipe have the position and the time of the finger's landing. A
// swipe down from the top of a book's page has the action kMenu, and a swipe in
// a menu has the action kNone.
struct ScreenPress {
  Action action = Action::kNone;
  GlyphPanel::Press press = {};
  bool touch = false;
  Swipe swipe = Swipe::kNone;
  bool bezelTap = false;  // From the menu key, without a position.
  std::uint16_t across = 0;
  std::uint16_t down = 0;
};

// Returns whether `press` is a held button (HoldActionOf()).
constexpr bool IsHold(const ScreenPress& press) noexcept {
  return press.action == Action::kSkipAhead || press.action == Action::kSkipBack;
}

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
// The reader aims a tap at what the panel shows. To drop the taps that come too
// early for a new list or page, call DropTapsUntilShown() when you draw it, pass
// the panel's time to Shown(), and call Ready() before each Pop().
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
  // Returns the press for a button's press, a held button, or a landing, and
  // nothing for other events. `onPage` is whether the panel shows a book's page.
  // Read() then also returns a press for a tap of the menu key. It returns
  // nothing for a landing on the top edge, and FollowEdge() follows the finger.
  // It ignores a held button on a book's page, and also if the newest press in
  // the queue is a touch or another button's press.
  [[nodiscard]] std::optional<ScreenPress> Read(const core::InputEvent& event, bool onPage,
                                                Swipe swipe = Swipe::kNone) noexcept;

  bool Empty() const noexcept { return count_ == 0; }
  bool TouchNext() const noexcept { return !Empty() && waiting_[at_].touch; }
  [[nodiscard]] bool Push(const ScreenPress& press) noexcept;
  // Removes the oldest press and returns it. The queue must not be empty.
  ScreenPress Pop() noexcept;
  // Call one of these two when the screen is about to show another list or page.
  // Ready() then drops the taps that land before the panel shows it. After the
  // second function, Ready() also drops the button presses that turn a page. Use
  // that one for a page that the reader chose: a page turn would leave it before
  // the reader has seen it. A swipe and a tap of the menu key always count,
  // because the reader does not aim them at anything.
  void DropTapsUntilShown() noexcept {
    tapsFromUs_ = kNever;
    turnsFromUs_ = 0;
  }
  void DropTapsAndTurnsUntilShown() noexcept {
    tapsFromUs_ = kNever;
    turnsFromUs_ = kNever;
  }
  // Takes the time at which the panel showed the page in black and white, or 0
  // if it has not shown it yet (GlyphPanel::ShownAtUs()). Presses count from that
  // time, also while the panel adds the grays. If the screen draws the same page
  // again, the first time stays.
  void Shown(std::uint64_t shownAtUs) noexcept;
  // Drops the early presses at the head of the queue, each with its hold, and
  // returns whether a press is left. Call this before each press that you take,
  // because one press can decide whether the next is early. For example, Confirm
  // can open the menu over a page that is not shown yet, and Down then moves the
  // mark.
  [[nodiscard]] bool Ready() noexcept;
  // Removes the oldest press, returns it, and logs it if it is a touch. A tap
  // gets the action of its position on a book's page (PageTouchAction()). Also
  // removes the hold that follows the press, because a book's page ignores it.
  ScreenPress PopForPage(core::TraceStream& stream, std::string_view who) noexcept;
  // Removes the next button's press and returns it for the screen that follows,
  // or returns nothing if none is left. Drops the touches and the holds, because
  // the reader made them on this screen.
  std::optional<core::InputEvent> NextInput() noexcept;
  // Empties the queue, but still follows a finger on the top edge: when it
  // lifts, it can restart a panel that failed.
  void ClearQueue() noexcept {
    menuFinger_.Cancel();
    tapsFromUs_ = 0;
    turnsFromUs_ = 0;
    at_ = 0;
    count_ = 0;
  }

 private:
  // The value of tapsFromUs_ and turnsFromUs_ until Shown() receives the time.
  static constexpr std::uint64_t kNever = UINT64_MAX;
  // Returns whether `press` came before the panel showed the page that the press
  // would act on.
  bool Early(const ScreenPress& press) const noexcept;
  // Removes the oldest press and the hold that follows it, and returns the press.
  ScreenPress PopWithHold() noexcept;

  std::array<ScreenPress, kCapacity> waiting_{};
  std::size_t at_ = 0;
  std::size_t count_ = 0;
  enum class Edge : std::uint8_t { kNone, kLanded, kSwiped };
  Edge edge_ = Edge::kNone;
  ScreenPress landing_;
  MenuFinger menuFinger_;
  // The times from which taps, and buttons that turn a page, count.
  std::uint64_t tapsFromUs_ = 0;
  std::uint64_t turnsFromUs_ = 0;
};

}  // namespace bn::ui
