#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "core/input.h"
#include "core/trace_stream.h"
#include "reader/actions.h"
#include "reader/glyph_panel.h"

namespace bn::reader {

// A press, or a touch and where it landed (core::InputEvent), as the book
// viewer keeps one until it can handle it. A swipe down from the top of a
// page is a touch that opens the menu from a page, and does nothing in the
// menu, which is already open.
struct BookPress {
  Action action = Action::kNone;
  GlyphPanel::Press press = {};
  bool touch = false;
  bool swipe = false;
  bool bezelTap = false;  // Opens the menu without a position on the page.
  std::uint16_t across = 0;
  std::uint16_t down = 0;
};

// Logs where a touch landed, `where` (on the page or in the menu), and what
// it meant there: an action's name, or what it landed on in the menu, with
// the item's number from 1 if `item` is not zero.
void LogTouch(core::TraceStream& stream, const BookPress& touch, std::string_view where, std::string_view what,
              std::size_t item = 0) noexcept;

// Input for one reading session. Track a possible swipe before routing
// events to live controls. Keep taps as coordinates until the page or menu
// that will receive them is known. See docs/book-input.md.
class BookInput final {
 public:
  static constexpr std::size_t kCapacity = 16;

  // A new landing can finish an earlier tap whose lift was lost. In that
  // case the tap comes first and the new event still needs handling.
  struct EdgeResult {
    bool consumed = false;
    std::optional<BookPress> press;
  };
  [[nodiscard]] EdgeResult FollowEdge(const core::InputEvent& event) noexcept;
  void CancelEdge() noexcept { edge_ = Edge::kNone; }
  // Only a page accepts a swipe. A menu tap or a tap to restart the panel
  // acts immediately, even at the top edge.
  [[nodiscard]] std::optional<BookPress> Read(const core::InputEvent& event, bool onPage) noexcept;

  bool Empty() const noexcept { return count_ == 0; }
  bool TouchNext() const noexcept { return !Empty() && waiting_[at_].touch; }
  [[nodiscard]] bool Push(const BookPress& press) noexcept;
  // Pop requires a waiting press. The menu uses the original coordinates.
  BookPress Pop() noexcept;
  BookPress PopForPage(core::TraceStream& stream) noexcept;
  std::optional<core::InputEvent> NextInput() noexcept;
  // A finger may still lift after a panel failure and request a restart.
  void ClearQueue() noexcept {
    at_ = 0;
    count_ = 0;
  }

 private:
  std::array<BookPress, kCapacity> waiting_{};
  std::size_t at_ = 0;
  std::size_t count_ = 0;
  enum class Edge : std::uint8_t { kNone, kLanded, kSwiped };
  Edge edge_ = Edge::kNone;
  BookPress landing_;
};

}  // namespace bn::reader
