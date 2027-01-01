#include "page_image.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "books/card_paths.h"
#include "books/page_pictures.h"
#include "core/storage.h"
#include "desktop/folder_storage.h"

namespace bn::tools {

namespace {

// The memory for the page's bitmaps, as large as the book viewer's
// (reader::BookViewer::kBitmapBytes).
constexpr std::size_t kBitmapBytes = 16384;
// Where the tool caches the pictures that it makes from the EPUB, under the
// bundle's folder: where the book viewer caches them on the card.
constexpr std::string_view kPictures = reader::kPicturesFolder;

}  // namespace

bool DrawPage(const PageSource& source, const ImagePanel& panel, DrawnPage& drawn, std::string& error) {
  ImageDesk desk(panel, source.fonts);
  ui::GlyphPanel& glyphs = desk.Glyphs();
  reader::PageDrawer drawer(desk.Clock(), desk.Stream(), source.setting, source.measure);
  std::vector<std::uint8_t> bitmaps(kBitmapBytes);
  if (!desk.Start() || !drawer.Start()) {
    error = "not enough memory to draw the page";
    return false;
  }
  glyphs.UseBitmaps(bitmaps);

  // PagePictures makes the book's pictures from its EPUB, which is beside
  // the bundle with .epub in place of .bundle, and caches them under the
  // bundle's folder, where the viewer caches them on the card.
  const std::filesystem::path bundlePath(source.bundlePath);
  const std::filesystem::path folder =
      bundlePath.has_parent_path() ? bundlePath.parent_path() : std::filesystem::path(".");
  hw::FolderStorage storage(folder.string());
  if (storage.Start() != core::StorageStatus::kOk) {
    error = "cannot read the folder " + folder.string();
    return false;
  }
  reader::PagePictures pictures(storage, desk.Clock(), kPictures, panel.levels, glyphs.PageWidth());
  std::string epubName = bundlePath.filename().string();
  if (epubName.ends_with(".bundle")) {
    epubName.resize(epubName.size() - std::string_view(".bundle").size());
  }
  pictures.Book(source.bundle, "/" + epubName + ".epub");
  glyphs.UsePictureRows(&pictures);

  drawer.Begin(source.reader, source.chapter, source.lines, {.panel = glyphs, .bitmaps = bitmaps, .pictures = pictures},
               source.margin, source.margin, source.height);
  while (!drawer.Step()) {
  }
  if (pictures.Any()) {
    pictures.BeginMaking();
    while (pictures.Step()) {
    }
  }

  if (!desk.Show(drawn.image, error)) {
    return false;
  }
  drawn.drawerLeftOut = drawer.Left();
  drawn.pictures.clear();
  for (std::uint32_t i = 0; i < pictures.Count(); ++i) {
    const char* note = pictures.Note(i);
    drawn.pictures.push_back({.number = pictures.Number(i),
                              .width = pictures.Width(i),
                              .height = pictures.Height(i),
                              .shown = pictures.StateOf(i) == reader::PagePictures::State::kKept,
                              .note = note != nullptr ? note : ""});
  }
  for (std::size_t i = 0; i < pictures.BitmapCount(); ++i) {
    const reader::PagePictures::BitmapRecord picture = pictures.Bitmap(i);
    drawn.pictures.push_back({.number = picture.number,
                              .width = picture.width,
                              .height = picture.height,
                              .shown = picture.state == reader::PagePictures::State::kKept,
                              .note = picture.note != nullptr ? picture.note : ""});
  }
  return true;
}

}  // namespace bn::tools
