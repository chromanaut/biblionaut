#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

#include "core/display.h"
#include "core/input.h"
#include "reader/actions.h"

namespace bn::reader {

// The text, drawing and pattern viewers show their two extra actions on
// a separate page so the image being inspected stays clear of controls.
// A swipe requests that page. The viewer shows it between pictures and
// restores its picture when the menu closes, even if no setting changed.
class ViewerMenu final : private core::PanelPicture {
 public:
  enum class Kind : std::uint8_t { kText, kRefresh };
  explicit ViewerMenu(Kind kind) noexcept : kind_(kind) {}

  struct Input {
    std::optional<core::Button> button;  // The press, or the button for the chosen action.
    bool restore = false;                // The menu covered the viewer's picture.
  };
  Input Take(const core::InputEvent& event) noexcept;
  // Cancels a pending gesture or menu. True if the picture needs restoring.
  bool Close() noexcept;
  bool Requested() const noexcept { return state_ == State::kRequested; }
  bool Open() const noexcept { return state_ != State::kClosed; }
  [[nodiscard]] bool Show(core::Display& display) noexcept;

 private:
  enum class State : std::uint8_t { kClosed, kRequested, kShowing, kOpen };
  std::uint32_t Levels() const noexcept override { return 2; }
  std::size_t StripCount() const noexcept override;
  core::PanelRect StripRect(std::size_t index) const noexcept override;
  std::span<const std::uint8_t> Strip(std::size_t index) noexcept override;
  void OnThePanel() noexcept override;
  void Box(int x, int y, int width, int height) noexcept;
  void Label(std::string_view text, int centerX, int centerY, int scale) noexcept;

  Kind kind_;
  State state_ = State::kClosed;
  std::optional<core::InputEvent> edge_;
  MenuFinger finger_;
  core::DisplaySize size_{};
  core::PanelTurn turn_ = core::PanelTurn::kNone;
  core::PanelRect strip_{};
  std::unique_ptr<std::uint8_t[]> band_;
};

}  // namespace bn::reader
