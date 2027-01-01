#include "library/settings_screen.h"

#include <cstdint>

#include "core/input.h"
#include "core/log_line.h"
#include "library/library_stats.h"
#include "library/library_tabs.h"
#include "settings/asleep_line.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/screen_input.h"

namespace bn::reader {

void SettingsScreen::Enter(std::uint16_t margin, bool hints, LibraryTab tab, LibraryStats stats) noexcept {
  margin_ = margin;
  menu_.Open(hints, tab, stats);
  drawDue_ = true;
  if (!desk_.ChooseFaces(margin)) {
    stream_.SendText("settings: no regular serif or sans face");
    cycle_.GiveUp();
  }
}

void SettingsScreen::OnInput(const core::InputEvent& event) noexcept {
  if (!cycle_.Awake() || done_) {
    return;
  }
  const ui::ControlMenu& menu = menu_.Shown();
  const auto input = input_.FollowMenu(event, cycle_.Down() ? ui::MenuGestures{} : menu.Gestures());
  if (!input) {
    return;
  }
  // The light's page handles each event immediately, so that a slider follows a
  // finger while the panel refreshes. If FollowMenu() has turned the lift of a
  // finger into a tap, the tap goes into the queue instead: as an event, it
  // would begin a drag that no lift ends.
  if (menu.TakesEvents() && input_.Empty() && !cycle_.Down() && input->event.kind == event.kind) {
    menu_.TakeEvent(event);
    return;
  }
  if (const auto press = input_.Read(input->event, false, input->swipe)) {
    // If the queue is full, drop this press.
    static_cast<void>(input_.Push(*press));
  }
}

void SettingsScreen::Sleep() noexcept {
  if (!done_) {
    cycle_.Sleep(input_);
  }
}

bool SettingsScreen::Idle() const noexcept {
  // A panel that has failed is busy until it starts again, so the screen is not
  // idle then.
  return !cycle_.Showing() && !drawDue_ && !SaveDue() && !menu_.Shown().Changed() && cycle_.Awake() && !done_ &&
         input_.Empty() && !desk_.display.Busy();
}

bool SettingsScreen::WorkWaiting() const noexcept {
  if (cycle_.Resting() || done_) {
    return false;
  }
  if (cycle_.Down()) {
    return !input_.Empty() || !cycle_.Awake();
  }
  if (cycle_.Showing()) {
    return desk_.panel.WorkWaiting() || SaveDue();
  }
  return drawDue_ || SaveDue() || !input_.Empty() || menu_.Shown().RedrawDue() || !cycle_.Awake();
}

void SettingsScreen::Save() noexcept {
  menu_.ChoiceSaved();
  settings_.SavePending();
}

void SettingsScreen::Draw() noexcept {
  drawDue_ = false;
  menu_.Draw(desk_.drawer, desk_.panel, margin_);
  cycle_.Show(ui::GlyphPanel::Change::kTurn);
  core::LogLine line;
  line.Text("settings: ");
  menu_.AddShown(line);
  stream_.SendText(line.View());
}

void SettingsScreen::Tick() noexcept {
  if (done_ || cycle_.Resting()) {
    return;
  }
  if (cycle_.Down()) {
    drawDue_ = cycle_.TryAgain(input_);
    return;
  }
  menu_.SyncLight();
  const std::uint64_t now = clock_.NowUs();
  if (cycle_.Showing()) {
    const ui::GlyphPanel::Turn turn = cycle_.Follow(now, input_, menu_.Shown().Changed());
    if (turn == ui::GlyphPanel::Turn::kShown) {
      menu_.Shown().PanelShowed();
    } else if (turn == ui::GlyphPanel::Turn::kWaiting && SaveDue()) {
      Save();
    }
    return;
  }
  if (desk_.panel.Busy(now)) {
    if (desk_.panel.Failed()) {
      cycle_.Failed(input_);
    }
    return;
  }
  if (SaveDue()) {
    Save();
  } else if (!cycle_.Awake()) {
    cycle_.SleepStep(AsleepLine(desk_.wake, desk_.batteryEmpty), margin_);
  } else if (drawDue_ || (input_.Empty() && menu_.Shown().RedrawDue())) {
    Draw();
  } else {
    TakePresses();
  }
}

void SettingsScreen::TakePresses() noexcept {
  bool changed = false;
  while (!input_.Empty()) {
    // A touch refers to what the panel shows. If a press before it has changed
    // the menu, the touch must wait for the next drawing.
    if (changed && input_.TouchNext()) {
      break;
    }
    if (input_.DiscardEarlyTap()) {
      continue;
    }
    const ui::ScreenPress press = input_.Pop();
    const ui::Menu::Result result = menu_.Take(press);
    const auto tab = menu_.Shown().Lists().TakeTab();
    if (result == ui::Menu::Result::kClosed || tab) {
      if (tab) {
        tabAsked_ = static_cast<LibraryTab>(*tab);
      }
      menu_.Shown().Close();
      desk_.Release();
      done_ = true;
      return;
    }
    if (result != ui::Menu::Result::kNothing) {
      changed = true;
      if (press.swipe != ui::Swipe::kNone) {
        input_.SwipedTo(ui::ScreenInput::Destination::kList);
      }
    }
  }
  if (changed && settings_.Device().SleepRequested()) {
    // Do not draw the page yet. The application takes the request after this
    // turn. If it refuses to sleep, the next turn draws the page.
    drawDue_ = true;
  } else if (changed) {
    Draw();
  }
}

}  // namespace bn::reader
