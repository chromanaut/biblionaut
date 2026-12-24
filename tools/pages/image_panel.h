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
#include "reader/glyph_panel.h"

// The panel that bn-pages --image draws on: a panel as large as a device's,
// in the orientation for reading a book, that keeps what it receives and
// shows it as the device's panel would, in four levels, or in two where the
// device's panel has two. The code that draws a page of a book
// (page_image.h) and the code that draws a screen (screen_image.h) share it.

namespace bn::tools {

// Where a page is drawn: a panel of the size of a device's, in the
// orientation for reading a book, that shows as many levels as the device's
// panel does.
struct ImagePanel {
  std::uint16_t width = 0;
  std::uint16_t height = 0;
  std::uint32_t levels = 4;
  std::uint16_t cornerRadius = 0;
};

// What the panel shows, and the list that the glyph panel made it from.
struct PanelImage {
  ImagePanel panel;
  // Each pixel's level as the panel shows it, one byte per pixel from 0 for
  // black to 3 for white, row after row.
  std::vector<std::uint8_t> levels;
  // What is placed on the page, as the glyph panel lists it, and how much
  // had no room in its list.
  std::vector<reader::GlyphPanel::Placed> glyphs;
  std::size_t glyphsLeftOut = 0;
};

// A glyph panel over such a panel, and what else the reader's drawing code
// needs to run in a tool: a clock, and a stream for its log lines, which go
// nowhere.
class ImageDesk {
 public:
  // `fonts` holds the faces of the glyphs, and outlives the desk.
  ImageDesk(const ImagePanel& panel, const draw::FontImage& fonts);
  ~ImageDesk();
  ImageDesk(const ImageDesk&) = delete;
  ImageDesk& operator=(const ImageDesk&) = delete;

  // Starts the glyph panel. Returns false if there was not enough memory.
  [[nodiscard]] bool Start();

  core::Clock& Clock();
  core::TraceStream& Stream();
  reader::GlyphPanel& Glyphs();

  // Shows on the panel what the glyph panel lists. Returns false, with the
  // reason in `error`, if the glyph panel failed.
  bool Show(PanelImage& image, std::string& error);

 private:
  struct Parts;
  std::unique_ptr<Parts> parts_;
};

// The image as the bytes of a PNG file: gray, two bits a pixel.
std::vector<std::uint8_t> PanelPng(const PanelImage& image);

// Names each placed glyph in words, in the order the glyphs were placed: the
// face of `fonts` that its picture belongs to, by its role, style and size,
// followed by the character that the face draws the glyph for, as U+ and the
// character's number. A glyph that stands for no character of the Basic
// Multilingual Plane in its face, such as a ligature, gets # and its number
// among the face's glyphs instead. A glyph whose picture a separate source
// supplied (reader/glyph_panel.h, GlyphSource) gets `stored`. A picture that the drawer made itself gets
// `own`, a piece of a rectangle of ink gets `ink` and its level from 1 to 3,
// and a piece of an inverted rectangle gets `inverted`. A picture that two of the image's glyphs share is named as the
// first of them, and where a face draws several characters as one glyph,
// the name is that of the lowest of them.
std::vector<std::string> GlyphNames(const draw::FontImage& fonts, std::span<const reader::GlyphPanel::Placed> glyphs);

// Describes what is placed on a screen in a line for each piece of text and
// each rectangle, from the top of the page down, whatever order they were placed
// in:
//
//   text LEFT BASELINE RIGHT FACE |WORDS
//   area LEFT TOP RIGHT BOTTOM ink LEVEL
//
// in the page's pixels, up to but not including RIGHT and BOTTOM. LEFT and
// RIGHT of a text are the edges of its ink, and FACE is its face as
// GlyphNames() names it. A piece of text is a run of glyphs of one face, placed
// one after another on one baseline with no gap wider than the text is high; a
// gap that no kerning makes is a space. The glyph panel lists a rectangle in
// pieces of at most 255 pixels a side, which this function joins again. An
// inverted rectangle has `inverted` in place of its ink, and a picture from
// another source than the image has what GlyphNames() calls it.
std::vector<std::string> PlacedParts(const draw::FontImage& fonts, std::span<const reader::GlyphPanel::Placed> glyphs);

}  // namespace bn::tools
