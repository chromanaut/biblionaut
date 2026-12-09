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
// The drawing uses the viewer's own code. reader::PageDrawer places the
// page's glyphs, capitals, markers, rules, lines under text and pictures in
// a reader::GlyphPanel, reader::PagePictures makes the pictures from the
// book's EPUB, and the glyph panel hands over the page in strips, as it does
// to a device's panel. This file provides only the panel that those strips
// go to: a panel as large as the device's, in the orientation for reading a
// book, that keeps what it receives and shows it as the device's panel
// would, in four levels, or in two where the device's panel has two.

namespace bn::tools {

// Where the page is drawn: a panel of the size of a device's, in the
// orientation for reading a book, that shows as many levels as the device's
// panel does.
struct ImagePanel {
  std::uint16_t width = 0;
  std::uint16_t height = 0;
  std::uint32_t levels = 4;
};

// What the page is drawn from. `reader` has the chapter open, and `lines`
// holds the page's lines as the pager returned them. `fonts` holds the faces
// that the lines are laid out in, and `setting` and `measure` laid them out.
// `bundle` is the book's open bundle, and `bundlePath` the path of its file,
// by which the tool finds the book's EPUB for its pictures
// (reader/page_pictures.h). The page's text is `margin` in from each edge of
// the panel, and `height` high.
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

// A picture on the page, and whether it was shown.
struct DrawnPicture {
  std::uint16_t number = 0;  // In the book.
  std::uint16_t width = 0;
  std::uint16_t height = 0;
  bool shown = false;
  std::string note;  // Why it was not shown, if it was not.
};

// The page, drawn.
struct DrawnPage {
  ImagePanel panel;
  // Each pixel's level as the panel shows it, one byte per pixel from 0 for
  // black to 3 for white, row after row.
  std::vector<std::uint8_t> levels;
  // The placed glyphs, as the panel lists them, and how many glyphs had no
  // room in its list.
  std::vector<reader::GlyphPanel::Placed> glyphs;
  std::size_t glyphsLeftOut = 0;
  reader::PageDrawer::LeftOut drawerLeftOut;
  std::vector<DrawnPicture> pictures;
};

// Draws the page of `source` on `panel`. Returns false, with the reason in
// `error`, if there was not enough memory or the panel failed. If the
// chapter cannot be read again, DrawPage() draws the page as far as it read.
bool DrawPage(const PageSource& source, const ImagePanel& panel, DrawnPage& drawn, std::string& error);

// The page as the bytes of a PNG file: gray, two bits a pixel.
std::vector<std::uint8_t> PagePng(const DrawnPage& drawn);

// Names each placed glyph in words, in the order the glyphs were placed: the
// face of `fonts` that its picture belongs to, by its role, style and size,
// followed by the character that the face draws the glyph for, as U+ and the
// character's number. A glyph that stands for no character of the Basic
// Multilingual Plane in its face, such as a ligature, gets # and its number
// among the face's glyphs instead, and a picture that the drawer made itself
// gets `own`. A picture that two of the image's glyphs share is named as the
// first of them, and where a face draws several characters as one glyph,
// the name is that of the lowest of them.
std::vector<std::string> GlyphNames(const draw::FontImage& fonts, std::span<const reader::GlyphPanel::Placed> glyphs);

}  // namespace bn::tools
