#include "epub/book_files.h"

#include <algorithm>
#include <expected>

namespace bn::epub {

void ZipBookFiles::BeginOpen(std::string_view path) noexcept {
  path_ = path;
  search_ = {};
  opening_ = true;
  status_ = ZipStatus::kMore;
}

bool ZipBookFiles::StepOpen(core::ByteSource*& source) noexcept {
  source = nullptr;
  if (!opening_) {
    return false;
  }
  ZipEntry entry;
  status_ = archive_.FindStep(path_, search_, entry);
  if (status_ == ZipStatus::kMore) {
    return true;
  }
  opening_ = false;
  path_ = {};
  if (status_ == ZipStatus::kOk) {
    status_ = reader_.Open(entries_, entry);
  }
  source = status_ == ZipStatus::kOk ? &reader_ : nullptr;
  return false;
}

core::ByteSource* ZipBookFiles::OpenAt(const ZipEntry& entry, std::span<char> path, std::size_t& length) noexcept {
  const std::expected<std::size_t, ZipStatus> whole = ReadZipEntryName(entries_, entry, path);
  status_ = whole ? ZipStatus::kOk : whole.error();
  length = whole ? std::min(*whole, path.size()) : 0;
  if (whole && *whole > path.size()) {
    status_ = ZipStatus::kUnsupported;
  }
  if (status_ == ZipStatus::kOk) {
    status_ = reader_.Open(entries_, entry);
  }
  return status_ == ZipStatus::kOk ? &reader_ : nullptr;
}

}  // namespace bn::epub
