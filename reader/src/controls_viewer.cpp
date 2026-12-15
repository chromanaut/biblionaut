#include "reader/controls_viewer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <new>
#include <string_view>

#include "reader/log_line.h"

namespace bn::reader {

namespace {

constexpr std::string_view kTitle = "Controls";
constexpr std::array<std::string_view, 2> kLabels = {"Light", "Warmth"};

}  // namespace

ControlsViewer::ControlsViewer(core::Display& display, core::Clock& clock, core::TraceStream& stream,
                               core::ByteMap& fonts)
    : display_(display), clock_(clock), stream_(stream), fontMap_(fonts), panel_(display, clock, fonts_) {}

ControlsViewer::~ControlsViewer() = default;

void ControlsViewer::Start() noexcept {
  if (state_ != State::kNotStarted) {
    return;
  }
  const draw::FontStatus status = fonts_.Open(fontMap_);
  if (status != draw::FontStatus::kOk) {
    LogLine line;
    line.Text("controls: the fonts image is not valid (").Text(draw::FontStatusName(status)).Text(").");
    stream_.SendText(line.View());
    Fail();
    return;
  }
  if (!panel_.Start()) {
    stream_.SendText("controls: the panel did not start, or the viewer cannot allocate the memory for a page");
    Fail();
    return;
  }
  own_.reset(new (std::nothrow) std::uint8_t[kOwnBytes]);
  if (!own_) {
    stream_.SendText("controls: the viewer cannot allocate the memory for its page");
    Fail();
    return;
  }
  panel_.UseOwnPictures({own_.get(), kOwnBytes});
  layout::ReadingChoices choices;
  choices.kind = draw::FaceRole::kSerif;
  choices.size = kTextSize;
  choices.pageWidth = static_cast<std::uint16_t>(std::max<std::int32_t>(panel_.PageWidth() - (2 * kMargin), 1));
  choices.pageHeight = static_cast<std::uint16_t>(std::max<std::int32_t>(panel_.PageHeight() - (2 * kMargin), 1));
  choices.pageMargin = kMargin;
  if (!setting_.Choose(choices)) {
    choices.kind = draw::FaceRole::kSans;
    if (!setting_.Choose(choices)) {
      stream_.SendText("controls: the fonts image has no regular serif or sans face.");
      Fail();
      return;
    }
  }
  state_ = State::kReady;
  dirty_ = true;
}

void ControlsViewer::OnInput(const core::InputEvent& event) noexcept {
  if (state_ != State::kReady || sleepAsked_) {
    return;
  }
  ControlPage::Result result = ControlPage::Result::kNothing;
  const std::optional<std::size_t> held = page_.Held();
  if (core::IsFinger(event.kind)) {
    if (!touched_) {
      touched_ = true;
      changed_ = true;  // The title bar gains Back.
    }
    const std::int32_t x = (std::int32_t{event.across} * panel_.PageWidth()) / 1000;
    const std::int32_t y = (std::int32_t{event.down} * panel_.PageHeight()) / 1000;
    result = page_.Finger(event, x, y, spots_);
    if (event.kind == core::InputEventKind::kTouchLift && held) {
      LogSet(*held, "a finger");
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
  return phase_ == Phase::kIdle ? dirty_ : panel_.WorkWaiting();
}

void ControlsViewer::Tick() noexcept {
  if (state_ != State::kReady) {
    return;
  }
  const std::uint64_t now = clock_.NowUs();
  switch (phase_) {
    case Phase::kIdle:
      if (panel_.Busy(now)) {
        if (panel_.Failed()) {
          Fail();
        }
        return;
      }
      if (sleepAsked_) {
        // The voltages, if they are on, go off first.
        if (display_.Sleep()) {
          state_ = State::kAsleep;
        } else if (display_.Failed()) {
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
      if (panel_.Writing() && dirty_ && !sleepAsked_) {
        DrawPage();
        return;
      }
      switch (panel_.Tick(now + kSliceUs, dirty_ || sleepAsked_)) {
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
  std::array<MenuDrawer::ControlRow, 2> rows{};
  for (std::size_t index = 0; index < rows.size(); ++index) {
    std::snprintf(texts[index].data(), texts[index].size(), "%u", unsigned{sliders_[index].value});
    rows[index] = {.label = kLabels[index], .text = texts[index].data(), .slider = sliders_[index]};
    drawn_[index] = sliders_[index].value;
  }
  spots_ = drawer_.DrawControls(kTitle, rows, page_.Mark(), panel_, {own_.get(), kOwnBytes}, kMargin, touched_);
  // The first page is shown anew; each after it follows from the one before.
  panel_.Show(firstShown_ ? GlyphPanel::Change::kTurn : GlyphPanel::Change::kAnew);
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
  line.Text(": ").Text(panel_.RefreshName()).Text(" ").Number(panel_.RefreshUs() / 1000).Text(" ms");
  stream_.SendText(line.View());
  if (shown_ == 1) {
    // Where the rows are, for whoever aims a finger at them.
    LogLine rows;
    rows.Text("controls: on a page ").Number(panel_.PageWidth()).Text(" by ").Number(panel_.PageHeight());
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
