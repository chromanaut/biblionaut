#include "epub/import_sources.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

#include "core/byte_source.h"
#include "core/endian.h"
#include "core/picture_size.h"
#include "epub/book_bundle.h"
#include "epub/book_path.h"
#include "epub/bundle.h"
#include "epub/package.h"
#include "epub/segment.h"

namespace bn::epub {

namespace {

constexpr std::size_t kHashBytes = Package::kPathHashBytes;

// Returns the position in `hashes` of the first hash that equals the hash of
// `path`, or the number of hashes if none does.
std::size_t FirstOf(std::span<const std::uint8_t> hashes, std::string_view path) noexcept {
  const std::uint64_t hash = PathHash(path);
  const auto low = static_cast<std::uint32_t>(hash);
  const auto high = static_cast<std::uint16_t>(hash >> 32U);
  std::size_t index = 0;
  for (; !hashes.empty(); hashes = hashes.subspan(kHashBytes), ++index) {
    // Compares the high part first, because it needs only one load of two bytes
    // and nearly always differs.
    if (core::LoadLe16(hashes.subspan<4, 2>()) == high && core::LoadLe32(hashes.first<4>()) == low) {
      break;
    }
  }
  return index;
}

}  // namespace

std::size_t BookPaths::CopyTable(const Package& package, std::size_t at, std::span<std::uint8_t> out) noexcept {
  const std::span<const SpineItem> spine = package.Spine();
  const std::size_t hashes = (spine.size() + package.Pictures()) * kHashBytes;
  std::size_t written = 0;
  if (at < hashes) {
    written = std::min(hashes - at, (out.size() / kHashBytes) * kHashBytes);
    if (!package.CopyPathHashes(at / kHashBytes, out.first(written))) {
      return 0;
    }
    at += written;
  }
  if (at < hashes) {
    return written;
  }
  for (std::size_t chapter = (at - hashes) * 8; chapter < spine.size() && written < out.size(); chapter += 8) {
    unsigned aside = 0;
    const std::span<const SpineItem> eight = spine.subspan(chapter, std::min<std::size_t>(spine.size() - chapter, 8));
    for (std::size_t bit = 0; bit < eight.size(); ++bit) {
      aside |= eight[bit].linear ? 0U : 1U << bit;
    }
    out[written] = static_cast<std::uint8_t>(aside);
    ++written;
  }
  return written;
}

bool BookPaths::Use(std::size_t chapters, std::size_t pictures, std::span<const std::uint8_t> table) noexcept {
  Clear();
  if (table.size() != BundlePathsBytes(chapters, pictures)) {
    return false;
  }
  chapters_ = table.first(chapters * kHashBytes);
  pictures_ = table.subspan(chapters_.size(), pictures * kHashBytes);
  aside_ = table.subspan(chapters_.size() + pictures_.size());
  return true;
}

void BookPaths::Clear() noexcept {
  chapters_ = {};
  pictures_ = {};
  aside_ = {};
}

std::uint16_t BookPaths::ChapterNumber(std::string_view path, bool& linear) const noexcept {
  const std::size_t chapter = FirstOf(chapters_, path);
  if (chapter >= chapters_.size() / kHashBytes || chapter >= kNoChapterNumber) {
    return kNoChapterNumber;
  }
  linear = (aside_[chapter / 8] & (1U << (chapter % 8))) == 0;
  return static_cast<std::uint16_t>(chapter);
}

std::uint16_t BookPaths::PictureNumber(std::string_view path) const noexcept {
  const std::size_t picture = FirstOf(pictures_, path);
  return picture < pictures_.size() / kHashBytes && picture < kSegmentNoPicture ? static_cast<std::uint16_t>(picture)
                                                                                : kSegmentNoPicture;
}

core::ByteSource* BundlePictures::OpenPicture(std::uint16_t number, core::PictureKind& kind) noexcept {
  if (number >= bundle_.Book().pictures) {
    return nullptr;
  }
  const std::expected<BundleFile, BundleStatus> read = bundle_.ReadPicture(number);
  if (!read || (read->flags & kBundleFilePresent) == 0) {
    return nullptr;
  }
  const BundleFile& file = *read;
  switch (static_cast<MediaType>(file.kind)) {
    case MediaType::kJpeg:
      kind = core::PictureKind::kJpeg;
      break;
    case MediaType::kPng:
      kind = core::PictureKind::kPng;
      break;
    case MediaType::kGif:
      kind = core::PictureKind::kGif;
      break;
    case MediaType::kSvg:
      kind = core::PictureKind::kSvg;
      break;
    default:
      return nullptr;
  }
  std::size_t length = 0;
  return files_.OpenAt(file.entry, path_, length);
}

}  // namespace bn::epub
