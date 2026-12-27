#pragma once

#include <cstdint>

#include "core/clock.h"
#include "core/trace_stream.h"
#include "reader/page_finder.h"
#include "reader/reader_settings.h"
#include "reader/sleep_drawer.h"
#include "ui/desk.h"

namespace bn::reader {

// The viewer settles the reading session and saves the displayed place.
// ViewerSleep then owns the sleep screen through the last panel refresh
// and power-down. See docs/viewer-sleep.md.
class ViewerSleep final {
 public:
  ViewerSleep(ui::Desk& desk, PageFinder& finder, core::Clock& clock, core::TraceStream& stream) noexcept
      : desk_(desk), finder_(finder), stream_(stream), drawer_(clock, stream, desk.drawer, desk.panel) {}

  // Repeated requests cannot restart a redraw or a refresh.
  void Request() noexcept {
    if (!Requested()) {
      stage_ = Stage::kRequested;
    }
  }
  bool Requested() const noexcept { return stage_ != Stage::kAwake; }
  bool Redrawing() const noexcept { return stage_ == Stage::kRedrawing; }
  bool WorkWaiting() const noexcept;

  // A band can use the existing glyphs only when they still describe
  // the page shown. Otherwise ask the viewer to redraw that page once.
  enum class Page : std::uint8_t { kMissing, kStale, kCurrent };
  void Begin(SleepScreen screen, const SleepDrawer::Page& page, Page contents) noexcept;
  void Redrawn(const SleepDrawer::Page& page, bool success) noexcept;

  enum class Turn : std::uint8_t { kWorking, kCoverReady, kAsleep, kPanelFailed };
  [[nodiscard]] Turn Step(const SleepDrawer::Page& page, std::uint64_t until) noexcept;
  // On kCoverReady the viewer logs the picture before it is placed.
  void PlaceCover(const SleepDrawer::Page& page) noexcept;

 private:
  enum class Stage : std::uint8_t { kAwake, kRequested, kRedrawing, kDrawingCover, kShowing, kSleeping };
  void Plain(const SleepDrawer::Page& page) noexcept;
  void Band(const SleepDrawer::Page& page) noexcept;
  void Show(SleepScreen screen) noexcept;
  Turn PowerDown() noexcept;

  ui::Desk& desk_;
  PageFinder& finder_;
  core::TraceStream& stream_;
  SleepDrawer drawer_;
  Stage stage_ = Stage::kAwake;
};

}  // namespace bn::reader
