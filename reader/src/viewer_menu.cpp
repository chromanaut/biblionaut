#include "reader/viewer_menu.h"

#include <algorithm>
#include <array>
#include <new>

#include "ui/actions.h"

namespace bn::reader {
namespace {

// Bounds in thousandths of the upright page, for drawing and tapping.
constexpr int kBackLeft = 720;
constexpr int kTitle = 100;
constexpr int kRow = 120;
constexpr std::size_t kRows = 16;

// The test pattern and drawings run even without a fonts partition.
// These are the columns of the labels' capitals, low bit at the top.
using Letter = std::array<std::uint8_t, 5>;
constexpr Letter Columns(char letter) noexcept {
  switch (letter) {
    case 'A':
      return {126, 9, 9, 9, 126};
    case 'B':
      return {127, 73, 73, 73, 54};
    case 'C':
      return {62, 65, 65, 65, 34};
    case 'E':
      return {127, 73, 73, 73, 65};
    case 'F':
      return {127, 9, 9, 9, 1};
    case 'H':
      return {127, 8, 8, 8, 127};
    case 'I':
      return {65, 65, 127, 65, 65};
    case 'K':
      return {127, 8, 20, 34, 65};
    case 'L':
      return {127, 64, 64, 64, 64};
    case 'P':
      return {127, 9, 9, 9, 6};
    case 'R':
      return {127, 9, 25, 41, 70};
    case 'S':
      return {38, 73, 73, 73, 50};
    case 'T':
      return {1, 1, 127, 1, 1};
    case 'U':
      return {63, 64, 64, 64, 63};
    case 'X':
      return {99, 20, 8, 20, 99};
    case 'Y':
      return {3, 4, 120, 4, 3};
    case 'Z':
      return {97, 81, 73, 69, 67};
    default:
      return {};
  }
}

ViewerMenu::Input Turn(std::uint16_t across) noexcept {
  return {.button = ui::PageTouchAction(across) == ui::Action::kPrevious ? core::Button::kUp : core::Button::kDown};
}

}  // namespace

bool ViewerMenu::Close() noexcept {
  finger_.Cancel();
  edge_.reset();
  const bool restore = state_ == State::kShowing || state_ == State::kOpen;
  state_ = State::kClosed;
  return restore;
}

ViewerMenu::Input ViewerMenu::Take(const core::InputEvent& input) noexcept {
  using enum core::InputEventKind;
  const auto gesture = finger_.Read(input, {.leftEdge = state_ == State::kOpen});
  if (!gesture) {
    return {};
  }
  if (gesture->swipe == ui::Swipe::kRight) {
    return {.button = std::nullopt, .restore = Close()};
  }
  const auto& event = gesture->event;
  if (event.kind == kPress && event.button != core::Button::kPower) {
    return {.button = event.button, .restore = Close()};
  }
  if (event.kind == kTouchCancel) {
    edge_.reset();
    return {};
  }
  if (event.kind == kTouch) {
    edge_.reset();
    if (Open()) {
      if (state_ != State::kOpen) {
        return {};  // A tap cannot choose an action before its label appears.
      }
      if (event.down < kTitle && event.across >= kBackLeft) {
        return {.button = std::nullopt, .restore = Close()};
      }
      if (event.down >= kTitle && event.down < kTitle + 2 * kRow) {
        return {.button = event.down < kTitle + kRow ? core::Button::kConfirm : core::Button::kBack,
                .restore = Close()};
      }
    } else if (ui::OnSwipeEdge(event.down)) {
      edge_ = event;
    } else {
      return Turn(event.across);
    }
  } else if (edge_ && (event.kind == kTouchMove || event.kind == kTouchLift)) {
    if (ui::SwipedDown(edge_->across, edge_->down, event.across, event.down)) {
      edge_.reset();
      state_ = State::kRequested;
    } else if (event.kind == kTouchLift) {
      const auto across = edge_->across;
      edge_.reset();
      return Turn(across);
    }
  }
  return {};
}

bool ViewerMenu::Show(core::Display& display) noexcept {
  const auto size = display.Size();
  if (!band_ || size.width != size_.width) {
    band_.reset(new (std::nothrow) std::uint8_t[size.RowBytes() * kRows]);
  }
  size_ = size;
  turn_ = display.ReadingTurn();
  if (!band_) {
    state_ = State::kClosed;
    return true;  // Leave the diagnostic image usable if memory is tight.
  }
  state_ = State::kShowing;
  return display.Show(*this, core::RefreshMode::kHalf, 0);
}

void ViewerMenu::OnThePanel() noexcept {
  if (state_ == State::kShowing) {
    state_ = State::kOpen;
  }
}

std::size_t ViewerMenu::StripCount() const noexcept { return (size_.height + kRows - 1) / kRows; }

core::PanelRect ViewerMenu::StripRect(std::size_t index) const noexcept {
  const std::size_t first = index * kRows;
  return {.firstRow = static_cast<std::uint16_t>(first),
          .rows = static_cast<std::uint16_t>(std::min(kRows, size_.height - first)),
          .columns = size_.width};
}

// Paint a black rectangle, turning page coordinates into panel coordinates
// before clipping to this strip.
void ViewerMenu::Box(int x, int y, int width, int height) noexcept {
  if (core::IsQuarterTurn(turn_)) {
    std::swap(x, y);
    std::swap(width, height);
  }
  if (turn_ == core::PanelTurn::kHalf || turn_ == core::PanelTurn::kAnticlockwise) {
    x = size_.width - x - width;
  }
  if (turn_ == core::PanelTurn::kHalf || turn_ == core::PanelTurn::kClockwise) {
    y = size_.height - y - height;
  }
  const int end = std::min(y + height, strip_.firstRow + strip_.rows);
  for (int row = std::max<int>(y, strip_.firstRow); row < end; ++row) {
    const auto start = static_cast<std::size_t>(row - strip_.firstRow) * size_.RowBytes();
    for (int col = std::max(x, 0); col < std::min<int>(x + width, size_.width); ++col) {
      const auto pixel = static_cast<unsigned>(col);
      band_[start + pixel / 8] &= static_cast<std::uint8_t>(~(0x80U >> (pixel % 8)));
    }
  }
}

void ViewerMenu::Label(std::string_view text, int centerX, int centerY, int scale) noexcept {
  int x = centerX - (static_cast<int>(text.size()) * 6 - 1) * scale / 2;
  const int y = centerY - 7 * scale / 2;
  for (const char letter : text) {
    for (const auto bits : Columns(letter)) {
      for (int row = 0; row < 7; ++row) {
        if ((bits & (1U << static_cast<unsigned>(row))) != 0) {
          Box(x, y + row * scale, scale, scale);
        }
      }
      x += scale;
    }
    x += scale;
  }
}

std::span<const std::uint8_t> ViewerMenu::Strip(std::size_t index) noexcept {
  strip_ = StripRect(index);
  const std::span band(band_.get(), size_.RowBytes() * strip_.rows);
  std::fill(band.begin(), band.end(), std::uint8_t{255});
  const int width = core::IsQuarterTurn(turn_) ? size_.height : size_.width;
  const int height = core::IsQuarterTurn(turn_) ? size_.width : size_.height;
  const int scale = std::max(1, std::min(width / 110, height / 140));
  const int rule = std::max(1, scale / 2);
  const int left = width * kBackLeft / 1000;
  const int title = height * kTitle / 1000;
  const bool text = kind_ == Kind::kText;
  Label(text ? "TEXT" : "REFRESH", left / 2, title / 2, scale);
  Box(left, 0, rule, title);
  Label("BACK", (width + left) / 2, title / 2, scale);
  Box(0, title, width, rule);
  const int middle = height * (kTitle + kRow) / 1000;
  const int bottom = height * (kTitle + 2 * kRow) / 1000;
  Label(text ? "SIZE" : "HALF REFRESH", width / 2, (title + middle) / 2, scale);
  Box(0, middle, width, rule);
  Label(text ? "TYPEFACE" : "FULL REFRESH", width / 2, (middle + bottom) / 2, scale);
  Box(0, bottom, width, rule);
  return band;
}

}  // namespace bn::reader
