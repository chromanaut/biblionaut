#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "image_panel.h"
#include "layout/chapter_lines.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "reader/page_drawer.h"

// A page of a chapter drawn as the book viewer draws one (reader/book_viewer.h),
// for bn-pages --image.
//
// The drawing uses the viewer's own code. reader::PageDrawer places the
// page's glyphs, capitals, markers, rules, lines under text and pictures in
// a reader::GlyphPanel, reader::PagePictures makes the pictures from the
// book's EPUB, and the glyph panel hands over the page in strips, as it does
// to a device's panel. The strips go to a panel that keeps them
// (image_panel.h).

namespace bn::tools {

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
  PanelImage image;
  reader::PageDrawer::LeftOut drawerLeftOut;
  std::vector<DrawnPicture> pictures;
};

// Draws the page of `source` on `panel`. Returns false, with the reason in
// `error`, if there was not enough memory or the panel failed. If the
// chapter cannot be read again, DrawPage() draws the page as far as it read.
bool DrawPage(const PageSource& source, const ImagePanel& panel, DrawnPage& drawn, std::string& error);

}  // namespace bn::tools
