#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "core/clock.h"
#include "core/trace_stream.h"
#include "epub/bundle.h"
#include "reader/glyph_panel.h"
#include "reader/menu_drawer.h"
#include "reader/page_pictures.h"

namespace bn::reader {

// Draws each of the screens that the device may show while it sleeps
// (reader::SleepScreen, reader/settings_file.h) into the book viewer's panel
// list (reader/glyph_panel.h). Each screen says how to wake the device. The
// screens are:
//
//   - the book's cover, as large as fits above a line at the page's foot, with
//     its own proportions, centered across the page and in the height above
//     the line. It takes many turns: BeginCover(), then Step() until it
//     returns something other than kWorking, and once that is kMade,
//     PlaceCover();
//   - a band across the foot of the page that the list holds (DrawBand());
//   - the plain page: the book's title, and which chapter is open
//     (DrawPlain()).
//
// For a book with no cover, or a cover that it cannot show, it draws the plain
// page instead, and logs why.
//
// The book viewer (reader/book_viewer.h) decides which screen to show, has the
// panel show what is drawn, and puts the panel to sleep. It is used by one
// task at a time.
class SleepDrawer final {
 public:
  // How each screen says to wake the device. A device wakes only once Power
  // has been held for core::kHoldUs, so that a bump does not wake it
  // (docs/panel-and-buttons.md, Sleep).
  static constexpr std::string_view kHowToWake = "Hold the power button to wake.";
  // The line that the cover and the band show.
  static constexpr std::string_view kAsleepLine = "Asleep. Hold the power button to wake.";
  static_assert(kAsleepLine.ends_with(kHowToWake));
  // How many of the bundle's picture records a step reads as it looks for the
  // cover.
  static constexpr std::size_t kCoverRecordsPerStep = 32;

  // What it draws from and with, all of which the caller keeps: the book's
  // bundle, open or not; the chapter that is open, if one is; the page's
  // pictures, which know the book (PagePictures::Book()); the panel's own
  // pictures, for the line and the plain page (MenuDrawer); and the page's
  // margin.
  struct Page {
    epub::Bundle& bundle;
    std::optional<std::size_t> chapter;
    PagePictures& pictures;
    std::span<std::uint8_t> own;
    std::uint16_t margin = 0;
  };

  // What a step came to.
  enum class Drawn : std::uint8_t {
    kWorking,  // There is more to do.
    kMade,     // The cover is made, or cannot be: PlaceCover() places it.
    kPlain,    // It drew the plain page instead.
  };

  // All four must outlast it.
  SleepDrawer(core::Clock& clock, core::TraceStream& stream, MenuDrawer& drawer, GlyphPanel& panel) noexcept
      : clock_(clock), stream_(stream), drawer_(drawer), panel_(panel) {}

  // Begins looking for the cover. False, with the reason logged and nothing
  // drawn, where no book with pictures is open.
  [[nodiscard]] bool BeginCover(const epub::Bundle& bundle) noexcept;
  // Reads the records of at most kCoverRecordsPerStep pictures, or makes the
  // cover until `until`, and for at least one step of the pictures.
  Drawn Step(const Page& page, std::uint64_t until) noexcept;
  // Places the cover above the line, once Step() returned kMade. False where
  // the cover cannot be shown: it then drew the plain page.
  [[nodiscard]] bool PlaceCover(const Page& page) noexcept;

  // Draws the plain page.
  void DrawPlain(const Page& page) noexcept;
  // Draws the band over the page that the list holds.
  void DrawBand(std::uint16_t margin) noexcept;

 private:
  // Draws the line, and begins making the cover, picture `number` of the
  // book, at the size that fits above it. False where the page has no room
  // for it.
  bool BeginMaking(const Page& page, std::uint16_t number) noexcept;

  core::Clock& clock_;
  core::TraceStream& stream_;
  MenuDrawer& drawer_;
  GlyphPanel& panel_;

  // Whether the cover is being made; before that, which picture's record the
  // next step reads first.
  bool making_ = false;
  std::size_t look_ = 0;
  // The cover among the page's pictures, and where the room for it ends.
  std::uint32_t index_ = PagePictures::kNone;
  std::int32_t bottom_ = 0;
};

}  // namespace bn::reader
