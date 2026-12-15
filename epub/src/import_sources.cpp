#include "epub/import_sources.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/byte_source.h"
#include "core/picture_size.h"
#include "epub/book_bundle.h"
#include "epub/bundle.h"
#include "epub/package.h"
#include "epub/segment.h"

namespace bn::epub {

std::uint16_t PackageChapters::ChapterNumber(std::string_view path, bool& linear) const noexcept {
  const std::size_t index = package_.SpineIndexOf(path);
  // Package::kNotInSpine is larger than any number a chapter can have.
  if (index >= kNoChapterNumber) {
    return kNoChapterNumber;
  }
  linear = package_.Spine()[index].linear;
  return static_cast<std::uint16_t>(index);
}

std::uint16_t PackagePictures::PictureNumber(std::string_view path) const noexcept {
  const Package::Picture picture = package_.PictureOf(path);
  return picture.index < kSegmentNoPicture ? static_cast<std::uint16_t>(picture.index) : kSegmentNoPicture;
}

core::ByteSource* PackagePictures::OpenPicture(std::uint16_t /*number*/, core::PictureKind& /*kind*/) noexcept {
  return nullptr;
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
