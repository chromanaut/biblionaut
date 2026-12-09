#include "epub/book_files.h"

#include <algorithm>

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
  std::size_t whole = 0;
  status_ = ReadZipEntryName(entries_, entry, path, whole);
  length = status_ == ZipStatus::kOk ? std::min(whole, path.size()) : 0;
  if (status_ == ZipStatus::kOk && whole > path.size()) {
    status_ = ZipStatus::kUnsupported;
  }
  if (status_ == ZipStatus::kOk) {
    status_ = reader_.Open(entries_, entry);
  }
  return status_ == ZipStatus::kOk ? &reader_ : nullptr;
}

}  // namespace bn::epub
