#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "books/cover_search.h"
#include "books/page_pictures.h"
#include "core/power.h"
#include "core/trace_stream.h"
#include "core/work_slice.h"
#include "epub/bundle.h"
#include "ui/glyph_panel.h"
#include "ui/menu_drawer.h"

namespace bn::reader {

// Draws the screen that the device shows while it sleeps. It draws into the
// glyph panel's list. docs/sleep-drawer.md describes the screens.
//
// DrawPlain() and DrawBand() finish in one call. The cover needs many turns:
// call BeginCover(), then Step() until it returns something other than
// kWorking, and then, after kMade, PlaceCover().
//
// The caller shows the list on the panel (reader/viewer_sleep.h). Used by one
// task.
class SleepDrawer final {
 public:
  // The number of picture records that a step reads while it looks for the
  // cover.
  static constexpr std::size_t kCoverRecordsPerStep = CoverSearch::kRecordsPerStep;

  // The book, and the choices for the screen.
  struct Page {
    epub::Bundle& bundle;  // Open, or closed if no book is open.
    std::optional<std::size_t> chapter;
    PagePictures& pictures;  // Set to the same book (PagePictures::Book()).
    std::uint16_t margin = 0;
    // These select the message (settings/asleep_line.h).
    core::WakeGesture wake = core::WakeGesture::kHold;
    bool batteryEmpty = false;
  };

  enum class Drawn : std::uint8_t {
    kWorking,
    kMade,   // The work on the cover has ended. Call PlaceCover(), which checks the result.
    kPlain,  // The drawer has drawn the plain page instead.
  };

  // The arguments must outlast the drawer.
  SleepDrawer(core::TraceStream& stream, ui::MenuDrawer& drawer, ui::GlyphPanel& panel) noexcept
      : stream_(stream), drawer_(drawer), panel_(panel) {}

  // Begins to look for the cover. If no book with pictures is open, logs this,
  // draws nothing, and returns false.
  [[nodiscard]] bool BeginCover(const epub::Bundle& bundle) noexcept;
  // Reads up to kCoverRecordsPerStep records or renders the cover.
  // Rendering runs at least one step before yielding on input or timeout.
  Drawn Step(const Page& page, const core::Deadline& deadline) noexcept;
  // Places the cover above the line. If PagePictures could not make the cover,
  // draws the plain page instead, and returns false.
  [[nodiscard]] bool PlaceCover(const Page& page) noexcept;

  void DrawPlain(const Page& page) noexcept;
  // Adds the band to the page that is in the glyph panel's list.
  void DrawBand(const Page& page) noexcept;

 private:
  // Draws the line, and begins to make the book's picture `number` in the size
  // that fits above the line. Returns false if the page has no room for it.
  bool BeginMaking(const Page& page, std::uint16_t number) noexcept;

  core::TraceStream& stream_;
  ui::MenuDrawer& drawer_;
  ui::GlyphPanel& panel_;

  bool making_ = false;  // The search is complete, and PagePictures makes the cover.
  CoverSearch search_;
  std::uint32_t index_ = PagePictures::kNone;  // The cover's index in PagePictures.
  std::int32_t bottom_ = 0;                    // The bottom of the room for the cover.
};

}  // namespace bn::reader
