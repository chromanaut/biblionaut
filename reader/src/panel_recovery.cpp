#include "reader/panel_recovery.h"

namespace bn::reader {

bool PanelRecovery::PressWaiting(bool queued, Asked pending, ui::GlyphPanel::Press press) noexcept {
  return queued || (pending != Asked::kNothing && !press.asked);
}

void PanelRecovery::Failed(Asked afterMenu, bool pressWaiting) noexcept {
  // A failed import notice can be followed by a second failure when
  // the import finishes. Keep the reader's earlier selection then.
  if (afterMenu == Asked::kBook || afterMenu == Asked::kEntry || afterMenu == Asked::kAgain) {
    resume_.destination = afterMenu;
  }
  if (!Down()) {
    state_ = State::kWaiting;
  }
  if (pressWaiting) {
    // The press came while the panel was failing. Do not time the new
    // refresh from a press that the reader could not see acted on.
    Request({});
  }
}

void PanelRecovery::Request(ui::GlyphPanel::Press press) noexcept {
  state_ = State::kRequested;
  resume_.press = press;
}

std::optional<PanelRecovery::Resume> PanelRecovery::Tried(bool started) noexcept {
  if (!Requested()) {
    return std::nullopt;
  }
  if (!started) {
    state_ = State::kWaiting;
    return std::nullopt;
  }
  state_ = State::kUp;
  const Resume result = resume_;
  resume_ = {};
  return result;
}

}  // namespace bn::reader
