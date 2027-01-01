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

// Count what survived clipping and placement limits. Page chrome can
// borrow reading faces, so the face alone cannot identify book text.
struct PageCoverage {
  using Placed = ui::GlyphPanel::Placed;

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
          // The interface's own glyphs were counted above. A glyph of the
          // fallback or the interface face here is book text that no font file
          // drew.
          ++fallback;
        } else {
          ++styles[face.Style()];
        }
      }
    }
  }

  unsigned runtime = 0;
  unsigned installed = 0;
  unsigned bookRuntime = 0;
  std::array<unsigned, 4> styles{};
  unsigned fallback = 0;
  unsigned unknown = 0;
  unsigned interface = 0;
};

// The desktop control and X4 have different installed images. Compare
// positions without image offsets, then compare the pixels at those offsets.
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

  // Read the same rows as the panel, after the last pass so the extra
  // cache read cannot affect the time to the first refresh.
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

  unsigned runtime = 0;
  unsigned installed = 0;
  unsigned failed = 0;
  std::uint32_t placements = 0;
  std::uint32_t pictures = 0;
};

}  // namespace bn::trials
