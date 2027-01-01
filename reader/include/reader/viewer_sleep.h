#pragma once

#include <cstdint>

#include "books/page_finder.h"
#include "core/trace_stream.h"
#include "core/work_slice.h"
#include "reader/sleep_drawer.h"
#include "settings/reader_settings.h"
#include "ui/desk.h"

namespace bn::reader {

// Shows the sleep screen, and then puts the panel to sleep.
// docs/viewer-sleep.md explains the design.
//
// Call Request() when the application requests sleep. When the viewer has ended
// its other work and saved the reading position, call Begin(). If Redrawing()
// is then true, draw the page shown again and call Redrawn(). After that, call
// Step() until it returns kAsleep or kPanelFailed. Used by one task.
class ViewerSleep final {
 public:
  ViewerSleep(ui::Desk& desk, PageFinder& finder, core::TraceStream& stream) noexcept
      : desk_(desk), finder_(finder), stream_(stream), drawer_(stream, desk.drawer, desk.panel) {}

  // Requests sleep. A second request has no effect.
  void Request() noexcept {
    if (!Requested()) {
      stage_ = Stage::kRequested;
    }
  }
  bool Requested() const noexcept { return stage_ != Stage::kAwake; }
  // Returns whether the viewer must draw the page shown again, for the band.
  bool Redrawing() const noexcept { return stage_ == Stage::kRedrawing; }
  // Returns whether to call Step() again without waiting for the panel.
  bool WorkWaiting() const noexcept;

  // The contents of the glyph panel's list.
  enum class Page : std::uint8_t {
    kMissing,  // No page of text is open.
    kStale,    // The list does not hold the page shown.
    kCurrent,  // The list holds the page shown.
  };
  // Begins to draw `screen`, or the plain page if it cannot draw `screen`.
  void Begin(SleepScreen screen, const SleepDrawer::Page& page, Page contents) noexcept;
  // Draws the band over the page that the viewer has drawn again, or the plain
  // page if `success` is false.
  void Redrawn(const SleepDrawer::Page& page, bool success) noexcept;

  enum class Turn : std::uint8_t {
    kWorking,
    kCoverReady,  // Call PlaceCover(), and then continue with Step().
    kAsleep,
    kPanelFailed,
  };
  [[nodiscard]] Turn Step(const SleepDrawer::Page& page, const core::Deadline& deadline) noexcept;
  // Places the cover and shows it. Log the cover's picture before this call,
  // because the call can clear it.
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
