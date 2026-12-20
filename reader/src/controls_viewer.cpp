#include "reader/controls_viewer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string_view>

#include "reader/actions.h"
#include "reader/log_line.h"

namespace bn::reader {

namespace {

constexpr std::string_view kTitle = "Controls";
constexpr std::array<std::string_view, 2> kLabels = {"Light", "Warmth"};

}  // namespace

ControlsViewer::ControlsViewer(core::Display& display, core::Clock& clock, core::TraceStream& stream,
                               core::ByteMap& fonts)
    : clock_(clock), stream_(stream), desk_(display, clock, fonts) {}

ControlsViewer::~ControlsViewer() = default;

void ControlsViewer::UseButtonRow(bool has) noexcept {
  buttonRow_ = has;
  page_ = ControlPage(sliders_, has ? ControlPage::Select::kNext : ControlPage::Select::kChange);
}

void ControlsViewer::Start() noexcept {
  if (state_ != State::kNotStarted) {
    return;
  }
  if (!desk_.Start(stream_, "controls")) {
    Fail();
    return;
  }
  layout::ReadingChoices choices;
  choices.kind = draw::FaceRole::kSerif;
  choices.pageWidth = static_cast<std::uint16_t>(std::max<std::int32_t>(desk_.panel.PageWidth() - (2 * kMargin), 1));
  choices.pageHeight = static_cast<std::uint16_t>(std::max<std::int32_t>(desk_.panel.PageHeight() - (2 * kMargin), 1));
  choices.pageMargin = kMargin;
  if (!desk_.setting.Choose(choices)) {
    choices.kind = draw::FaceRole::kSans;
    if (!desk_.setting.Choose(choices)) {
      stream_.SendText("controls: the fonts image has no regular serif or sans face.");
      Fail();
      return;
    }
  }
  state_ = State::kReady;
  dirty_ = true;
}

void ControlsViewer::OnInput(const core::InputEvent& input) noexcept {
  if (state_ != State::kReady || sleepAsked_) {
    return;
  }
  const auto gesture = finger_.Read(input, {.leftEdge = spots_.back});
  if (!gesture) {
    return;
  }
  const auto& event = gesture->event;
  ControlPage::Result result = ControlPage::Result::kNothing;
  const std::optional<std::size_t> held = page_.Held();
  if (gesture->swipe == Swipe::kRight) {
    result = ControlPage::Result::kLeft;
  } else if (core::IsFinger(event.kind)) {
    if (!touched_) {
      touched_ = true;
      changed_ = true;  // The title bar gains Back.
    }
    const std::int32_t x = (std::int32_t{event.across} * desk_.panel.PageWidth()) / 1000;
    const std::int32_t y = (std::int32_t{event.down} * desk_.panel.PageHeight()) / 1000;
    result = page_.Finger(event, x, y, spots_);
    if (input.kind == core::InputEventKind::kTouchLift && event.kind == core::InputEventKind::kTouch && page_.Held()) {
      static_cast<void>(page_.Finger(input, x, y, spots_));
    }
    if (event.kind == core::InputEventKind::kTouchLift && held) {
      LogSet(*held, "a finger");
    } else if (event.kind == core::InputEventKind::kTouch && result == ControlPage::Result::kChanged && !page_.Held()) {
      LogSet(page_.Mark(), "a finger");
    }
  } else {
    result = page_.Act(ActionOf(event));
    if (result == ControlPage::Result::kChanged) {
      LogSet(page_.Mark(), "a button");
    }
  }
  switch (result) {
    case ControlPage::Result::kNothing:
      break;
    case ControlPage::Result::kChanged:
    case ControlPage::Result::kMarked:
      changed_ = true;
      break;
    case ControlPage::Result::kLeft:
      // There is nothing to go back to: the page stays.
      stream_.SendText("controls: back, to nothing");
      break;
  }
  // The page is drawn again once no finger holds a slider.
  if (!page_.Held()) {
    dirty_ = dirty_ || changed_;
    changed_ = false;
  }
}

void ControlsViewer::LogSet(std::size_t index, const char* by) noexcept {
  LogLine line;
  line.Text("controls: ").Text(kLabels[index]).Text(" set to ").Number(sliders_[index].value).Text(" by ").Text(by);
  stream_.SendText(line.View());
}

bool ControlsViewer::WorkWaiting() const noexcept {
  if (state_ != State::kReady) {
    return false;
  }
  return phase_ == Phase::kIdle ? dirty_ : desk_.panel.WorkWaiting();
}

void ControlsViewer::Tick() noexcept {
  if (state_ != State::kReady) {
    return;
  }
  const std::uint64_t now = clock_.NowUs();
  switch (phase_) {
    case Phase::kIdle:
      if (desk_.panel.Busy(now)) {
        if (desk_.panel.Failed()) {
          Fail();
        }
        return;
      }
      if (sleepAsked_) {
        // The voltages, if they are on, go off first.
        if (desk_.display.Sleep()) {
          state_ = State::kAsleep;
        } else if (desk_.display.Failed()) {
          Fail();
        }
        return;
      }
      if (dirty_) {
        DrawPage();
      }
      return;

    case Phase::kShowing:
      // The sliders changed while the panel writes the page's rows: abandon
      // the page for one with the newer values.
      if (desk_.panel.Writing() && dirty_ && !sleepAsked_) {
        DrawPage();
        return;
      }
      switch (desk_.panel.Tick(now + kSliceUs, dirty_ || sleepAsked_)) {
        case GlyphPanel::Turn::kShown:
          Finished();
          return;
        case GlyphPanel::Turn::kFailed:
          Fail();
          return;
        case GlyphPanel::Turn::kIdle:
        case GlyphPanel::Turn::kWorking:
        case GlyphPanel::Turn::kWaiting:
          return;
      }
      return;
  }
}

void ControlsViewer::Sleep() noexcept {
  if (state_ == State::kReady) {
    sleepAsked_ = true;
  }
}

void ControlsViewer::DrawPage() noexcept {
  dirty_ = false;
  std::array<std::array<char, 8>, 2> texts{};
  std::array<MenuDrawer::Row, 2> rows{};
  for (std::size_t index = 0; index < rows.size(); ++index) {
    std::snprintf(texts[index].data(), texts[index].size(), "%u", unsigned{sliders_[index].value});
    rows[index] = {.label = kLabels[index], .value = texts[index].data(), .control = sliders_[index]};
    drawn_[index] = sliders_[index].value;
  }
  spots_ = desk_.drawer.DrawRows(kTitle, rows, page_.Mark(), desk_.panel, kMargin,
                                 {.touch = touched_, .hints = buttonRow_}, MenuDrawer::kControlHints);
  // The first page is shown anew; each after it follows from the one before.
  desk_.panel.Show(firstShown_ ? GlyphPanel::Change::kTurn : GlyphPanel::Change::kAnew);
  firstShown_ = true;
  phase_ = Phase::kShowing;
}

void ControlsViewer::Finished() noexcept {
  ++shown_;
  phase_ = Phase::kIdle;
  LogLine line;
  line.Text("controls: page shown, ");
  for (std::size_t index = 0; index < sliders_.size(); ++index) {
    line.Text(index == 0 ? "" : ", ").Text(kLabels[index]).Text(" ").Number(drawn_[index]);
  }
  line.Text(": ").Text(desk_.panel.RefreshName()).Text(" ").Number(desk_.panel.RefreshUs() / 1000).Text(" ms");
  stream_.SendText(line.View());
  if (shown_ == 1) {
    // Where the rows are, for whoever aims a finger at them.
    LogLine rows;
    rows.Text("controls: on a page ").Number(desk_.panel.PageWidth()).Text(" by ").Number(desk_.panel.PageHeight());
    rows.Text(" px, the sliders' rows run down from");
    for (std::size_t index = 0; index < spots_.count; ++index) {
      rows.Text(index == 0 ? " " : ", ").Number(static_cast<std::uint32_t>(spots_.rows[index].top));
      rows.Text(" to ").Number(static_cast<std::uint32_t>(spots_.rows[index].bottom));
    }
    stream_.SendText(rows.View());
  }
}

void ControlsViewer::Fail() noexcept { state_ = State::kFailed; }

}  // namespace bn::reader
