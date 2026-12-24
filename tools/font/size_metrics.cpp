#include "font/size_metrics.h"

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <limits>
#include <utility>
#include <vector>

#include "core/checksum.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "font/face_plan.h"
#include "font/glyph.h"
#include "font/preset.h"

namespace bn::font_tool {

namespace {

// The version of the rules that draw a glyph, in the key of a stored glyph.
// Raise it with any change to what DrawGlyph() draws or measures, so that the
// store finds none of the glyphs drawn before. The X4 trial has version 1, and
// its keys name characters, not the font's glyphs.
constexpr std::uint16_t kRules = 2;

}  // namespace

struct SizeMetrics::Source {
  FT_Library library = nullptr;
  FT_Face font = nullptr;
  std::uint32_t checksum = 0;
  FaceFile file;
  std::vector<CodePoints> characters;
  FacePlan plan;
  MeasuredFace measured;
  draw::FontImage image;
  GlyphWork work;
  Picture scratch;

  Source() = default;
  Source(const Source&) = delete;
  Source& operator=(const Source&) = delete;
  ~Source() {
    if (font != nullptr) {
      FT_Done_Face(font);
    }
    if (library != nullptr) {
      FT_Done_FreeType(library);
    }
  }
};

SizeMetrics::SizeMetrics() = default;
SizeMetrics::~SizeMetrics() = default;

bool SizeMetrics::Open(std::span<const std::uint8_t> font, draw::FaceRole role, std::span<const CodePoints> ranges) {
  source_.reset();
  if (font.empty() || font.size() > static_cast<std::size_t>(std::numeric_limits<FT_Long>::max()) || ranges.empty() ||
      (role != draw::FaceRole::kSerif && role != draw::FaceRole::kSans)) {
    return false;
  }
  std::uint32_t next = 0;
  for (const auto& [first, last] : ranges) {
    if (first < next || last < first || last > 0x10FFFF) {
      return false;
    }
    next = last + 1;
  }
  auto source = std::make_unique<Source>();
  if (FT_Init_FreeType(&source->library) != 0 ||
      FT_New_Memory_Face(source->library, font.data(), static_cast<FT_Long>(font.size()), 0, &source->font) != 0 ||
      !FT_IS_SCALABLE(source->font)) {
    return false;
  }
  source->file.role = role;
  source->file.style = IsItalic(source->font) ? draw::kItalic : 0;
  source->checksum = core::Crc32(font);
  source->characters.assign(ranges.begin(), ranges.end());
  source->plan = PlanFor(source->font, source->characters);
  source_ = std::move(source);
  return true;
}

bool SizeMetrics::Choose(std::uint16_t size) {
  if (!source_) {
    return false;
  }
  auto& source = *source_;
  const auto current = Face();
  if (current.Valid() && current.Size() == size) {
    return true;
  }
  source.image.Close();
  source.measured = {};
  if (size < kSmallestSize || size > kLargestSize ||
      !MeasureFace(source.font, source.file, source.characters, source.plan, size, source.measured)) {
    return false;
  }
  return source.image.Open(source.measured.tables) == draw::FontStatus::kOk;
}

draw::Face SizeMetrics::Face() const { return source_ ? source_->image.FaceAt(0) : draw::Face{}; }

draw::FaceLines SizeMetrics::Lines() const { return source_ ? source_->image.Lines(Face()) : draw::FaceLines{}; }

std::size_t SizeMetrics::TableBytes() const {
  return source_ ? source_->measured.tables.size() + source_->measured.fontGlyphs.size() * sizeof(std::uint32_t) : 0;
}

SizeMetrics::Result SizeMetrics::PictureFor(std::uint32_t index, draw::GlyphStore& store, draw::StoredGlyph& result) {
  result = {};
  const auto face = Face();
  draw::Glyph metrics;
  if (!source_ || !face.GlyphAt(index, metrics) || index >= source_->measured.fontGlyphs.size()) {
    return Result::kFailed;
  }
  auto& source = *source_;
  // The font's own glyph number keeps the key the same in a different character
  // set, and covers glyphs with no character.
  const draw::GlyphKey key{
      .font = source.checksum, .glyph = source.measured.fontGlyphs[index], .size = face.Size(), .rules = kRules};
  const auto matches = [&metrics](const draw::StoredGlyph& glyph) {
    return glyph.advance == metrics.advance && glyph.width == metrics.width && glyph.height == metrics.height &&
           glyph.left == metrics.left && glyph.top == metrics.top && glyph.leftMoved == metrics.leftMoved &&
           glyph.rightMoved == metrics.rightMoved;
  };
  draw::StoredGlyph hit;
  if (draw::StoredGlyph::Read(store.Find(key), hit) && matches(hit)) {
    result = hit;
    return Result::kHit;
  }
  auto& picture = source.scratch;
  if (DrawGlyph(source.font, key.glyph, source.file.style == 0, picture, source.work) != DrawStatus::kDrawn) {
    return Result::kFailed;
  }
  const draw::StoredGlyph drawn{.advance = picture.advance,
                                .width = picture.width,
                                .height = picture.height,
                                .left = picture.left,
                                .top = picture.top,
                                .leftMoved = picture.leftMoved,
                                .rightMoved = picture.rightMoved,
                                .picture = picture.bytes};
  if (!matches(drawn)) {
    return Result::kFailed;
  }
  // A full store can decline the write. Its owner decides when to erase.
  (void)store.Put(key, drawn.Head(), drawn.picture);
  result = drawn;
  return Result::kDrawn;
}

}  // namespace bn::font_tool
