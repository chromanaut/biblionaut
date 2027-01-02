#include "ui/panel_cycle.h"

#include <cstdint>
#include <string_view>

#include "core/log_line.h"
#include "ui/glyph_panel.h"
#include "ui/screen_input.h"

namespace bn::ui {

void PanelCycle::Show(GlyphPanel::Change change) noexcept {
  desk_.panel.Show(change);
  showing_ = true;
}

GlyphPanel::Turn PanelCycle::Follow(std::uint64_t now, ScreenInput& input, bool hurry) noexcept {
  const GlyphPanel::Turn turn = desk_.panel.Tick(now + kTurnUs, hurry || SleepAsked() || input.Ready());
  input.Shown(desk_.panel.ShownAtUs());
  if (turn == GlyphPanel::Turn::kFailed) {
    Failed(input);
  } else if (turn == GlyphPanel::Turn::kShown) {
    showing_ = false;
    shown_ = true;
    shownAt_ = clock_.NowUs();
  }
  return turn;
}

void PanelCycle::Failed(ScreenInput& input) noexcept {
  core::LogLine line;
  line.Text(who_).Text(": the panel failed, press a button to try again");
  stream_.SendText(line.View());
  down_ = true;
  showing_ = false;
  input.ClearQueue();
}

bool PanelCycle::TryAgain(ScreenInput& input) noexcept {
  if (!Awake()) {
    stage_ = Stage::kAsleep;
    return false;
  }
  if (input.Empty()) {
    return false;
  }
  input.ClearQueue();
  down_ = !desk_.panel.StartAgain();
  if (down_) {
    return false;
  }
  // After a failure, the panel can show anything, so the reader cannot aim a tap
  // until the panel shows a page again.
  input.DropTapsUntilShown();
  return true;
}

void PanelCycle::Sleep(ScreenInput& input) noexcept {
  if (Awake()) {
    input.ClearQueue();
    stage_ = Stage::kAsked;
  }
}

void PanelCycle::SleepStep(std::string_view line, std::uint16_t margin) noexcept {
  if (stage_ == Stage::kAsked) {
    desk_.drawer.DrawBand(line, desk_.panel, margin);
    Show(GlyphPanel::Change::kTurn);
    stage_ = Stage::kBand;
  } else if (stage_ == Stage::kBand && (desk_.display.Sleep() || desk_.display.Failed())) {
    stage_ = Stage::kAsleep;
  }
}

}  // namespace bn::ui
