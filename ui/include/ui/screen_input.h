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

// A press, or a touch and where it landed (core::InputEvent), as the book
// viewer and the library keep one until they can handle it. A page swipe
// carries kMenu.
// A swipe on a paged list carries only its direction.
struct ScreenPress {
  Action action = Action::kNone;
  GlyphPanel::Press press = {};
  bool touch = false;
  Swipe swipe = Swipe::kNone;
  bool bezelTap = false;  // Opens the menu without a position on the page.
  std::uint16_t across = 0;
  std::uint16_t down = 0;
};

// The event that `press` was read from. A swipe's event is its landing.
core::InputEvent EventOf(const ScreenPress& press) noexcept;

// Logs where a touch landed, in a line that begins with `who`, the screen's
// name: `where` (on the page or in the menu), and what
// it meant there: an action's name, or what it landed on in the menu, with
// the item's number from 1 if `item` is not zero.
void LogTouch(core::TraceStream& stream, std::string_view who, const ScreenPress& touch, std::string_view where,
              std::string_view what, std::size_t item = 0) noexcept;

// Input for one reading session, or for the library. Track a possible swipe
// before routing events to live controls. Keep taps as coordinates until the
// page or menu that will receive them is known. The library has no page, so it
// neither calls FollowEdge() nor reads an event as one on a page. See
// docs/screen-input.md.
class ScreenInput final {
 public:
  static constexpr std::size_t kCapacity = 16;

  // A new landing can finish an earlier tap whose lift was lost. In that
  // case the tap comes first and the new event still needs handling.
  struct EdgeResult {
    bool consumed = false;
    std::optional<ScreenPress> press;
  };
  [[nodiscard]] EdgeResult FollowEdge(const core::InputEvent& event) noexcept;
  void CancelEdge() noexcept { edge_ = Edge::kNone; }
  // Resolve menu gestures before a touch can change a live control.
  std::optional<MenuInput> FollowMenu(const core::InputEvent& event, MenuGestures gestures) noexcept {
    return menuFinger_.Read(event, gestures);
  }
  [[nodiscard]] std::optional<ScreenPress> Read(const core::InputEvent& event, bool onPage,
                                                Swipe swipe = Swipe::kNone) noexcept;

  bool Empty() const noexcept { return count_ == 0; }
  bool TouchNext() const noexcept { return !Empty() && waiting_[at_].touch; }
  [[nodiscard]] bool Push(const ScreenPress& press) noexcept;
  // Pop requires a waiting press. The menu uses the original coordinates.
  ScreenPress Pop() noexcept;
  // A swipe can arrive as two contacts. Use the time the destination
  // first appeared to reject a second landing on the old picture.
  enum class Destination : std::uint8_t { kList, kPage };
  void SwipedTo(Destination where) noexcept { pending_ = where; }
  bool WaitingForPage() const noexcept { return pending_ == Destination::kPage; }
  void Shown(Destination where, std::uint64_t shownAtUs) noexcept;
  bool DiscardEarlyTap() noexcept;
  // For a page that a tap turns: a tap becomes the action of where it landed
  // (PageTouchAction()), and the log says so (LogTouch()).
  ScreenPress PopForPage(core::TraceStream& stream, std::string_view who) noexcept;
  std::optional<core::InputEvent> NextInput() noexcept;
  // A finger may still lift after a panel failure and request a restart.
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
