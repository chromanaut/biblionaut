#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "core/clock.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "ui/glyph_panel.h"

// bn-pages uses this file to draw a page of a book (page_image.h) and a screen
// (screen_image.h) as a device's panel would show them.

namespace bn::tools {

// A device's panel in the orientation for reading a book.
struct ImagePanel {
  std::uint16_t width = 0;
  std::uint16_t height = 0;
  std::uint32_t levels = 4;
  std::uint16_t cornerRadius = 0;
};

// The content of a panel, and the glyph panel's list of what it drew there.
struct PanelImage {
  ImagePanel panel;
  // One byte for each pixel, in rows: 0 for black to 3 for white.
  std::vector<std::uint8_t> levels;
  std::vector<ui::GlyphPanel::Placed> glyphs;
  // The number of items that did not fit in the glyph panel's list.
  std::size_t glyphsLeftOut = 0;
};

// An environment for the firmware's drawing code in a tool: a glyph panel that
// draws to memory, a clock, and a stream that discards its log lines.
class ImageDesk {
 public:
  // `fonts` holds the faces of the glyphs, and must outlast this object.
  ImageDesk(const ImagePanel& panel, const draw::FontImage& fonts);
  ~ImageDesk();
  ImageDesk(const ImageDesk&) = delete;
  ImageDesk& operator=(const ImageDesk&) = delete;

  // Starts the glyph panel. Returns false if there was not enough memory.
  [[nodiscard]] bool Start();

  core::Clock& Clock();
  core::TraceStream& Stream();
  ui::GlyphPanel& Glyphs();

  // Draws what the glyph panel lists, and copies the result to `image`. Returns
  // false, with the reason in `error`, if the glyph panel failed.
  bool Show(PanelImage& image, std::string& error);

 private:
  struct Parts;
  std::unique_ptr<Parts> parts_;
};

// Returns the bytes of a grayscale PNG file with two bits for each pixel.
std::vector<std::uint8_t> PanelPng(const PanelImage& image);

// Returns a name for each placed item, in the order of `glyphs`. docs/pages.md
// lists the forms of the names (Drawing a page).
//
// If several characters share a glyph, the name has the lowest of them. If
// several glyphs of the fonts image share a bitmap, the name is that of the
// first.
std::vector<std::string> GlyphNames(const draw::FontImage& fonts, std::span<const ui::GlyphPanel::Placed> glyphs);

// Describes a screen with a line for each piece of text and each rectangle,
// sorted from the top of the page down. docs/pages.md describes the lines
// (Drawing a screen).
//
// A gap between two glyphs that is wider than an eighth of the text size counts
// as a space, and a gap wider than the text size begins another piece. The
// glyph panel lists a rectangle in pieces of at most 255 by 255 pixels, and
// this function joins them.
std::vector<std::string> PlacedParts(const draw::FontImage& fonts, std::span<const ui::GlyphPanel::Placed> glyphs);

}  // namespace bn::tools
