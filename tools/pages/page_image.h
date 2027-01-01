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

namespace bn::tools {

// The page that DrawPage() draws, and the objects that it needs.
struct PageSource {
  // The reader must have the chapter open.
  epub::SegmentReader& reader;
  std::size_t chapter = 0;
  // The page's lines, as the pager returned them.
  std::span<const layout::ChapterLine> lines;
  // The objects that laid out the lines, and the faces that they used.
  const draw::FontImage& fonts;
  layout::FaceSetting& setting;
  layout::FaceMeasure& measure;
  // The book's open bundle, and the path of its file. The EPUB with the book's
  // pictures must be beside it, with `.epub` in place of `.bundle`.
  epub::Bundle& bundle;
  std::string bundlePath;
  // The distance of the text from the left and the top edge of the panel, and
  // the height of the page's text.
  std::uint16_t margin = 0;
  std::uint16_t height = 0;
};

// A picture of the page.
struct DrawnPicture {
  std::uint16_t number = 0;  // The picture's number in the book.
  std::uint16_t width = 0;
  std::uint16_t height = 0;
  bool shown = false;
  std::string note;  // The reason, if `shown` is false.
};

struct DrawnPage {
  PanelImage image;
  reader::PageDrawer::LeftOut drawerLeftOut;
  std::vector<DrawnPicture> pictures;
};

// Draws a page for `bn-pages --image` with the book viewer's own classes, such
// as reader::PageDrawer and reader::PagePictures (docs/pages.md). Returns false,
// with the reason in `error`, if there is not enough memory, if it cannot open
// the bundle's folder, or if the glyph panel fails. If reading the chapter
// fails, DrawPage() draws the part of the page that it has read.
bool DrawPage(const PageSource& source, const ImagePanel& panel, DrawnPage& drawn, std::string& error);

}  // namespace bn::tools
