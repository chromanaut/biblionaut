#include "ui/control_session.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

#include "core/input.h"
#include "ui/actions.h"
#include "ui/controls.h"
#include "ui/glyph_panel.h"
#include "ui/menu_drawer.h"
#include "ui/menu_session.h"
#include "ui/part_spots.h"
#include "ui/screen_input.h"

namespace bn::ui {

void ControlSession::Open(std::uint16_t page, std::span<const Control> controls) noexcept {
  const std::size_t count = std::min(controls.size(), kMostControls);
  std::ranges::copy(controls.first(count), controls_.begin());
  page_ = ControlPage(std::span(controls_).first(count),
                      menu_.Frame().hints ? ControlPage::Select::kNext : ControlPage::Select::kChange);
  open_ = page;
  shown_ = false;
  changed_ = false;
}

ControlSession::Done ControlSession::Act(const core::InputEvent& event, Action action, bool tap) noexcept {
  Done done;
  done.byFinger = core::IsFinger(event.kind);
  const bool landing = event.kind == core::InputEventKind::kTouch;
  // Finger() releases the slider on a lift, so this comes first.
  const std::optional<std::size_t> held = page_.Held();
  bool released = false;
  if (done.byFinger) {
    const auto [x, y] = menu_.PixelAt(event.across, event.down);
    done.result = page_.Finger(event, x, y, spots_);
    if (tap && landing && page_.Held()) {
      // The lift has the landing's position, so it does not change the value.
      core::InputEvent lift = event;
      lift.kind = core::InputEventKind::kTouchLift;
      static_cast<void>(page_.Finger(lift, x, y, spots_));
      released = true;
    } else {
      released = held && !page_.Held();
    }
  } else {
    done.result = page_.Act(action);
  }
  done.row = done.byFinger && !landing && held ? *held : page_.Mark();
  // A tap on minus or plus is complete when the finger lands. Only a drag waits
  // for the lift.
  done.settled =
      released || (done.result == ControlPage::Result::kChanged && (!done.byFinger || !page_.Held().has_value()));
  if (done.result == ControlPage::Result::kLeft) {
    Close();
  }
  return done;
}

ControlSession::Done ControlSession::Take(const ScreenPress& press) noexcept {
  Done done;
  if (press.swipe != Swipe::kNone) {
    if (press.swipe == Swipe::kRight && spots_.Has(PartSpots::Part::kBack)) {
      Close();
      done.result = ControlPage::Result::kLeft;
      done.redraw = true;
    }
    return done;
  }
  done = Act(EventOf(press), press.action, true);
  // The mark is visible after a button's press.
  const bool markCame = !press.touch && menu_.NotePress() && HasMark();
  done.redraw = done.result != ControlPage::Result::kNothing || markCame;
  return done;
}

ControlSession::Done ControlSession::TakeEvent(const core::InputEvent& event) noexcept {
  const Action action = ActionOf(event);
  if (core::IsFinger(event.kind)) {
    const bool markGone = menu_.NoteTouch();
    changed_ = changed_ || (markGone && HasMark());
  } else if (action != Action::kNone) {
    const bool markCame = menu_.NotePress();
    changed_ = changed_ || (markCame && HasMark());
  }
  Done done = Act(event, action, false);
  changed_ = changed_ || done.result != ControlPage::Result::kNothing;
  if (!Held()) {
    done.redraw = std::exchange(changed_, false);
  }
  return done;
}

void ControlSession::Draw(MenuDrawer& drawer, GlyphPanel& panel, std::uint16_t margin, const Words& words) noexcept {
  menu_.UsePage(panel);
  std::array<MenuDrawer::Row, kMostControls> rows;
  const std::size_t count = std::min(words.rows.size(), Controls().size());
  for (std::size_t index = 0; index < count; ++index) {
    const MenuText& text = words.rows[index];
    rows[index] = {.label = text.label, .second = text.second, .value = text.value, .control = Controls()[index]};
  }
  MenuDrawer::Frame frame = menu_.Frame();
  MenuDrawer::Hints hints = MenuDrawer::kControlHints;
  hints[0] = words.leave;
  if (!HasMark()) {
    hints[1] = {};
    frame.mark = false;
  }
  spots_ =
      drawer.DrawRows(words.title, std::span(rows).first(count), Mark(), panel, margin, frame, hints, words.sample);
}

}  // namespace bn::ui
