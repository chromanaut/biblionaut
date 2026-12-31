#include "draw/font.h"

#include <algorithm>
#include <utility>

#include "core/endian.h"
#include "core/text.h"
#include "core/utf8.h"

namespace bn::draw {

namespace {

using core::LoadLe16;
using core::LoadLe32;

constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kFaceBytes = 48;
constexpr std::size_t kRangeBytes = 12;
constexpr std::size_t kGlyphBytes = 12;
constexpr std::size_t kMovedGlyphBytes = 14;  // In a face that stores its glyphs' moves.
constexpr std::size_t kLigatureBytes = 8;
constexpr std::size_t kOutlineFaceBytes = 36;
constexpr std::size_t kOutlineGlyphBytes = 8;
constexpr std::size_t kLinesBytes = 8;
constexpr std::uint8_t kVersion = 2;
constexpr std::uint8_t kLastRole = std::to_underlying(FaceRole::kUi);
constexpr std::uint8_t kLastStyle = kBold | kItalic;

// Whether `count` things of `each` bytes from `at` lie inside `size` bytes.
bool Inside(std::uint64_t at, std::uint64_t count, std::uint64_t each, std::uint64_t size) noexcept {
  return at <= size && count * each <= size - at;
}

// The length of each glyph's record in the face of `record`, which depends on
// whether the face stores its glyphs' moves (`record[43]`, which opening the
// image checked is 0 or 1).
std::size_t GlyphBytesOf(std::span<const std::uint8_t> record) noexcept {
  return record[43] != 0 ? kMovedGlyphBytes : kGlyphBytes;
}

// The length of the header, the tables of faces and the records of their lines.
constexpr std::size_t HeadBytes(std::size_t faces, std::size_t outlines, std::size_t lines = 0) noexcept {
  return kHeaderBytes + (faces * kFaceBytes) + (outlines * kOutlineFaceBytes) + (lines * kLinesBytes);
}

std::size_t FamilyBytes(std::uint8_t flags, std::size_t faces, std::size_t outlines) noexcept {
  return (flags & kFontFamilies) == 0 ? 0 : faces + outlines + ((flags >> 2U) * kFamilyRecordBytes);
}

// Returns the number of bytes to keep mapped, including any layout checksum,
// or zero if the header is invalid or those bytes would not fit in the image.
std::size_t ReadHeader(std::span<const std::uint8_t> header, std::size_t& faces, std::size_t& outlines,
                       std::size_t& lines, std::uint32_t& bytes) noexcept {
  if (header.size() < kHeaderBytes || header[0] != 'B' || header[1] != 'N' || header[2] != 'F' || header[3] != 'N' ||
      header[4] != kVersion) {
    return 0;
  }
  faces = LoadLe16(header, 6);
  bytes = LoadLe32(header, 8);
  outlines = LoadLe16(header, 12);
  lines = LoadLe16(header, 14);
  if (faces > FontImage::kMostFaces || outlines > FontImage::kMostOutlineFaces || (lines != 0 && lines != faces)) {
    return 0;
  }
  const std::size_t head = HeadBytes(faces, outlines, lines) + ((header[5] & kFontLayoutChecksum) != 0 ? 4U : 0U);
  if ((header[5] & kFontFamilies) != 0 &&
      ((header[5] & kFontLayoutChecksum) == 0 || (header[5] >> 2U) == 0 || (header[5] >> 2U) > kMostFontFamilies)) {
    return 0;
  }
  const auto keep = head + FamilyBytes(header[5], faces, outlines);
  return keep <= bytes ? keep : 0;
}

// Finds the number of the glyph that the `count` ranges at the start of
// `ranges` map `codePoint` to: false if they do not map it. The ranges are in
// order, so the search halves the ranges left at each step, for as long as any
// are left. So 2^32 ranges take at most 33 steps.
bool GlyphNumber(std::span<const std::uint8_t> ranges, std::uint32_t count, std::uint32_t codePoint,
                 std::uint32_t& steps, std::uint64_t& number) noexcept {
  std::uint32_t low = 0;
  std::uint32_t high = count;
  while (low < high) {
    ++steps;
    const std::uint32_t middle = low + ((high - low) / 2);
    const std::span<const std::uint8_t> range = ranges.subspan(std::size_t{middle} * kRangeBytes);
    const std::uint32_t first = LoadLe32(range, 0);
    const std::uint32_t length = LoadLe32(range, 4);
    if (codePoint < first) {
      high = middle;
    } else if (codePoint - first >= length) {
      low = middle + 1;
    } else {
      number = std::uint64_t{LoadLe32(range, 8)} + (codePoint - first);
      return true;
    }
  }
  return false;
}

std::string_view NameOf(std::span<const std::uint8_t> record) noexcept {
  return record[1] <= kMostFamilyBytes ? core::TextOf(record.subspan(2, record[1])) : std::string_view{};
}

// Check names and all references before exposing any of them to layout.
bool FamiliesGood(std::span<const std::uint8_t> head, std::size_t faces, std::size_t outlines) noexcept {
  if ((head[5] & kFontFamilies) == 0) {
    return true;
  }
  const auto table = head.last(FamilyBytes(head[5], faces, outlines));
  const auto names = table.subspan(faces + outlines);
  std::array<std::size_t, 2> counts{};
  std::array<std::array<bool, kMostFontFamilies>, 2> regular{};
  for (std::size_t at = 0; at < names.size(); at += kFamilyRecordBytes) {
    const auto record = names.subspan(at, kFamilyRecordBytes);
    const auto name = NameOf(record);
    const auto kind = record[0] & 0x7fU;
    if (kind >= counts.size() || !ValidFamilyName(name)) {
      return false;
    }
    for (std::size_t prev = 0; prev < at; prev += kFamilyRecordBytes) {
      if (NameOf(names.subspan(prev, kFamilyRecordBytes)) == name) {
        return false;
      }
    }
    regular[kind][counts[kind]++] = (record[0] & kFileFamily) != 0;
  }
  // A regular bitmap face carries a pixel size here, a regular outline
  // face its units per em.
  for (std::size_t i = 0; i < faces + outlines; ++i) {
    const auto at = i < faces ? kHeaderBytes + i * kFaceBytes : HeadBytes(faces, i - faces);
    const auto kind = head[at];
    const auto number = table[i];
    if (kind >= counts.size() || counts[kind] == 0) {
      if (number != 0) {
        return false;
      }
    } else if (number >= counts[kind]) {
      return false;
    } else if (head[at + 1] == 0 && LoadLe16(head, at + 2) != 0) {
      regular[kind][number] = true;
    }
  }
  for (std::size_t kind = 0; kind < counts.size(); ++kind) {
    for (std::size_t i = 0; i < counts[kind]; ++i) {
      if (!regular[kind][i]) {
        return false;
      }
    }
  }
  return true;
}

// Whether each of the `faces` records in `head`, and each of the `outlines`
// records after them, is a valid face record whose tables lie inside an image
// of `bytes` bytes: so that a later lookup in those tables needs to check only
// the entry that it reads.
bool RecordsGood(std::span<const std::uint8_t> head, std::size_t faces, std::size_t outlines,
                 std::uint32_t bytes) noexcept {
  for (std::size_t i = 0; i < outlines; ++i) {
    const std::span<const std::uint8_t> record =
        head.subspan(HeadBytes(faces, 0) + (i * kOutlineFaceBytes), kOutlineFaceBytes);
    if (record[0] > std::to_underlying(FaceRole::kFallback) || record[1] > kLastStyle || LoadLe16(record, 2) == 0 ||
        !Inside(LoadLe32(record, 16), LoadLe32(record, 12), kRangeBytes, bytes) ||
        !Inside(LoadLe32(record, 24), LoadLe32(record, 20), kOutlineGlyphBytes, bytes) ||
        !Inside(LoadLe32(record, 28), LoadLe32(record, 32), 1, bytes)) {
      return false;
    }
  }
  for (std::size_t i = 0; i < faces; ++i) {
    const std::span<const std::uint8_t> record = head.subspan(kHeaderBytes + (i * kFaceBytes), kFaceBytes);
    if (record[0] > kLastRole || record[1] > kLastStyle || record[43] > 1 ||
        !Inside(LoadLe32(record, 16), LoadLe32(record, 12), kRangeBytes, bytes) ||
        !Inside(LoadLe32(record, 24), LoadLe32(record, 20), GlyphBytesOf(record), bytes) ||
        !Inside(LoadLe32(record, 28), LoadLe32(record, 32), 1, bytes) ||
        !Inside(LoadLe32(record, 36), std::uint64_t{record[40]} * record[41], 1, bytes) ||
        !Inside(LoadLe32(record, 44), record[42], kLigatureBytes, bytes)) {
      return false;
    }
  }
  return FamiliesGood(head, faces, outlines);
}

}  // namespace

bool ValidFamilyName(std::string_view name) noexcept {
  if (name.empty() || name.size() > kMostFamilyBytes || name.front() == ' ' || name.back() == ' ') {
    return false;
  }
  for (std::size_t i = 0; i < name.size();) {
    const auto ch = core::CharacterAt(name, i);
    if (!ch.good || ch.codePoint < 32 || (ch.codePoint >= 127 && ch.codePoint <= 159)) {
      return false;
    }
    i += ch.bytes;
  }
  return true;
}

const char* FontStatusName(FontStatus status) noexcept {
  switch (status) {
    case FontStatus::kOk:
      return "ok";
    case FontStatus::kNotOpen:
      return "not open";
    case FontStatus::kBadImage:
      return "bad image";
    case FontStatus::kNoRoom:
      return "no room";
  }
  return "unknown";
}

// ---- A face ----

FaceRole Face::Role() const noexcept { return Valid() ? static_cast<FaceRole>(record_[0]) : FaceRole::kSerif; }
std::uint8_t Face::Style() const noexcept { return Valid() ? record_[1] : 0; }
std::uint16_t Face::Size() const noexcept { return Valid() ? LoadLe16(record_, 2) : 0; }
std::int16_t Face::Ascent() const noexcept { return Valid() ? static_cast<std::int16_t>(LoadLe16(record_, 4)) : 0; }
std::int16_t Face::Descent() const noexcept { return Valid() ? static_cast<std::int16_t>(LoadLe16(record_, 6)) : 0; }
std::uint16_t Face::LineHeight() const noexcept { return Valid() ? LoadLe16(record_, 8) : 0; }
std::uint16_t Face::XHeight() const noexcept { return Valid() ? LoadLe16(record_, 10) : 0; }
std::uint32_t Face::Glyphs() const noexcept { return Valid() ? LoadLe32(record_, 20) : 0; }
std::uint8_t Face::KernFirsts() const noexcept { return Valid() ? record_[40] : 0; }
std::uint8_t Face::KernSeconds() const noexcept { return Valid() ? record_[41] : 0; }
std::uint8_t Face::Ligatures() const noexcept { return Valid() ? record_[42] : 0; }

bool Face::Find(std::uint32_t codePoint, Glyph& glyph) const noexcept {
  steps_ = 0;
  if (!held_) {
    return false;
  }
  std::uint64_t index = 0;
  return GlyphNumber(From(LoadLe32(record_, 16)), LoadLe32(record_, 12), codePoint, steps_, index) &&
         index <= UINT32_MAX && GlyphAt(static_cast<std::uint32_t>(index), glyph);
}

bool Face::GlyphAt(std::uint32_t index, Glyph& glyph) const noexcept {
  if (!held_ || index >= Glyphs()) {
    return false;
  }
  const std::size_t each = GlyphBytesOf(record_);
  const std::span<const std::uint8_t> record = From(LoadLe32(record_, 24) + (std::size_t{index} * each));
  const std::uint8_t width = record[2];
  const std::uint8_t height = record[3];
  const std::uint32_t picture = LoadLe32(record, 8);
  const std::size_t bytes = PictureBytes(width, height);
  const std::uint32_t pictures = LoadLe32(record_, 32);
  if (!Inside(picture, bytes, 1, pictures)) {
    return false;
  }
  // The picture lies among the face's pictures, which are inside the image. So
  // its offset is no more than the image's length, which fits in 32 bits.
  const std::uint32_t at = LoadLe32(record_, 28) + picture;
  glyph = Glyph{.index = index,
                .advance = LoadLe16(record, 0),
                .width = width,
                .height = height,
                .left = static_cast<std::int8_t>(record[4]),
                .top = static_cast<std::int8_t>(record[5]),
                .picture = From(at).first(bytes),
                .pictureAt = at,
                .kernFirst = record[6],
                .kernSecond = record[7],
                .face = static_cast<std::uint16_t>(index_),
                .leftMoved = each == kMovedGlyphBytes ? static_cast<std::int8_t>(record[12]) : std::int8_t{0},
                .rightMoved = each == kMovedGlyphBytes ? static_cast<std::int8_t>(record[13]) : std::int8_t{0}};
  return true;
}

std::int8_t Face::Kern(const Glyph& first, const Glyph& second) const noexcept {
  // A class that has no row or no column in the table, which only a glyph's own
  // record could hold, means no kerning.
  const std::uint8_t firsts = KernFirsts();
  const std::uint8_t seconds = KernSeconds();
  if (!held_ || first.kernFirst == 0 || first.kernFirst > firsts || second.kernSecond == 0 ||
      second.kernSecond > seconds || !Owns(first) || !Owns(second)) {
    return 0;
  }
  // Opening the image checked that the whole table is inside it.
  const std::size_t at =
      LoadLe32(record_, 36) + (std::size_t{first.kernFirst - 1U} * seconds) + (second.kernSecond - 1U);
  return static_cast<std::int8_t>(From(at)[0]);
}

std::uint64_t Face::LigatureFirsts() const noexcept {
  const std::size_t count = Ligatures();
  if (!held_ || count == 0) {
    return 0;
  }
  // Opening the image checked that the whole list is inside it.
  const std::span<const std::uint8_t> list = From(LoadLe32(record_, 44));
  std::uint64_t firsts = 0;
  for (std::size_t i = 0; i < count; ++i) {
    firsts |= std::uint64_t{1} << (LoadLe16(list, i * kLigatureBytes) & 63U);
  }
  return firsts;
}

std::size_t Face::Ligature(std::span<const Glyph> glyphs, Glyph& ligature) const noexcept {
  const std::size_t count = Ligatures();
  if (!held_ || count == 0 || glyphs.size() < 2 || !Owns(glyphs[0]) || !Owns(glyphs[1])) {
    return 0;
  }
  // Opening the image checked that the whole list is inside it.
  const std::span<const std::uint8_t> list = From(LoadLe32(record_, 44));
  for (std::size_t i = 0; i < count; ++i) {
    const std::span<const std::uint8_t> entry = list.subspan(i * kLigatureBytes, kLigatureBytes);
    if (LoadLe16(entry, 0) != glyphs[0].index || LoadLe16(entry, 2) != glyphs[1].index) {
      continue;
    }
    const std::uint16_t third = LoadLe16(entry, 4);
    if (third != 0 && (glyphs.size() < 3 || !Owns(glyphs[2]) || glyphs[2].index != third)) {
      continue;
    }
    // If the entry names a glyph that the face does not have, or whose picture
    // cannot be read, there is no ligature.
    Glyph found;
    if (!GlyphAt(LoadLe16(entry, 6), found)) {
      return 0;
    }
    ligature = found;
    return third != 0 ? 3 : 2;
  }
  return 0;
}

// ---- A face of outlines ----

FaceRole OutlineFace::Role() const noexcept { return Valid() ? static_cast<FaceRole>(record_[0]) : FaceRole::kSerif; }
std::uint8_t OutlineFace::Style() const noexcept { return Valid() ? record_[1] : 0; }
std::uint16_t OutlineFace::Units() const noexcept { return Valid() ? LoadLe16(record_, 2) : 0; }
std::int16_t OutlineFace::Ascent() const noexcept {
  return Valid() ? static_cast<std::int16_t>(LoadLe16(record_, 4)) : 0;
}
std::int16_t OutlineFace::Descent() const noexcept {
  return Valid() ? static_cast<std::int16_t>(LoadLe16(record_, 6)) : 0;
}
std::uint16_t OutlineFace::CapHeight() const noexcept { return Valid() ? LoadLe16(record_, 8) : 0; }
std::uint16_t OutlineFace::XHeight() const noexcept { return Valid() ? LoadLe16(record_, 10) : 0; }
std::uint32_t OutlineFace::Glyphs() const noexcept { return Valid() ? LoadLe32(record_, 20) : 0; }

bool OutlineFace::Find(std::uint32_t codePoint, OutlineGlyph& glyph) const noexcept {
  steps_ = 0;
  if (!held_) {
    return false;
  }
  std::uint64_t index = 0;
  return GlyphNumber(From(LoadLe32(record_, 16)), LoadLe32(record_, 12), codePoint, steps_, index) &&
         index <= UINT32_MAX && GlyphAt(static_cast<std::uint32_t>(index), glyph);
}

bool OutlineFace::GlyphAt(std::uint32_t index, OutlineGlyph& glyph) const noexcept {
  if (!held_ || index >= Glyphs()) {
    return false;
  }
  const std::span<const std::uint8_t> record = From(LoadLe32(record_, 24) + (std::size_t{index} * kOutlineGlyphBytes));
  const std::uint16_t bytes = LoadLe16(record, 2);
  const std::uint32_t outline = LoadLe32(record, 4);
  if (!Inside(outline, bytes, 1, LoadLe32(record_, 32))) {
    return false;
  }
  // The outline lies among the face's outlines, which are inside the image.
  glyph = OutlineGlyph{
      .index = index, .advance = LoadLe16(record, 0), .outline = From(LoadLe32(record_, 28) + outline).first(bytes)};
  return true;
}

// ---- The image ----

FontStatus FontImage::Open(std::span<const std::uint8_t> image) noexcept {
  Close();
  status_ = FontStatus::kBadImage;
  std::size_t faces = 0;
  std::size_t outlines = 0;
  std::size_t lines = 0;
  std::uint32_t bytes = 0;
  const auto keep = ReadHeader(image, faces, outlines, lines, bytes);
  if (keep == 0 || bytes > image.size() || !RecordsGood(image.first(keep), faces, outlines, bytes)) {
    return status_;
  }
  familyTable_ = image.first(keep).last(FamilyBytes(image[5], faces, outlines));
  head_ = image.first(bytes);
  faces_ = faces;
  outlineFaces_ = outlines;
  lines_ = lines != 0;
  status_ = FontStatus::kOk;
  return status_;
}

FontStatus FontImage::Open(core::ByteMap& map) noexcept {
  Close();
  status_ = FontStatus::kBadImage;
  const std::size_t size = map.Size();
  if (size < kHeaderBytes) {
    return status_;
  }
  // Map the header by itself first: it holds the length of the tables of faces.
  const std::span<const std::uint8_t> header = map.Map(0, kHeaderBytes);
  if (header.empty()) {
    status_ = FontStatus::kNoRoom;
    return status_;
  }
  std::size_t faces = 0;
  std::size_t outlines = 0;
  std::size_t lines = 0;
  std::uint32_t bytes = 0;
  const std::size_t keep = ReadHeader(header, faces, outlines, lines, bytes);
  map.Unmap(header);
  if (keep == 0 || bytes > size) {
    return status_;
  }
  const std::span<const std::uint8_t> head = map.Map(0, keep);
  if (head.empty()) {
    status_ = FontStatus::kNoRoom;
    return status_;
  }
  // Read the mapped header again before using any length-dependent offsets.
  if (ReadHeader(head, faces, outlines, lines, bytes) != keep || bytes > size ||
      !RecordsGood(head, faces, outlines, bytes)) {
    map.Unmap(head);
    return status_;
  }
  map_ = &map;
  familyTable_ = head.last(FamilyBytes(head[5], faces, outlines));
  head_ = head;
  faces_ = faces;
  outlineFaces_ = outlines;
  lines_ = lines != 0;
  status_ = FontStatus::kOk;
  return status_;
}

std::optional<std::uint32_t> FontImage::LayoutChecksum() const noexcept {
  if (head_.empty() || (head_[5] & kFontLayoutChecksum) == 0) {
    return std::nullopt;
  }
  return LoadLe32(head_, HeadBytes(faces_, outlineFaces_, lines_ ? faces_ : 0));
}

void FontImage::Close() noexcept {
  ReleaseFaces();
  if (map_ != nullptr) {
    map_->Unmap(head_);
  }
  map_ = nullptr;
  familyTable_ = {};
  head_ = {};
  faces_ = 0;
  outlineFaces_ = 0;
  lines_ = false;
  status_ = FontStatus::kNotOpen;
}

bool FontImage::Owns(const Face& face) const noexcept {
  // A face of this image points at the record that the image has at the face's
  // number.
  return face.Valid() && face.index_ < faces_ &&
         face.record_.data() == head_.subspan(kHeaderBytes + (face.index_ * kFaceBytes)).data();
}

bool FontImage::Hold(Face& face) noexcept {
  if (!Owns(face)) {
    return false;
  }
  if (map_ == nullptr) {
    return true;
  }
  // The face's stretch of the image runs from the start of its first table to
  // the end of its last, including its kerning and its ligatures if it has any.
  // Opening the image checked that each table is inside it.
  const std::span<const std::uint8_t> record = face.record_;
  const std::uint64_t rangesAt = LoadLe32(record, 16);
  const std::uint64_t glyphsAt = LoadLe32(record, 24);
  const std::uint64_t picturesAt = LoadLe32(record, 28);
  std::uint64_t begins = std::min({rangesAt, glyphsAt, picturesAt});
  std::uint64_t ends = std::max({rangesAt + (std::uint64_t{LoadLe32(record, 12)} * kRangeBytes),
                                 glyphsAt + (std::uint64_t{LoadLe32(record, 20)} * GlyphBytesOf(record)),
                                 picturesAt + LoadLe32(record, 32)});
  if (face.KerningBytes() > 0) {
    const std::uint64_t kerningAt = LoadLe32(record, 36);
    begins = std::min(begins, kerningAt);
    ends = std::max<std::uint64_t>(ends, kerningAt + face.KerningBytes());
  }
  if (face.Ligatures() > 0) {
    const std::uint64_t ligaturesAt = LoadLe32(record, 44);
    begins = std::min(begins, ligaturesAt);
    ends = std::max<std::uint64_t>(ends, ligaturesAt + (std::uint64_t{face.Ligatures()} * kLigatureBytes));
  }
  if (!HoldStretch(face.index_, begins, ends, face.bytes_, face.base_)) {
    return false;
  }
  face.held_ = true;
  return true;
}

bool FontImage::Hold(OutlineFace& face) noexcept {
  if (!face.Valid() || face.index_ >= outlineFaces_ || face.record_.data() != OutlineRecord(face.index_).data()) {
    return false;
  }
  if (map_ == nullptr) {
    return true;
  }
  // Opening the image checked that each of the face's tables is inside it.
  const std::span<const std::uint8_t> record = face.record_;
  const std::uint64_t rangesAt = LoadLe32(record, 16);
  const std::uint64_t glyphsAt = LoadLe32(record, 24);
  const std::uint64_t outlinesAt = LoadLe32(record, 28);
  const std::uint64_t begins = std::min({rangesAt, glyphsAt, outlinesAt});
  const std::uint64_t ends = std::max({rangesAt + (std::uint64_t{LoadLe32(record, 12)} * kRangeBytes),
                                       glyphsAt + (std::uint64_t{LoadLe32(record, 20)} * kOutlineGlyphBytes),
                                       outlinesAt + LoadLe32(record, 32)});
  if (!HoldStretch(faces_ + face.index_, begins, ends, face.bytes_, face.base_)) {
    return false;
  }
  face.held_ = true;
  return true;
}

bool FontImage::HoldStretch(std::size_t index, std::uint64_t begins, std::uint64_t ends,
                            std::span<const std::uint8_t>& bytes, std::size_t& base) noexcept {
  for (std::size_t i = 0; i < held_; ++i) {
    if (heldFaces_[i].index == index) {
      bytes = heldFaces_[i].bytes;
      base = heldFaces_[i].base;
      return true;
    }
  }
  if (held_ == kMostHeld) {
    return false;
  }
  std::span<const std::uint8_t> stretch;
  if (ends > begins) {
    stretch = map_->Map(static_cast<std::size_t>(begins), static_cast<std::size_t>(ends - begins));
    if (stretch.empty()) {
      return false;
    }
  }
  heldFaces_[held_] = HeldFace{.index = index, .bytes = stretch, .base = static_cast<std::size_t>(begins)};
  ++held_;
  bytes = stretch;
  base = static_cast<std::size_t>(begins);
  return true;
}

void FontImage::ReleaseFaces() noexcept {
  for (std::size_t i = 0; i < held_; ++i) {
    map_->Unmap(heldFaces_[i].bytes);
    heldFaces_[i] = HeldFace{};
  }
  held_ = 0;
}

std::size_t FontImage::HeldBytes() const noexcept {
  std::size_t bytes = 0;
  for (std::size_t i = 0; i < held_; ++i) {
    bytes += heldFaces_[i].bytes.size();
  }
  return bytes;
}

std::span<const std::uint8_t> FontImage::Bytes(std::size_t at, std::size_t length) const noexcept {
  if (map_ == nullptr) {
    return Inside(at, length, 1, head_.size()) ? head_.subspan(at, length) : std::span<const std::uint8_t>{};
  }
  for (std::size_t i = 0; i < held_; ++i) {
    const HeldFace& held = heldFaces_[i];
    if (at >= held.base && Inside(at - held.base, length, 1, held.bytes.size())) {
      return held.bytes.subspan(at - held.base, length);
    }
  }
  return {};
}

Face FontImage::FaceAt(std::size_t index) const noexcept {
  if (index >= faces_) {
    return {};
  }
  Face face(head_.subspan(kHeaderBytes + (index * kFaceBytes), kFaceBytes), index);
  if (map_ == nullptr) {
    face.bytes_ = head_;
    face.held_ = true;
    return face;
  }
  for (std::size_t i = 0; i < held_; ++i) {
    if (heldFaces_[i].index == index) {
      face.bytes_ = heldFaces_[i].bytes;
      face.base_ = heldFaces_[i].base;
      face.held_ = true;
    }
  }
  return face;
}

Face FontImage::FaceForPicture(std::size_t at, std::size_t length) const noexcept {
  if (length == 0) {
    return {};
  }
  std::size_t found = faces_;
  for (std::size_t i = 0; i < faces_; ++i) {
    const auto record = head_.subspan(kHeaderBytes + (i * kFaceBytes), kFaceBytes);
    const auto base = LoadLe32(record, 28);
    if (at >= base && Inside(at - base, length, 1, LoadLe32(record, 32))) {
      if (found != faces_) {
        return {};  // Shared pictures cannot identify a unique face.
      }
      found = i;
    }
  }
  return FaceAt(found);
}

FaceLines FontImage::Lines(const Face& face) const noexcept {
  if (!lines_ || !Owns(face)) {
    return {};
  }
  // Opening the image checked that every face's record of lines is inside it.
  const std::span<const std::uint8_t> record =
      head_.subspan(HeadBytes(faces_, outlineFaces_) + (face.index_ * kLinesBytes), kLinesBytes);
  return {.underline = static_cast<std::int16_t>(LoadLe16(record, 0)),
          .underlineThickness = LoadLe16(record, 2),
          .strikeout = static_cast<std::int16_t>(LoadLe16(record, 4)),
          .strikeoutThickness = LoadLe16(record, 6)};
}

std::span<const std::uint8_t> FontImage::OutlineRecord(std::size_t index) const noexcept {
  return head_.subspan(HeadBytes(faces_, index), kOutlineFaceBytes);
}

OutlineFace FontImage::OutlinesAt(std::size_t index) const noexcept {
  if (index >= outlineFaces_) {
    return {};
  }
  OutlineFace face(OutlineRecord(index), index);
  if (map_ == nullptr) {
    face.bytes_ = head_;
    face.held_ = true;
    return face;
  }
  for (std::size_t i = 0; i < held_; ++i) {
    if (heldFaces_[i].index == faces_ + index) {
      face.bytes_ = heldFaces_[i].bytes;
      face.base_ = heldFaces_[i].base;
      face.held_ = true;
    }
  }
  return face;
}

OutlineFace FontImage::FindOutlines(FaceRole role, std::uint8_t style) const noexcept {
  return FontCatalog(*this).FindOutlines({{role}, style});
}

OutlineFace FontImage::NearestOutlines(FaceRole role, std::uint8_t style) const noexcept {
  return FontCatalog(*this).NearestOutlines({{role}, style});
}

Face FontImage::Find(FaceRole role, std::uint8_t style, std::uint16_t size) const noexcept {
  return FontCatalog(*this).Find({{role}, style}, size);
}

Face FontImage::Nearest(FaceRole role, std::uint8_t style, std::uint16_t size) const noexcept {
  return FontCatalog(*this).Nearest({{role}, style}, size);
}

std::uint8_t FontCatalog::Count(FaceRole kind) const noexcept {
  if (kind != FaceRole::kSerif && kind != FaceRole::kSans) {
    return 0;
  }
  std::uint8_t count = 0;
  if (families_.empty() && !image_.familyTable_.empty()) {
    for (std::size_t at = image_.Faces() + image_.OutlineFaces(); at < image_.familyTable_.size();
         at += kFamilyRecordBytes) {
      if ((image_.familyTable_[at] & 0x7fU) == std::to_underlying(kind)) {
        ++count;
      }
    }
  }
  if (count == 0 && NearestSize({{kind}, 0}, 1) != 0) {
    return 1;
  }
  return count;
}

std::string_view FontCatalog::Name(FamilyId family) const noexcept {
  if (families_.empty()) {
    for (std::size_t at = image_.Faces() + image_.OutlineFaces(); at < image_.familyTable_.size();
         at += kFamilyRecordBytes) {
      const auto record = image_.familyTable_.subspan(at, kFamilyRecordBytes);
      if ((record[0] & 0x7fU) == std::to_underlying(family.kind)) {
        if (family.number == 0) {
          return NameOf(record);
        }
        --family.number;
      }
    }
  }
  return {};
}

FamilyId FontCatalog::Preferred(FaceRole kind, std::string_view name) const noexcept {
  if (!name.empty()) {
    const auto count = Count(kind);
    for (std::uint8_t i = 0; i < count; ++i) {
      if (Name({kind, i}) == name) {
        return {kind, i};
      }
    }
  }
  return {kind};
}

bool FontCatalog::Matches(std::size_t index, FamilyId family, FaceRole kind) const noexcept {
  if (kind != family.kind) {
    return false;
  }
  if (families_.empty()) {
    return image_.familyTable_.empty() ? family.number == 0 : image_.familyTable_[index] == family.number;
  }
  return families_.size() == image_.Faces() + image_.OutlineFaces() && families_[index] == family.number;
}

std::size_t FontCatalog::Sizes(FamilyId family, std::span<std::uint16_t> sizes) const noexcept {
  std::size_t count = 0;
  std::uint16_t above = 0;
  while (count < sizes.size()) {
    std::uint16_t next = 0;
    for (std::size_t i = 0; i < image_.Faces(); ++i) {
      const Face face = image_.FaceAt(i);
      if (Matches(i, family, face.Role()) && face.Style() == 0 && face.Size() > above &&
          (next == 0 || face.Size() < next)) {
        next = face.Size();
      }
    }
    if (next == 0) {
      break;
    }
    sizes[count++] = next;
    above = next;
  }
  return count;
}

OutlineFace FontCatalog::FindOutlines(FaceId id) const noexcept {
  for (std::size_t i = 0; i < image_.OutlineFaces(); ++i) {
    const OutlineFace face = image_.OutlinesAt(i);
    if (Matches(image_.Faces() + i, id.family, face.Role()) && face.Style() == id.style) {
      return face;
    }
  }
  return {};
}

namespace {

// Bold italic, then bold, then italic. Any style can fall back to regular.
constexpr std::array<std::uint8_t, 4> Styles(std::uint8_t style) noexcept {
  return {style, static_cast<std::uint8_t>(style & kBold), static_cast<std::uint8_t>(style & kItalic), 0};
}

}  // namespace

OutlineFace FontCatalog::NearestOutlines(FaceId id) const noexcept {
  for (const auto tried : Styles(id.style)) {
    const OutlineFace face = FindOutlines({id.family, tried});
    if (face.Valid()) {
      return face;
    }
  }
  return {};
}

std::uint16_t FontCatalog::NearestSize(FaceId id, std::uint16_t size) const noexcept {
  const auto styles = Styles(id.style);
  std::uint16_t nearest = 0;
  std::uint32_t least = UINT32_MAX;
  for (std::size_t i = 0; i < image_.Faces(); ++i) {
    const Face face = image_.FaceAt(i);
    if (!Matches(i, id.family, face.Role()) || !std::ranges::contains(styles, face.Style())) {
      continue;
    }
    const auto step = face.Size();
    const auto apart = static_cast<std::uint32_t>(step > size ? step - size : size - step);
    if (step != 0 && (apart < least || (apart == least && step < nearest))) {
      nearest = step;
      least = apart;
    }
  }
  return nearest;
}

Face FontCatalog::Find(FaceId id, std::uint16_t size) const noexcept {
  for (std::size_t i = 0; i < image_.Faces(); ++i) {
    const Face face = image_.FaceAt(i);
    if (Matches(i, id.family, face.Role()) && face.Style() == id.style && face.Size() == size) {
      return face;
    }
  }
  return {};
}

Face FontCatalog::Nearest(FaceId id, std::uint16_t size) const noexcept {
  for (const auto tried : Styles(id.style)) {
    const Face face = Find({id.family, tried}, size);
    if (face.Valid()) {
      return face;
    }
  }
  return {};
}

}  // namespace bn::draw
