#include "font/size_metrics.h"

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <algorithm>
#include <array>
#include <limits>
#include <set>
#include <utility>
#include <vector>

#include "core/arena.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "core/utf8.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "draw/kerning_table.h"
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

// Visit the same entries in the host and bounded trials, stopping as
// soon as the caller runs out of room.
bool Collect(const MeasurementPlan& plan, std::string_view text, const auto& add) {
  const auto hyphen = plan.Index(0x2010);
  if (!add(0) || !add(plan.Index(' ')) || !add(plan.Index('x')) || !add(hyphen != 0 ? hyphen : plan.Index('-'))) {
    return false;
  }
  // Keep substitutions for any two- or three-character slice, including
  // shorter alternatives if the line ends inside a longer ligature.
  std::uint32_t first = 0;
  std::uint32_t second = 0;
  for (std::size_t at = 0; at < text.size();) {
    const auto ch = core::CharacterAt(text, at);
    at += ch.bytes;
    const auto code = ch.good ? ch.codePoint : core::kReplacementCharacter;
    const auto current = code == 0xAD ? 0 : plan.Index(code);
    if (!add(current)) {
      return false;
    }
    if (second != 0 && current != 0) {
      for (std::size_t i = 0; i < plan.Ligatures(); ++i) {
        const auto row = plan.LigatureAt(i);
        if (row.third == 0 ? row.first == second && row.second == current
                           : row.first == first && row.second == second && row.third == current) {
          if (!add(row.glyph)) {
            return false;
          }
        }
      }
    }
    first = second;
    second = current;
  }
  return true;
}

}  // namespace

struct SizeMetrics::Source {
  FT_Library library = nullptr;
  FT_Face font = nullptr;
  std::uint32_t checksum = 0;
  FaceFile file;
  MeasurementPlan plan;
  std::span<const std::uint32_t> selected;  // Local index to full face index.
  std::vector<std::uint32_t> owned;
  std::array<std::uint32_t, draw::KerningTable::kMostGlyphs> indices{};
  Workspace workspace;
  std::size_t scratchBytes = 0;
  std::size_t layoutBytes = 0;
  MeasuredFace current;
  draw::FontImage image;
  GlyphWork work;
  Picture pictureScratch;

  bool OpenFont(std::span<const std::uint8_t> bytes, draw::FaceRole role) {
    if (bytes.empty() || bytes.size() > static_cast<std::size_t>(std::numeric_limits<FT_Long>::max()) ||
        (role != draw::FaceRole::kSerif && role != draw::FaceRole::kSans) || FT_Init_FreeType(&library) != 0 ||
        FT_New_Memory_Face(library, bytes.data(), static_cast<FT_Long>(bytes.size()), 0, &font) != 0 ||
        !FT_IS_SCALABLE(font)) {
      return false;
    }
    file.role = role;
    file.style = IsItalic(font) ? draw::kItalic : 0;
    return true;
  }

  bool Fits(std::size_t count) const {
    return !plan.MappedKerning().IsOpen() ||
           (count <= draw::KerningTable::kMostGlyphs && draw::KerningTable::WorkBytes(count) <= plan.work.size());
  }

  void ClearSize() {
    image.Close();
    selected = {};
    owned.clear();
    layoutBytes = 0;
    current = {};
  }

  bool Extend(std::uint16_t size, std::vector<std::uint32_t> nextIndices, bool replace = false) {
    const auto previous = image.FaceAt(0);
    const auto keep = !replace && previous.Size() == size ? previous : draw::Face{};
    MeasuredFace next;
    next.kerningFits = current.kerningFits;
    if (!MeasureFace(font, file, plan, nextIndices, keep, size, next)) {
      ClearSize();
      return false;
    }
    image.Close();
    current = std::move(next);
    if (image.Open(current.tables) != draw::FontStatus::kOk) {
      ClearSize();
      return false;
    }
    owned = std::move(nextIndices);
    selected = owned;
    layoutBytes = current.tables.size();
    return true;
  }

