#include "epub/segment.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "core/endian.h"
#include "segment_format.h"

namespace bn::epub {

namespace {

using core::LoadLe16;
using core::LoadLe32;
using core::StoreLe16;
using core::StoreLe32;

constexpr std::uint8_t kMostDirection = 1;
constexpr std::size_t kMasks = 4;
using segment_format::kMarkerBytes;
using segment_format::kMarkerMask;
using segment_format::kOuterCountShift;
using segment_format::kOuterMarkerBytes;
static_assert(kMostOuterMarkers <= (0xFFU >> kOuterCountShift), "the marker's byte cannot count the outer markers");
static_assert(kBlockStyleMostBytes == 82 + (kMostOuterMarkers * kOuterMarkerBytes));

void PutLength(std::span<std::uint8_t> bytes, std::size_t& at, const StyleLength& length) noexcept {
  StoreLe16(bytes, at, static_cast<std::uint16_t>(length.em));
  StoreLe16(bytes, at + 2, static_cast<std::uint16_t>(length.px));
  StoreLe16(bytes, at + 4, static_cast<std::uint16_t>(length.percent));
  at += 6;
}

StyleLength GetLength(std::span<const std::uint8_t> bytes, std::size_t& at) noexcept {
  StyleLength length;
  length.em = static_cast<std::int16_t>(LoadLe16(bytes, at));
  length.px = static_cast<std::int16_t>(LoadLe16(bytes, at + 2));
  length.percent = static_cast<std::int16_t>(LoadLe16(bytes, at + 4));
  at += 6;
  return length;
}

// How many bytes the fields of a style record occupy, with no outer markers.
std::size_t FieldBytes(std::uint16_t has) noexcept {
  std::size_t bytes = 0;
  bytes += (has & kBlockAlign) != 0 ? 1U : 0U;
  bytes += (has & kBlockDirection) != 0 ? 1U : 0U;
  bytes += (has & kBlockSize) != 0 ? 2U : 0U;
  bytes += (has & kBlockLineHeight) != 0 ? 8U : 0U;
  bytes += (has & kBlockIndent) != 0 ? 6U : 0U;
  bytes += (has & kBlockMarginLeft) != 0 ? 6U : 0U;
  bytes += (has & kBlockMarginRight) != 0 ? 6U : 0U;
  bytes += (has & kBlockSpaceBefore) != 0 ? 6U : 0U;
  bytes += (has & kBlockSpaceAfter) != 0 ? 6U : 0U;
  bytes += (has & kBlockBreaking) != 0 ? 2U : 0U;
  bytes += (has & kBlockDepths) != 0 ? 2U : 0U;
  bytes += (has & kBlockMarker) != 0 ? kMarkerBytes : 0U;
  bytes += (has & kBlockTable) != 0 ? 10U : 0U;
  bytes += (has & kBlockWidth) != 0 ? 6U : 0U;
  bytes += (has & kBlockHeight) != 0 ? 6U : 0U;
  bytes += (has & kBlockTableStart) != 0 ? 5U : 0U;
  return bytes;
}

}  // namespace

const char* SegmentStatusName(SegmentStatus status) noexcept {
  switch (status) {
    case SegmentStatus::kOk:
      return "ok";
    case SegmentStatus::kEnd:
      return "end";
    case SegmentStatus::kMore:
      return "more";
    case SegmentStatus::kDamaged:
      return "damaged";
    case SegmentStatus::kStoreFailed:
      return "store failed";
    case SegmentStatus::kTooBig:
      return "too big";
    case SegmentStatus::kMisused:
      return "misused";
  }
  return "?";
}

const char* SegmentBlockKindName(std::uint8_t kind) noexcept {
  switch (kind) {
    case std::to_underlying(SegmentBlockKind::kParagraph):
      return "paragraph";
    case std::to_underlying(SegmentBlockKind::kHeading):
      return "heading";
    case std::to_underlying(SegmentBlockKind::kListItem):
      return "list-item";
    case std::to_underlying(SegmentBlockKind::kPicture):
      return "picture";
    case std::to_underlying(SegmentBlockKind::kRule):
      return "rule";
    case std::to_underlying(SegmentBlockKind::kTableCell):
      return "table-cell";
    default:
      return "?";
  }
}

std::size_t StoreBlockStyle(const BlockStyle& style, std::span<std::uint8_t, kBlockStyleMostBytes> out) noexcept {
  const auto has = static_cast<std::uint16_t>(style.has & kBlockFields);
  if (has == 0) {
    return 0;
  }
  const std::span<std::uint8_t> bytes = out;
  StoreLe16(bytes, 0, has);
  StoreLe16(bytes, 2, static_cast<std::uint16_t>(style.fromBook & has));
  std::size_t at = kMasks;
  if ((has & kBlockAlign) != 0) {
    bytes[at++] = style.align;
  }
  if ((has & kBlockDirection) != 0) {
    bytes[at++] = style.direction;
  }
  if ((has & kBlockSize) != 0) {
    StoreLe16(bytes, at, style.size);
    at += 2;
  }
  if ((has & kBlockLineHeight) != 0) {
    StoreLe16(bytes, at, style.lineMultiple);
    at += 2;
    PutLength(bytes, at, style.lineHeight);
  }
  if ((has & kBlockIndent) != 0) {
    PutLength(bytes, at, style.indent);
  }
  if ((has & kBlockMarginLeft) != 0) {
    PutLength(bytes, at, style.marginLeft);
  }
  if ((has & kBlockMarginRight) != 0) {
    PutLength(bytes, at, style.marginRight);
  }
  if ((has & kBlockSpaceBefore) != 0) {
    PutLength(bytes, at, style.spaceBefore);
  }
  if ((has & kBlockSpaceAfter) != 0) {
    PutLength(bytes, at, style.spaceAfter);
  }
  if ((has & kBlockBreaking) != 0) {
    StoreLe16(bytes, at, style.breaking);
    at += 2;
  }
  if ((has & kBlockDepths) != 0) {
    bytes[at++] = style.quoteDepth;
    bytes[at++] = style.listDepth;
  }
  if ((has & kBlockMarker) != 0) {
    const std::size_t outer = std::min<std::size_t>(style.outerMarkers, kMostOuterMarkers);
    bytes[at++] = static_cast<std::uint8_t>((std::size_t{style.marker} & kMarkerMask) | (outer << kOuterCountShift));
    StoreLe32(bytes, at, style.markerNumber);
    at += 4;
    for (std::size_t i = 0; i < outer; ++i) {
      const OuterMarker& marker = style.outer[i];
      bytes[at++] = marker.marker;
      StoreLe32(bytes, at, marker.number);
      at += 4;
      PutLength(bytes, at, marker.offset);
    }
  }
  if ((has & kBlockTable) != 0) {
    StoreLe16(bytes, at, style.table);
    StoreLe16(bytes, at + 2, style.row);
    StoreLe16(bytes, at + 4, style.column);
    bytes[at + 6] = style.rowSpan;
    bytes[at + 7] = style.columnSpan;
    bytes[at + 8] = style.tableBits;
    bytes[at + 9] = style.tableDepth;
    at += 10;
  }
  if ((has & kBlockWidth) != 0) {
    PutLength(bytes, at, style.width);
  }
  if ((has & kBlockHeight) != 0) {
    PutLength(bytes, at, style.height);
  }
  if ((has & kBlockTableStart) != 0) {
    StoreLe16(bytes, at, style.rowStart);
    StoreLe16(bytes, at + 2, style.tableStart);
    bytes[at + 4] = style.tableColumns;
    at += 5;
  }
  return at;
}

bool LoadBlockStyle(std::span<const std::uint8_t> in, BlockStyle& style) noexcept {
  style = BlockStyle{};
  if (in.empty()) {
    return true;
  }
  if (in.size() < kMasks) {
    return false;
  }
  const std::uint16_t has = LoadLe16(in, 0);
  const std::uint16_t fromBook = LoadLe16(in, 2);
  // Reject a record with no field, which the writer never writes; a field
  // marked as the book's that the record does not hold; and a length that
  // does not match the fields. Every bit of the mask names a field.
  static_assert(kBlockFields == 0xFFFFU);
  if (has == 0 || (fromBook | has) != has) {
    return false;
  }
  // The marker's field holds as many outer markers as its first byte counts.
  std::size_t outerBytes = 0;
  if ((has & kBlockMarker) != 0) {
    const std::size_t first = kMasks + FieldBytes(static_cast<std::uint16_t>(has & (kBlockMarker - 1U)));
    const std::size_t outer = first < in.size() ? std::size_t{in[first]} >> kOuterCountShift : 0U;
    if (outer > kMostOuterMarkers) {
      return false;
    }
    outerBytes = outer * kOuterMarkerBytes;
  }
  if (in.size() != kMasks + FieldBytes(has) + outerBytes) {
    return false;
  }
  style.has = has;
  style.fromBook = fromBook;
  std::size_t at = kMasks;
  if ((has & kBlockAlign) != 0) {
    style.align = in[at++];
    if (style.align > kMostAlignNumber) {
      return false;
    }
  }
  if ((has & kBlockDirection) != 0) {
    style.direction = in[at++];
    if (style.direction > kMostDirection) {
      return false;
    }
  }
  if ((has & kBlockSize) != 0) {
    style.size = LoadLe16(in, at);
    at += 2;
  }
  if ((has & kBlockLineHeight) != 0) {
    style.lineMultiple = LoadLe16(in, at);
    at += 2;
    style.lineHeight = GetLength(in, at);
  }
  if ((has & kBlockIndent) != 0) {
    style.indent = GetLength(in, at);
  }
  if ((has & kBlockMarginLeft) != 0) {
    style.marginLeft = GetLength(in, at);
  }
  if ((has & kBlockMarginRight) != 0) {
    style.marginRight = GetLength(in, at);
  }
  if ((has & kBlockSpaceBefore) != 0) {
    style.spaceBefore = GetLength(in, at);
  }
  if ((has & kBlockSpaceAfter) != 0) {
    style.spaceAfter = GetLength(in, at);
  }
  if ((has & kBlockBreaking) != 0) {
    style.breaking = LoadLe16(in, at);
    at += 2;
  }
  if ((has & kBlockDepths) != 0) {
    style.quoteDepth = in[at++];
    style.listDepth = in[at++];
  }
  if ((has & kBlockMarker) != 0) {
    style.marker = static_cast<std::uint8_t>(in[at] & kMarkerMask);
    style.outerMarkers = static_cast<std::uint8_t>(in[at] >> kOuterCountShift);
    ++at;
    style.markerNumber = LoadLe32(in, at);
    at += 4;
    for (std::size_t i = 0; i < style.outerMarkers; ++i) {
      OuterMarker& marker = style.outer[i];
      marker.marker = in[at++];
      marker.number = LoadLe32(in, at);
      at += 4;
      marker.offset = GetLength(in, at);
    }
  }
  if ((has & kBlockTable) != 0) {
    style.table = LoadLe16(in, at);
    style.row = LoadLe16(in, at + 2);
    style.column = LoadLe16(in, at + 4);
    style.rowSpan = in[at + 6];
    style.columnSpan = in[at + 7];
    style.tableBits = in[at + 8];
    style.tableDepth = in[at + 9];
    at += 10;
  }
  if ((has & kBlockWidth) != 0) {
    style.width = GetLength(in, at);
  }
  if ((has & kBlockHeight) != 0) {
    style.height = GetLength(in, at);
  }
  if ((has & kBlockTableStart) != 0) {
    style.rowStart = LoadLe16(in, at);
    style.tableStart = LoadLe16(in, at + 2);
    style.tableColumns = in[at + 4];
  }
  return true;
}

}  // namespace bn::epub
