#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

#include "core/display.h"
#include "core/input.h"
#include "ui/actions.h"

namespace bn::reader {

// The menu that a swipe down from the top edge opens in the pattern viewer and
// the drawing viewer. It lets a person with a touch screen request a half or a
// full refresh. It has built-in lettering, because both viewers also run without
// a fonts image.
//
// The menu covers the whole panel. Pass every input event to Take(). When
// Requested() is true and the panel is idle, call Show(). When the menu closes,
// show the picture again if Take() or Close() requires it.
class ViewerMenu final : private core::PanelPicture {
 public:
  enum class Kind : std::uint8_t { kText, kRefresh };
  explicit ViewerMenu(Kind kind) noexcept : kind_(kind) {}

  struct Input {
    std::optional<core::Button> button;  // The button that the viewer must act on, as if someone had pressed it.
    bool restore = false;                // Whether the viewer must show its picture again, because the menu covered it.
  };
  // Handles an event, and returns what it requires of the viewer. A choice in the
  // menu closes it, and so does any button except Power.
  Input Take(const core::InputEvent& event) noexcept;
  // Closes the menu, and forgets an unfinished gesture. Returns whether the
  // viewer must show its picture again.
  bool Close() noexcept;
  // Returns whether the viewer must call Show().
  bool Requested() const noexcept { return state_ == State::kRequested; }
  // Returns whether the menu is open, or about to open.
  bool Open() const noexcept { return state_ != State::kClosed; }
  // Begins to show the menu. Returns false if the panel rejects it. If there is
  // not enough memory, the menu closes, and the picture stays.
  [[nodiscard]] bool Show(core::Display& display) noexcept;

 private:
  // kOpen begins when the panel shows the menu. Only then can a tap choose.
  enum class State : std::uint8_t { kClosed, kRequested, kShowing, kOpen };
  std::uint32_t Levels() const noexcept override { return 2; }
  std::size_t StripCount() const noexcept override;
  core::PanelRect StripRect(std::size_t index) const noexcept override;
  std::span<const std::uint8_t> Strip(std::size_t index) noexcept override;
  void OnThePanel() noexcept override;
  // Draws the part of a black rectangle that is in the current strip. The
  // position and the size are in pixels of the page.
  void Box(int x, int y, int width, int height) noexcept;
  // Draws `text` around a center, with `scale` pixels for each dot of a letter.
  void Label(std::string_view text, int centerX, int centerY, int scale) noexcept;

  Kind kind_;
  State state_ = State::kClosed;
  std::optional<core::InputEvent> edge_;  // The start of a touch on the top edge, which may become a swipe.
  ui::MenuFinger finger_;
  core::DisplaySize size_{};
  core::PanelTurn turn_ = core::PanelTurn::kNone;
  core::PanelRect strip_{};
  std::unique_ptr<std::uint8_t[]> band_;
};

}  // namespace bn::reader
