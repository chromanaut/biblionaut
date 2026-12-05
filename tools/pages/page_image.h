#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "layout/chapter_pager.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "reader/glyph_panel.h"
#include "reader/page_drawer.h"

// A page of a chapter drawn as the book viewer draws one (reader/book_viewer.h),
// for bn-pages --image.
//
// The drawing is the viewer's own: reader::PageDrawer places the page's
// glyphs, capitals, markers, rules, lines under text and pictures in a
// reader::GlyphPanel, the pictures are made from the book's EPUB by
// reader::PagePictures, and the panel gives the page in strips, as it gives
// a device's panel. What is here is only the panel those strips go to: one
// as large as the device's, held the way a book is read on it, that keeps
// what it is given and shows it as the device's would, in four levels, or
// in two where the device's panel has two.

namespace bn::tools {

// Where the page is drawn: a panel of the size of a device's, as the device
// is held to be read, and showing as many levels as it does.
struct ImagePanel {
  std::uint16_t width = 0;
  std::uint16_t height = 0;
  std::uint32_t levels = 4;
};

// What is drawn from: the chapter, open, and the page's lines as the pager
// gave them; the faces they are set in, and the setting and measure they
// were set by; the book's bundle, open, and the path of its file, by which
// its EPUB is found for its pictures (reader/page_pictures.h). The page's
// text is `margin` in from each edge of the panel, and `height` high.
struct PageSource {
  epub::SegmentReader& reader;
  std::size_t chapter = 0;
  std::span<const layout::ChapterLine> lines;
  const draw::FontImage& fonts;
  layout::FaceSetting& setting;
  layout::FaceMeasure& measure;
  epub::Bundle& bundle;
  std::string bundlePath;
  std::uint16_t margin = 0;
  std::uint16_t height = 0;
};

// What a picture of the page came to.
struct DrawnPicture {
  std::uint16_t number = 0;  // In the book.
  std::uint16_t width = 0;
  std::uint16_t height = 0;
  bool shown = false;
  std::string note;  // Why not, if it is not.
};

// The page, drawn.
struct DrawnPage {
  ImagePanel panel;
  // Each pixel's level, a byte a pixel from 0 for black to 3 for white, row
  // after row, as the panel shows it.
  std::vector<std::uint8_t> levels;
  // The glyphs placed, as the panel has them, and the glyphs there was no
  // room in its list for.
  std::vector<reader::GlyphPanel::Placed> glyphs;
  std::size_t glyphsLeftOut = 0;
  reader::PageDrawer::LeftOut drawerLeftOut;
  std::vector<DrawnPicture> pictures;
};

// Draws the page of `source` on `panel`. False, with `error` saying why, if
// there was not the memory or the panel failed; a page whose chapter could
// not be read again is drawn as far as it was.
bool DrawPage(const PageSource& source, const ImagePanel& panel, DrawnPage& drawn, std::string& error);

// The page as the bytes of a PNG file: gray, two bits a pixel.
std::vector<std::uint8_t> PagePng(const DrawnPage& drawn);

// What each glyph placed is, in words, in the order they were placed: the
// face of `fonts` its picture is of, by its role, style and size, and the
// character the face draws it for, as U+ and the character's number; or,
// for a glyph that is no character's of the Basic Multilingual Plane in its
// face, such as a ligature, # and its number among the face's glyphs; or
// `own` for a picture the drawer made itself. A picture that two of the
// image's glyphs share is named as the first, and the lowest character is
// named of those a face draws as one glyph.
std::vector<std::string> GlyphNames(const draw::FontImage& fonts, std::span<const reader::GlyphPanel::Placed> glyphs);

}  // namespace bn::tools
