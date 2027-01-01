#include "reader/panel_recovery.h"

namespace bn::reader {

bool PanelRecovery::PressWaiting(bool queued, Asked pending, ui::GlyphPanel::Press press) noexcept {
  return queued || (pending != Asked::kNothing && !press.asked);
}

void PanelRecovery::Failed(Asked afterMenu, bool pressWaiting) noexcept {
  // If the reader made no new choice, keep the choice from an earlier failure.
  // The panel can fail while it shows the note about an import, and again while
  // it shows the page after the import.
  if (afterMenu == Asked::kBook || afterMenu == Asked::kEntry || afterMenu == Asked::kAgain) {
    resume_.destination = afterMenu;
  }
  if (!Down()) {
    state_ = State::kWaiting;
  }
  if (pressWaiting) {
    // The press came before the failure, so the time since the press would
    // include the failure.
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
