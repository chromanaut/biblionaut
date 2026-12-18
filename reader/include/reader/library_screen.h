#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "core/clock.h"
#include "core/input.h"
#include "core/trace_stream.h"
#include "reader/desk.h"
#include "reader/menu.h"
#include "reader/menu_drawer.h"

namespace bn::reader {

// The books on the card, one page at a time. The caller owns the list and
// opens a book only after the panel has finished showing the library.
class LibraryScreen final : private MenuSource {
 public:
  LibraryScreen(Desk& desk, core::Clock& clock, core::TraceStream& stream) noexcept
      : desk_(desk), clock_(clock), stream_(stream) {}
  LibraryScreen(const LibraryScreen&) = delete;
  LibraryScreen& operator=(const LibraryScreen&) = delete;
  ~LibraryScreen() = default;

  // The desk has started. The names of the books outlive this visit.
  // Without an open book there is no Back action.
  void Enter(std::span<const std::string> books, std::optional<std::size_t> current, std::uint16_t margin, bool touch,
             bool hints) noexcept;
  void OnInput(const core::InputEvent& event) noexcept;
  void Tick() noexcept;
  void Sleep() noexcept { sleeping_ = true; }
  bool Resting() const noexcept { return asleep_; }
  bool Idle() const noexcept;
  bool WorkWaiting() const noexcept;
  // Once Done(), the desk is free and Chosen() holds the book to open,
  // or nothing for Back.
  bool Done() const noexcept { return done_; }
  std::optional<std::size_t> Chosen() const noexcept { return chosen_; }
  const Menu& List() const noexcept { return menu_; }
  const MenuDrawer::Spots& Spots() const noexcept { return spots_; }

 private:
  std::string MenuTitle(std::uint16_t) const override { return "Books"; }
  std::size_t MenuCount(std::uint16_t) const override { return books_.size(); }
  MenuItem MenuItemAt(std::uint16_t, std::size_t index) const override;
  MenuText MenuTextAt(std::uint16_t, std::size_t index) const override;
  std::string_view MenuVerb(std::uint16_t) const override { return "Open"; }
  MenuAfter MenuChoose(std::uint16_t, std::size_t index) override;
  void Draw() noexcept;
  void Take(const core::InputEvent& event) noexcept;
  void PanelFailed() noexcept;

  Desk& desk_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  Menu menu_{*this};
  MenuDrawer::Frame frame_;
  MenuDrawer::Spots spots_;
  std::span<const std::string> books_;
  std::optional<std::size_t> current_;
  std::optional<std::size_t> chosen_;
  std::uint16_t margin_ = 0;
  std::array<core::InputEvent, 16> waiting_{};
  std::size_t first_ = 0;
  std::size_t count_ = 0;
  bool showing_ = false;
  bool down_ = false;
  bool sleeping_ = false;
  bool asleep_ = false;
  bool done_ = false;
};

}  // namespace bn::reader
