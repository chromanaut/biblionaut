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
#include "core/storage.h"
#include "core/trace_stream.h"
#include "reader/desk.h"
#include "reader/menu.h"
#include "reader/menu_drawer.h"

namespace bn::reader {

// The library and the desktop screen preview use the same list of books.
class LibraryList final : public MenuSource {
 public:
  void Set(std::span<const std::string> books, std::optional<std::size_t> current) noexcept {
    books_ = books;
    current_ = current;
    chosen_.reset();
  }
  std::optional<std::size_t> Chosen() const noexcept { return chosen_; }
  void Clear() noexcept { books_ = {}; }
  std::string MenuTitle(std::uint16_t) const override { return "Books"; }
  std::size_t MenuCount(std::uint16_t) const override { return books_.size(); }
  MenuItem MenuItemAt(std::uint16_t, std::size_t index) const override;
  MenuText MenuTextAt(std::uint16_t, std::size_t index) const override;
  std::string_view MenuVerb(std::uint16_t) const override { return "Open"; }
  MenuAfter MenuChoose(std::uint16_t, std::size_t index) override;

 private:
  std::span<const std::string> books_;
  std::optional<std::size_t> current_;
  std::optional<std::size_t> chosen_;
};

// The books on the card, one page at a time. The caller owns the list and
// opens a book only after the panel has finished showing the library.
class LibraryScreen final {
 public:
  LibraryScreen(Desk& desk, core::Clock& clock, core::TraceStream& stream) noexcept
      : desk_(desk), clock_(clock), stream_(stream) {}
  LibraryScreen(const LibraryScreen&) = delete;
  LibraryScreen& operator=(const LibraryScreen&) = delete;
  ~LibraryScreen() = default;

  // The desk has started. The names of the books outlive this visit.
  // Without an open book there is no Back action.
  void Enter(std::span<const std::string> books, std::optional<std::size_t> current, std::uint16_t margin, bool touch,
             bool hints, core::StorageStatus status = core::StorageStatus::kOk) noexcept;
  void OnInput(const core::InputEvent& event) noexcept;
  void Tick() noexcept;
  // Presses after a choice belong to the screen that it opens.
  std::optional<core::InputEvent> NextInput() noexcept;
  void Sleep() noexcept;
  bool Resting() const noexcept { return sleep_ == SleepStage::kAsleep; }
  bool Idle() const noexcept;
  bool WorkWaiting() const noexcept;
  // Once Done(), the desk is free and Chosen() holds the book to open,
  // or nothing for Back.
  const core::InputEvent& LastInput() const noexcept { return last_; }
  bool Done() const noexcept { return done_; }
  std::optional<std::size_t> Chosen() const noexcept { return list_.Chosen(); }
  const Menu& List() const noexcept { return menu_; }
  const MenuDrawer::Spots& Spots() const noexcept { return spots_; }

 private:
  void Draw() noexcept;
  void DrawEmpty() noexcept;
  void Take(const core::InputEvent& event) noexcept;
  void PanelFailed() noexcept;

  Desk& desk_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  LibraryList list_;
  Menu menu_{list_};
  MenuDrawer::Frame frame_;
  MenuDrawer::Spots spots_;
  std::uint16_t margin_ = 0;
  core::StorageStatus status_ = core::StorageStatus::kOk;
  std::array<core::InputEvent, 16> waiting_{};
  core::InputEvent last_{};
  std::size_t first_ = 0;
  std::size_t count_ = 0;
  bool showing_ = false;
  bool down_ = false;
  enum class SleepStage : std::uint8_t { kAwake, kRequested, kBand, kAsleep };
  SleepStage sleep_ = SleepStage::kAwake;
  bool done_ = false;
};

}  // namespace bn::reader
