#include "epub/import_sources.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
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

// Which of `hashes` is the first that is the hash of `path`: how many there
// are if none is.
std::size_t FirstOf(std::span<const std::uint8_t> hashes, std::string_view path) noexcept {
  const std::uint64_t hash = PathHash(path);
  const auto low = static_cast<std::uint32_t>(hash);
  const auto high = static_cast<std::uint16_t>(hash >> 32U);
  std::size_t index = 0;
  for (; !hashes.empty(); hashes = hashes.subspan(kHashBytes), ++index) {
    // The high half first: two bytes to load, which nearly always differ.
    if (core::LoadLe16(hashes.subspan<4, 2>()) == high && core::LoadLe32(hashes.first<4>()) == low) {
      break;
    }
  }
  return index;
}

}  // namespace

std::size_t BookPaths::BytesFor(const Package& package) noexcept {
  const std::size_t chapters = package.Spine().size();
  return chapters == 0 ? 0 : ((chapters + package.Pictures()) * kHashBytes) + ((chapters + 7) / 8);
}

bool BookPaths::Take(const Package& package, std::span<std::uint8_t> memory) noexcept {
  Clear();
  const std::size_t bytes = BytesFor(package);
  if (bytes == 0 || memory.size() < bytes) {
    return false;
  }
  const std::span<const SpineItem> spine = package.Spine();
  const std::span<std::uint8_t> chapters = memory.first(spine.size() * kHashBytes);
  const std::span<std::uint8_t> pictures =
      memory.subspan(chapters.size(), std::size_t{package.Pictures()} * kHashBytes);
  const std::span<std::uint8_t> aside = memory.subspan(chapters.size() + pictures.size(), (spine.size() + 7) / 8);
  if (!package.CopyPathHashes(chapters, pictures)) {
    return false;
  }
  std::fill(aside.begin(), aside.end(), std::uint8_t{0});
  for (std::size_t chapter = 0; chapter < spine.size(); ++chapter) {
    if (!spine[chapter].linear) {
      aside[chapter / 8] = static_cast<std::uint8_t>(aside[chapter / 8] | (1U << (chapter % 8)));
    }
  }
  chapters_ = chapters;
  pictures_ = pictures;
  aside_ = aside;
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
  BundleFile file;
  if (number >= bundle_.Book().pictures || bundle_.ReadPicture(number, file) != BundleStatus::kOk ||
      (file.flags & kBundleFilePresent) == 0) {
    return nullptr;
  }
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
