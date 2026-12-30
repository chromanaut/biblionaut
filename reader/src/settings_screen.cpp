#include "reader/settings_screen.h"

#include <cstdint>

#include "core/input.h"
#include "core/log_line.h"
#include "reader/asleep_line.h"
#include "reader/library_tabs.h"
#include "reader/reading_stats.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/screen_input.h"

namespace bn::reader {

void SettingsScreen::Enter(std::uint16_t margin, bool touch, bool hints, LibraryTab tab,
                           const ReadingStats* stats) noexcept {
  margin_ = margin;
  menu_.Open(touch, hints, tab, {.reading = stats, .now = clock_.NowUs()});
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
  // The light's page takes each event as it comes, so that a slider follows a
  // finger while the panel refreshes. A tap that is known only as the finger lifts
  // waits its turn instead: no other lift would end the drag that it began.
  if (menu.TakesEvents() && input_.Empty() && !cycle_.Down() && input->event.kind == event.kind) {
    menu_.TakeEvent(event);
    return;
  }
  if (const auto press = input_.Read(input->event, false, input->swipe)) {
    // A full queue keeps its oldest presses.
    static_cast<void>(input_.Push(*press));
  }
}

void SettingsScreen::Sleep() noexcept {
  if (!done_) {
    cycle_.Sleep(input_);
  }
}

bool SettingsScreen::Idle() const noexcept {
  // A panel that has failed is busy until it starts again, so it keeps the device awake.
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
  ui::ControlMenu& menu = menu_.Shown();
  menu.Draw(desk_.drawer, desk_.panel, margin_);
  cycle_.Show(ui::GlyphPanel::Change::kTurn);
  core::LogLine line;
  line.Text("settings: ").Text(menu.Title()).Text(", the mark on ").Number(menu.Mark() + 1);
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
    cycle_.SleepStep(AsleepLine(desk_.wake), margin_);
  } else if (drawDue_ || (input_.Empty() && menu_.Shown().RedrawDue())) {
    Draw();
  } else {
    TakePresses();
  }
}

void SettingsScreen::TakePresses() noexcept {
  bool changed = false;
  while (!input_.Empty()) {
    // A touch is on what the panel shows, so it waits while a press before it has
    // changed that.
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
  if (changed) {
    Draw();
  }
}

}  // namespace bn::reader