  Preparation PrepareMapped(std::uint16_t size, std::string_view text, std::size_t limit, bool extend, bool full) {
    core::Arena scratch(workspace.scratch.data(), workspace.scratch.size());
    auto next = scratch.AllocateArray<std::uint32_t>(std::min(limit, plan.Glyphs()));
    const auto prefix = extend ? selected.size() : 0;
    if (next.empty() || prefix > next.size()) {
      return Preparation::kLimit;
    }
    std::ranges::copy(selected.first(prefix), next.begin());
    std::size_t count = prefix;
    // At most 64 entries. Append only the new ones, in plan order.
    const auto add = [&](std::uint32_t index) {
      if (std::ranges::contains(next.first(count), index)) {
        return true;
      }
      if (count == next.size()) {
        return false;
      }
      next[count++] = index;
      return true;
    };
    if (full) {
      for (std::uint32_t i = 0; i < plan.Glyphs(); ++i) {
        if (!add(i)) {
          return Preparation::kLimit;
        }
      }
    } else if (!Collect(plan, text, add)) {
      scratchBytes = scratch.Used();
      return Preparation::kLimit;
    }
    next = next.first(count);
    std::ranges::sort(next.subspan(prefix));
    if (image.FaceAt(0).Size() == size && std::ranges::equal(next, selected)) {
      scratchBytes = scratch.Used();
      return Preparation::kReady;
    }
    ParagraphFace face{next, image.FaceAt(0), selected, workspace.tables};
    const auto status = MeasureParagraph(font, file, plan.face, size, scratch, work, face);
    scratchBytes = scratch.Used();
    current.measured = face.measured;
    if (status == Preparation::kLimit) {
      return status;
    }
    if (status != Preparation::kReady || image.Open(face.tables) != draw::FontStatus::kOk) {
      ClearSize();
      return Preparation::kFailed;
    }
    std::ranges::copy(next, indices.begin());
    selected = std::span(indices).first(count);
    layoutBytes = face.tables.size();
    return Preparation::kReady;
  }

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

bool SizeMetrics::Open(std::span<const std::uint8_t> font, draw::FaceRole role, std::span<const CodePoints> ranges,
                       std::optional<MappedKerning> mapped) {
  source_.reset();
  if (ranges.empty()) {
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
  if (!source->OpenFont(font, role)) {
    return false;
  }
  source->checksum = core::Crc32(font);
  source->plan = PlanMeasurements(source->font, ranges, mapped ? KerningSource::kMapped : KerningSource::kFont);
  if (mapped) {
    if (!source->plan.mapped.Open(mapped->image, source->checksum, source->plan.fontGlyphs)) {
      return false;
    }
    source->plan.work = mapped->work;
  }
  source_ = std::move(source);
  return true;
}

std::vector<std::uint8_t> SizeMetrics::KerningImage() const {
  if (!source_ || source_->plan.MappedKerning().IsOpen()) {
    return {};
  }
  return source_->plan.kerning.Image(source_->checksum, source_->plan.fontGlyphs, source_->font->units_per_EM);
}

std::vector<std::uint8_t> SizeMetrics::PlanImage() const {
  const auto kerning = KerningImage();
  if (kerning.empty()) {
    return {};
  }
  const auto& plan = source_->plan;
  const auto length =
      draw::FacePlan::kHeaderBytes + 4 * (plan.characters.size() + plan.Glyphs()) + 8 * plan.Ligatures();
  std::vector<std::uint8_t> image(length);
  core::StoreLe32(image, 0, draw::FacePlan::kMagic);
  core::StoreLe32(image, 4, source_->checksum);
  core::StoreLe32(image, 8, static_cast<std::uint32_t>(plan.characters.size()));
  core::StoreLe32(image, 12, static_cast<std::uint32_t>(plan.Glyphs()));
  core::StoreLe32(image, 16, static_cast<std::uint32_t>(plan.Ligatures()));
  std::size_t at = draw::FacePlan::kHeaderBytes;
  for (const auto list : {std::span(plan.characters), std::span(plan.fontGlyphs)}) {
    for (const auto value : list) {
      core::StoreLe32(image, at, value);
      at += 4;
    }
  }
  for (const auto& row : plan.ligatures.ligatures) {
    for (const auto index : {row.first, row.second, row.third, row.glyph}) {
      core::StoreLe16(image, at, index);
      at += 2;
    }
  }
  image.insert(image.end(), kerning.begin(), kerning.end());
  const auto sum = core::Crc32(image);
  image.resize(image.size() + 4);
  core::StoreLe32(image, image.size() - 4, sum);
  return image;
}

bool SizeMetrics::OpenMapped(const draw::FacePlan& plan, draw::FaceRole role, Workspace work) {
  source_.reset();
  if (!plan.IsBound()) {
    return false;
  }
  auto source = std::make_unique<Source>();
  if (!source->OpenFont(plan.Font(), role)) {
    return false;
  }
  source->checksum = plan.Checksum();
  source->plan.face = plan;
  source->workspace = work;
  source_ = std::move(source);
  return true;
}

bool SizeMetrics::Choose(std::uint16_t size) {
  if (!source_) {
    return false;
  }
  auto& source = *source_;
  source.scratchBytes = 0;
  if (size < kSmallestSize || size > kLargestSize) {
    source.ClearSize();
    return false;
  }
  const auto count = source.plan.Glyphs();
  if (source.plan.face.IsBound()) {
    source.current.measured = 0;
    if (count <= source.indices.size() &&
        source.PrepareMapped(size, {}, count, Face().Size() == size, true) == Preparation::kReady) {
      return true;
    }
    source.ClearSize();
    return false;
  }
  if (!source.Fits(count)) {
    source.ClearSize();
    return false;
  }
  std::vector<std::uint32_t> indices;
  if (Face().Size() == size) {
    if (source.selected.size() == count) {
      source.current.measured = 0;
      return true;
    }
    indices.assign(source.selected.begin(), source.selected.end());
  }
  const std::set<std::uint32_t> known(indices.begin(), indices.end());
  indices.reserve(count);
  for (std::uint32_t i = 0; i < count; ++i) {
    if (!known.contains(i)) {
      indices.push_back(i);
    }
  }
  return source.Extend(size, std::move(indices));
}

SizeMetrics::Preparation SizeMetrics::PrepareParagraph(std::uint16_t size, std::string_view text, std::size_t limit,
                                                       Coverage coverage) {
  if (!source_) {
    return Preparation::kFailed;
  }
  auto& source = *source_;
  source.current.measured = 0;
  source.scratchBytes = 0;
  if (size < kSmallestSize || size > kLargestSize) {
    source.ClearSize();
    return Preparation::kFailed;
  }
  // Ligature records use 16-bit local indices.
  constexpr std::size_t kMostGlyphs = 65536;
  limit = std::min(limit, kMostGlyphs);
  if (source.plan.MappedKerning().IsOpen()) {
    limit = std::min(limit, draw::KerningTable::kMostGlyphs);
  }
  const bool same = coverage == Coverage::kExtend && Face().Size() == size;
  if (same && source.selected.size() > limit) {
    return Preparation::kLimit;
  }
  if (same && source.selected.size() == source.plan.Glyphs()) {
    return Preparation::kReady;
  }
  if (source.plan.face.IsBound()) {
    return source.PrepareMapped(size, text, limit, same, false);
  }
  // Count distinct entries, independent of paragraph length or repetition.
  std::set<std::uint32_t> needed;
  if (same) {
    needed.insert(source.selected.begin(), source.selected.end());
  }
  if (!Collect(source.plan, text, [&](std::uint32_t index) {
        needed.insert(index);
        return needed.size() <= limit;
      })) {
    return Preparation::kLimit;
  }
  if (!source.Fits(needed.size())) {
    return Preparation::kLimit;
  }
  if (same && needed.size() == source.selected.size()) {
    return Preparation::kReady;
  }
  std::vector<std::uint32_t> indices;
  indices.reserve(needed.size());
  if (same) {
    for (const auto index : source.selected) {
      indices.push_back(index);
      needed.erase(index);
    }
  }
  indices.insert(indices.end(), needed.begin(), needed.end());
  return source.Extend(size, std::move(indices), coverage == Coverage::kReplace) ? Preparation::kReady
                                                                                 : Preparation::kFailed;
}

std::size_t SizeMetrics::ScratchBytes() const { return source_ ? source_->scratchBytes : 0; }

std::size_t SizeMetrics::LastMeasured() const { return source_ ? source_->current.measured : 0; }

draw::Face SizeMetrics::Face() const { return source_ ? source_->image.FaceAt(0) : draw::Face{}; }

draw::FaceLines SizeMetrics::Lines() const { return source_ ? source_->image.Lines(Face()) : draw::FaceLines{}; }

std::size_t SizeMetrics::PlanBytes() const {
  if (!source_) {
    return 0;
  }
  const auto& plan = source_->plan;
  return std::span(plan.characters).size_bytes() + std::span(plan.fontGlyphs).size_bytes() +
         std::span(plan.ligatures.ligatures).size_bytes() + plan.kerning.Bytes();
}

std::size_t SizeMetrics::TableBytes() const {
  return source_ ? source_->layoutBytes + source_->selected.size_bytes() : 0;
}

SizeMetrics::Result SizeMetrics::PictureFor(std::uint32_t index, draw::GlyphStore& store, draw::StoredGlyph& result) {
  result = {};
  const auto face = Face();
  draw::Glyph metrics;
  if (!source_ || !face.GlyphAt(index, metrics) || index >= source_->selected.size()) {
    return Result::kFailed;
  }
  auto& source = *source_;
  // The font's own glyph number keeps the key the same in a different character
  // set, and covers glyphs with no character.
  const draw::GlyphKey key{.font = source.checksum,
                           .glyph = source.plan.FontGlyph(source.selected[index]),
                           .size = face.Size(),
                           .rules = kRules};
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
  auto& picture = source.pictureScratch;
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
