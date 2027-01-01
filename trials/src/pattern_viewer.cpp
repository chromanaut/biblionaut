#include "trials/pattern_viewer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <span>
#include <utility>

#include "core/display.h"
#include "core/metrics.h"
#include "core/trace.h"
#include "draw/test_pattern.h"
#include "ui/trace_ids.h"

namespace bn::reader {

namespace {

// 1 once Start() has set up the panel, and 0 before that and after a failure.
core::Gauge panelOk{"panel_ok"};
// The same as PatternViewer::Picture().
core::Gauge panelPicture{"panel_picture"};
core::Counter buttonPresses{"button_presses"};

constexpr int kPictureCount = draw::TestPattern::kStepCount;

// Returns the picture after `picture`. The first follows the last.
std::uint8_t NextPicture(std::uint8_t picture) noexcept {
  return static_cast<std::uint8_t>((picture % kPictureCount) + 1);
}

}  // namespace

std::size_t PatternViewer::TestPicture::StripCount() const noexcept { return viewer->bandCount_; }

core::PanelRect PatternViewer::TestPicture::StripRect(std::size_t index) const noexcept {
  const core::DisplaySize size = viewer->display_.Size();
  const std::size_t first = index * viewer->bandRows_;
  return {.firstRow = static_cast<std::uint16_t>(first),
          .rows = static_cast<std::uint16_t>(std::min(viewer->bandRows_, size.height - first)),
          .firstColumn = 0,
          .columns = size.width};
}

std::span<const std::uint8_t> PatternViewer::TestPicture::Strip(std::size_t index) noexcept {
  const core::DisplaySize size = viewer->display_.Size();
  const core::PanelRect rect = StripRect(index);
  const std::span<std::uint8_t> band =
      std::span(viewer->band_.get(), kBandBytes).first(std::size_t{rect.rows} * size.RowBytes());
  if (number == kClosingPicture) {
    std::ranges::fill(band, std::uint8_t{0});  // A clear bit is black.
    return band;
  }
  const draw::TestPattern pattern(size.width, size.height, number);
  pattern.RenderRows(rect.firstRow, band);
  return band;
}

void PatternViewer::TestPicture::RefreshStarted() noexcept { viewer->RefreshStarted(); }

void PatternViewer::Start() noexcept {
  if (state_ != State::kNotStarted) {
    return;
  }
  const core::DisplaySize size = display_.Size();
  const std::size_t rowBytes = size.RowBytes();
  if (rowBytes == 0 || rowBytes > kBandBytes) {
    Fail();
    return;
  }
  bandRows_ = std::min(kBandRows, kBandBytes / rowBytes);
  bandCount_ = (size.height + bandRows_ - 1) / bandRows_;
  for (std::size_t i = 0; i < pictures_.size(); ++i) {
    pictures_.at(i).viewer = this;
    pictures_.at(i).number = static_cast<std::uint8_t>(i + 1);
  }
  closing_.viewer = this;
  closing_.number = kClosingPicture;
  band_.reset(new (std::nothrow) std::uint8_t[kBandBytes]());
  if (!band_ || !display_.Start()) {
    Fail();
    return;
  }
  state_ = State::kReady;
  panelOk.Set(1);
  // Do the same as a press of Back.
  Act(Request{.waiting = true, .redraw = true, .redrawMode = core::RefreshMode::kFull});
}

void PatternViewer::OnInput(const core::InputEvent& event) noexcept {
  if (event.kind == core::InputEventKind::kPress) {
    buttonPresses.Add();
  }
  if (state_ != State::kReady || sleepAsked_ || closeAsked_) {
    return;
  }
  const auto input = menu_.Take(event);
  if (!input.button && !input.restore) {
    return;
  }
  // If the menu closes without a choice, the viewer shows the picture again with
  // a half refresh, as Confirm does.
  const core::Button button = input.button.value_or(core::Button::kConfirm);
  if (core::IsFinger(event.kind)) {
    buttonPresses.Add();
  }
  if ((input.restore || button == core::Button::kConfirm) && !request_.redraw) {
    // This does not replace a full refresh that is already waiting.
    request_.redraw = true;
    request_.redrawMode = core::RefreshMode::kHalf;
  }
  switch (button) {
    case core::Button::kDown:
    case core::Button::kRight:
      ++request_.steps;
      break;
    case core::Button::kUp:
    case core::Button::kLeft:
      --request_.steps;
      break;
    case core::Button::kConfirm:
      break;
    case core::Button::kBack:
      request_.redraw = true;
      request_.redrawMode = core::RefreshMode::kFull;
      break;
    case core::Button::kPower:
      return;  // The application handles it.
  }
  if (!request_.waiting) {
    request_.waiting = true;
    request_.pressedAtUs = event.timeUs;
    request_.button = button;
  }
}

void PatternViewer::Turn() noexcept {
  if (state_ != State::kReady || sleepAsked_ || closeAsked_) {
    return;
  }
  // The power check can call this while the menu is open.
  if (menu_.Close() && !request_.redraw) {
    request_.redraw = true;
    request_.redrawMode = core::RefreshMode::kHalf;
  }
  ++request_.steps;
  request_.waiting = true;
}

void PatternViewer::Close() noexcept {
  if (state_ != State::kReady || sleepAsked_ || closeAsked_) {
    return;
  }
  closeAsked_ = true;
  request_ = Request{};
}

void PatternViewer::Tick() noexcept {
  if (state_ != State::kReady) {
    return;
  }
  display_.Tick(clock_.NowUs() + kTickUs);
  if (display_.Failed()) {
    Fail();
    return;
  }
  if (showing_ && display_.LastShow().shownAtUs != 0) {
    showing_ = false;
    ++refreshes_;
    lastRefreshUs_ = clock_.NowUs() - showAskedUs_;
  }
  if (display_.Busy()) {
    return;
  }
  if (closeAsked_) {
    // With sleepAsked_, the panel sleeps after it has shown the black screen.
    closeAsked_ = false;
    sleepAsked_ = true;
    pressedAtUs_ = 0;
    if (!display_.Show(closing_, core::RefreshMode::kFull, 0)) {
      Fail();
      return;
    }
    showing_ = true;
    showAskedUs_ = clock_.NowUs();
    return;
  }
  if (sleepAsked_) {
    // Returns false while the panel is still switching its drive voltages off.
    if (display_.Sleep()) {
      state_ = State::kAsleep;
    } else if (display_.Failed()) {
      Fail();
    }
    return;
  }
  if (request_.waiting) {
    Act(std::exchange(request_, Request{}));
    return;
  }
  if (menu_.Open()) {
    if (menu_.Requested() && !menu_.Show(display_)) {
      Fail();
    }
    return;
  }
  // Write the next picture ahead while the panel holds the current one, and write
  // it again once the panel has released the current one. In between, switching
  // the voltages off can exchange the pictures in the controller's two planes.
  const bool holding = display_.Holding();
  bool& prepared = holding ? preparedHolding_ : preparedAtRest_;
  if (!prepared) {
    prepared = true;
    static_cast<void>(display_.Prepare(pictures_.at(NextPicture(picture_) - 1)));
  }
}

void PatternViewer::Sleep() noexcept {
  sleepAsked_ = true;
  request_ = Request{};
}

bool PatternViewer::Idle() const noexcept {
  if (state_ != State::kReady) {
    return true;
  }
  if (display_.Busy() || sleepAsked_ || closeAsked_ || request_.waiting) {
    return false;
  }
  if (menu_.Open()) {
    return !menu_.Requested();
  }
  return display_.Holding() ? preparedHolding_ : preparedAtRest_;
}

void PatternViewer::Act(const Request& request) noexcept {
  // The pictures have the numbers 1 to kPictureCount.
  const int current = picture_ == 0 ? 0 : picture_ - 1;
  const int wrapped = (((current + request.steps) % kPictureCount) + kPictureCount) % kPictureCount;
  const auto target = static_cast<std::uint8_t>(wrapped + 1);
  if (!request.redraw && target == picture_) {
    return;  // The presses cancel out.
  }
  pressedAtUs_ = request.pressedAtUs;
  pressed_ = request.button;
  const core::RefreshMode mode = request.redraw ? request.redrawMode : core::RefreshMode::kFast;
  picture_ = target;
  panelPicture.Set(target);
  preparedHolding_ = false;
  preparedAtRest_ = false;
  if (!display_.Show(pictures_.at(target - 1), mode, kPowerOffAfterUs)) {
    Fail();
    return;
  }
  showing_ = true;
  showAskedUs_ = clock_.NowUs();
}

void PatternViewer::RefreshStarted() noexcept {
  if (pressedAtUs_ != 0) {
    // A trace time is the low 32 bits of the clock that also timed the press.
    BN_TRACE_TOP_SPAN_SINCE(ui::kSpanPressToRefresh, static_cast<std::uint32_t>(pressedAtUs_),
                            std::uint32_t{std::to_underlying(pressed_)});
    pressedAtUs_ = 0;
  }
}

void PatternViewer::Fail() noexcept {
  state_ = State::kFailed;
  panelOk.Set(0);
}

}  // namespace bn::reader
