#pragma once

#include <cstdint>
#include <optional>

#include "reader/page_route.h"
#include "ui/glyph_panel.h"

namespace bn::reader {

// A failed panel waits for a real press before each restart. Preserve the
// destination across repeated failures. See docs/panel-recovery.md.
class PanelRecovery final {
 public:
  using Asked = PageRoute::Asked;
  struct Resume {
    Asked destination = Asked::kReturn;
    ui::GlyphPanel::Press press;
  };

  bool Down() const noexcept { return state_ != State::kUp; }
  bool Requested() const noexcept { return state_ == State::kRequested; }

  // Decide whether a press was waiting before closing the menu, which
  // can set the request for the page to show on recovery.
  static bool PressWaiting(bool queued, Asked pending, ui::GlyphPanel::Press press) noexcept;
  void Failed(Asked afterMenu, bool pressWaiting) noexcept;
  void Request(ui::GlyphPanel::Press press) noexcept;
  // Each attempt consumes its press. Only success releases the request.
  [[nodiscard]] std::optional<Resume> Tried(bool started) noexcept;

 private:
  enum class State : std::uint8_t { kUp, kWaiting, kRequested };
  State state_ = State::kUp;
  Resume resume_;
};

}  // namespace bn::reader
