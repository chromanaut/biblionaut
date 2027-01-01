#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "books/page_pictures.h"
#include "core/checksum.h"
#include "draw/font.h"
#include "ui/glyph_panel.h"

namespace bn::trials {

// Counts the glyphs that the page drawer placed on a page, by the source of
// their bitmaps: a font file (Placed::Kind::kStored) or the fonts image
// (Placed::Kind::kGlyph).
struct PageCoverage {
  using Placed = ui::GlyphPanel::Placed;

  // Counts the glyphs of `page`. The first `textCount` are the text of the book,
  // and the others belong to the interface. The face does not identify the
  // interface's glyphs, because the header and the footer can use a reading face.
  void Count(std::span<const Placed> page, std::size_t textCount, const draw::FontImage& fonts) noexcept {
    *this = {};
    for (std::size_t i = 0; i < page.size(); ++i) {
      const auto& placed = page[i];
      if (placed.kind == Placed::Kind::kStored) {
        ++runtime;
        if (i < textCount) {
          ++bookRuntime;
        }
      } else if (placed.kind == Placed::Kind::kGlyph) {
        ++installed;
        if (i >= textCount) {
          ++interface;
          continue;
        }
        const auto face = fonts.FaceForPicture(placed.picture, draw::PictureBytes(placed.width, placed.height));
        if (!face.Valid()) {
          ++unknown;
        } else if (face.Role() == draw::FaceRole::kFallback || face.Role() == draw::FaceRole::kUi) {
          ++fallback;
        } else {
          ++styles[face.Style()];
        }
      }
    }
  }

  unsigned runtime = 0;              // From a font file.
  unsigned installed = 0;            // From the fonts image.
  unsigned bookRuntime = 0;          // Text of the book from a font file.
  std::array<unsigned, 4> styles{};  // Text of the book from a reading face of the image, by its style.
  unsigned fallback = 0;             // Text of the book from the image's fallback or interface face.
  unsigned unknown = 0;              // Text of the book whose face is not in the image.
  unsigned interface = 0;            // The interface, from the image.
};

// Checksums of a page's glyphs, to compare the same page on the desktop and on a
// device. The two fonts images can hold the same bitmap at different offsets, so
// `placements` leaves out the offsets, and `pictures` covers the bitmaps.
// `placements` includes the handles of glyphs from a font file, so compare it
// only between runs with the same selection of glyphs.
struct MixedPage {
  using Placed = ui::GlyphPanel::Placed;

  MixedPage(std::span<const Placed> page, const draw::FontImage& fonts,
            const ui::GlyphPanel::GlyphSource& source) noexcept {
    for (auto placed : page) {
      const auto length = draw::PictureBytes(placed.width, placed.height);
      std::span<const std::uint8_t> picture;
      switch (placed.kind) {
        case Placed::Kind::kStored:
          ++runtime;
          picture = source.Picture(placed.picture);
          break;
        case Placed::Kind::kGlyph:
          ++installed;
          picture = fonts.Bytes(placed.picture, length);
          placed.picture = 0;
          break;
        default:
          ++failed;
          continue;
      }
      placements = core::Crc32(std::bit_cast<std::array<std::uint8_t, sizeof(Placed)>>(placed), placements);
      if (picture.size() != length || picture.empty()) {
        ++failed;
      } else {
        pictures = core::Crc32(picture, pictures);
      }
    }
  }

  // Returns the checksum of the sample book's illustration, or 0 if the page has
  // no picture. Returns nothing if the page has any other picture, or if the
  // cache cannot supply a row. Call it after the panel has finished with the
  // page, so that reading the cache does not delay the refresh.
  static std::optional<std::uint32_t> Illustration(reader::PagePictures& images) noexcept {
    if (!images.Any()) {
      return 0;
    }
    std::array<std::uint8_t, 40> row{};
    if (images.Count() != 1 || images.BitmapCount() != 0 || images.Width(0) != row.size() || images.Height(0) != 30) {
      return std::nullopt;
    }
    std::uint32_t sum = 0;
    for (std::uint32_t y = 0; y < images.Height(0); ++y) {
      if (!images.Row(0, y, row)) {
        return std::nullopt;
      }
      sum = core::Crc32(row, sum);
    }
    return sum;
  }

  unsigned runtime = 0;          // Glyphs from a font file.
  unsigned installed = 0;        // Glyphs from the fonts image.
  unsigned failed = 0;           // Items that are not glyphs, or whose bitmap is missing.
  std::uint32_t placements = 0;  // The CRC-32 of the glyphs' positions, sizes, and handles.
  std::uint32_t pictures = 0;    // The CRC-32 of the glyphs' bitmaps.
};

}  // namespace bn::trials
