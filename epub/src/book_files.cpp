#include "epub/book_files.h"

namespace bn::epub {

void ZipBookFiles::BeginOpen(std::string_view path) noexcept {
  opening_ = Lookup{.path = path, .search = {}};
  status_ = ZipStatus::kMore;
}

bool ZipBookFiles::StepOpen(core::ByteSource*& source) noexcept {
  source = nullptr;
  if (auto* lookup = std::get_if<Lookup>(&opening_)) {
    ZipEntry entry;
    const ZipStatus found = archive_.FindStep(lookup->path, lookup->search, entry);
    if (found == ZipStatus::kMore) {
      return true;
    }
    if (found == ZipStatus::kOk) {
      opening_ = entry;
      return true;
    }
    status_ = found;
  } else if (const auto* entry = std::get_if<ZipEntry>(&opening_)) {
    status_ = reader_.Open(entries_, *entry);
    if (status_ == ZipStatus::kOk) {
      source = &reader_;
    }
  }
  opening_ = std::monostate{};
  return false;
}

core::ByteSource* ZipBookFiles::OpenAt(const ZipEntry& entry, std::span<char> path, std::size_t& length) noexcept {
  opening_ = std::monostate{};
  status_ = reader_.OpenWithName(entries_, entry, path, length);
  return status_ == ZipStatus::kOk ? &reader_ : nullptr;
}

}  // namespace bn::epub
