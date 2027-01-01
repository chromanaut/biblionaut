#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "draw/glyph_store.h"
#include "fonts/measurement.h"
#include "fonts/runtime_face.h"
#include "layout/face_setting.h"
#include "layout/reading_choices.h"

namespace bn::trials {

// The body size, in pixels, and the characters that the font comparisons select
// from a font file (fonts::RuntimeSelection). The desktop and the devices use
// the same ones, so that you can compare their results.
inline constexpr std::uint16_t kRuntimeSize = 31;
inline constexpr std::string_view kRuntimeSample = "abcdefghijklmnopqrstuvwxyz ATVW,. office flight waffle";

// Supplies one font at several sizes, each in a RuntimeFace, for the font
// comparisons (docs/render-check.md, Several sizes on one page). `faces` must
// outlast this object.
//
// A glyph's handle names the position of its face in `faces` and the glyph's
// index in the selection. Do not measure a face again while the panel can still
// request glyphs by its handles.
//
// For each page, call Begin(), then Request() for each handle, and then Draw()
// if Totals() has misses. PictureAt() then returns the bitmaps.
class RuntimeSizes final : public layout::ParagraphFace {
 public:
  // Measures the font at each of `pixels`, one size for each face, and stores
  // the tables one after another in `storage`. `selection` and `storage` must
  // outlast the faces. Returns false if any size fails. In that case, do not use
  // any of the faces.
  [[nodiscard]] bool Measure(FT_Face font, const fonts::RuntimeSelection& selection, fonts::RuntimeFace::Work& work,
                             std::span<std::uint8_t> storage, std::span<const std::uint16_t> pixels,
                             fonts::ParagraphTimes* times = nullptr) noexcept;
  explicit RuntimeSizes(std::span<fonts::RuntimeFace> faces) noexcept : faces_(faces) {}
  draw::Face For(std::string_view text, std::uint16_t pixels) const noexcept override;
  // Returns the handle of a glyph from one of the faces, or nothing for any
  // other glyph.
  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) const noexcept;
  fonts::PageGlyphs::Counts Totals() const noexcept;
  void Begin() noexcept;
  [[nodiscard]] bool Draw(FT_Face font, draw::GlyphStore& store, fonts::RuntimeFace::Work& work) noexcept;
  [[nodiscard]] bool Request(std::uint32_t handle, draw::GlyphStore& store) noexcept;
  std::span<const std::uint8_t> PictureAt(std::uint32_t handle) const noexcept;

 private:
  std::span<fonts::RuntimeFace> faces_;
};

// Supplies three sizes of one font, and measures each size only when the layout
// first needs it (docs/render-check.md, Several sizes on one page, and Metrics
// for the saved page). Use RuntimeSizes with the same faces to draw the glyphs.
// The order in which the book needs the sizes does not change their handles.
//
// A face is decided after the first attempt to measure it, even a failed one, or
// after it accepts a seed. It then stays the same until the body size changes.
// All the constructor's arguments must outlast this object, except `pixels`.
class DemandSizes final : public layout::ParagraphFace {
 public:
  static constexpr std::size_t kSizes = 3;
  class Worker {
   public:
    // Measures `face` at `pixels`, with its tables at the start of `storage`.
    // If it fails, it leaves `face` empty, and the text keeps its installed
    // face.
    virtual void MeasureSize(fonts::RuntimeFace& face, std::uint16_t pixels,
                             std::span<std::uint8_t> storage) noexcept = 0;

   protected:
    ~Worker() = default;
  };

  // Supplies the three sizes in `pixels`, whatever body size the reader chooses.
  DemandSizes(Worker& worker, const fonts::RuntimeSelection& selection, std::span<fonts::RuntimeFace, kSizes> faces,
              std::span<const std::uint16_t, kSizes> pixels, std::span<std::uint8_t> storage) noexcept
      : worker_(worker),
        selection_(selection),
        faces_(faces),
        pixels_{pixels[0], pixels[1], pixels[2]},
        storage_(storage) {}
  // Supplies 0.83, 1, and 1.23 times the body size that ChooseBody() sets.
  DemandSizes(Worker& worker, const fonts::RuntimeSelection& selection, std::span<fonts::RuntimeFace, kSizes> faces,
              std::span<std::uint8_t> storage) noexcept
      : worker_(worker), selection_(selection), faces_(faces), storage_(storage), adjustable_(true) {}
  layout::BodyRange BodySizes(draw::FamilyId family) const noexcept override;
  void ChooseBody(std::uint16_t pixels) noexcept override;

  // Copies the tables of the only size on the page shown, and their checksum, to
  // `out`, which must not overlap the storage. Returns the number of bytes, or 0
  // if the page uses no size or more than one, one of its glyphs is missing, or
  // the tables do not fit. Call it once the panel shows the page, and before
  // RuntimeSizes::Begin() for the next page.
  [[nodiscard]] std::size_t SavePageSeed(std::span<std::uint8_t> out) const noexcept;
  // Restores the tables that SavePageSeed() saved, and moves them to the start
  // of the storage, where `seed` may already be. Call it after the viewer has
  // chosen the body size and before layout. Returns false if the seed fits none
  // of the three sizes, or if a face is already decided. Layout can still measure
  // the other faces.
  [[nodiscard]] bool RestorePageSeed(std::span<const std::uint8_t> seed) noexcept;

  // Gives the face for `pixels` its tables from `seed`, which must outlast the
  // face. Returns false if the seed is not valid for that size, or if the face
  // is already decided. Call it before layout.
  [[nodiscard]] bool Seed(std::uint16_t pixels, std::span<const std::uint8_t> seed) noexcept;
  draw::Face For(std::string_view text, std::uint16_t pixels) const noexcept override;

 private:
  Worker& worker_;
  const fonts::RuntimeSelection& selection_;
  std::span<fonts::RuntimeFace, kSizes> faces_;
  std::array<std::uint16_t, kSizes> pixels_{};
  std::span<std::uint8_t> storage_;
  mutable std::size_t used_ = 0;  // The bytes of storage_ that hold tables.
  bool adjustable_ = false;
  mutable std::array<bool, kSizes> attempted_{};  // Whether each face is decided.
};

}  // namespace bn::trials
