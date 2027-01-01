#pragma once

#include <cstdint>
#include <optional>

#include "books/page_route.h"
#include "ui/glyph_panel.h"

namespace bn::reader {

// Remembers, after the panel has failed, which page to show and whether a press
// has requested a restart. docs/panel-recovery.md explains the design.
//
// Call Failed() when the panel fails, and Request() for each press while Down()
// is true. While Requested() is true, restart the panel and pass the result to
// Tried(). Used by one task.
class PanelRecovery final {
 public:
  using Asked = PageRoute::Asked;
  // The request to handle after the restart.
  struct Resume {
    Asked destination = Asked::kReturn;
    ui::GlyphPanel::Press press;
  };

  bool Down() const noexcept { return state_ != State::kUp; }
  bool Requested() const noexcept { return state_ == State::kRequested; }

  // Returns whether the reader made a press that the viewer has not handled.
  // Call this before closing the menu, which can also set `pending`.
  // `press.asked` is true for a request from the tour, which is not a press.
  static bool PressWaiting(bool queued, Asked pending, ui::GlyphPanel::Press press) noexcept;
  // Records a failure. `afterMenu` is the pending request after the menu has
  // closed.
  void Failed(Asked afterMenu, bool pressWaiting) noexcept;
  void Request(ui::GlyphPanel::Press press) noexcept;
  // Records an attempt to restart the panel. If it succeeded, returns the
  // request to handle. Otherwise, returns nothing, and waits for another press.
  [[nodiscard]] std::optional<Resume> Tried(bool started) noexcept;

 private:
  enum class State : std::uint8_t { kUp, kWaiting, kRequested };
  State state_ = State::kUp;
  Resume resume_;
};

}  // namespace bn::reader
