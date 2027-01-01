#include "fonts/font_sources.h"

#include <algorithm>

#include "core/block_file.h"
#include "core/checksum.h"
#include "core/endian.h"

namespace bn::fonts {
namespace {
using Pack = draw::BuiltinFace;

bool TrueType(std::span<const std::uint8_t> bytes) {
  return bytes.size() >= 12 && bytes[0] == 0 && bytes[1] == 1 && bytes[2] == 0 && bytes[3] == 0;
}

// Fills `bytes` from offset `at` of the file, or from the ZIP entry, whose
// reader can return less than one call requests.
bool Read(core::BlockFile& file, epub::ZipEntryReader* reader, std::uint32_t at, std::span<std::uint8_t> bytes) {
  if (!reader) {
    return file.ReadAt(at, bytes);
  }
  while (!bytes.empty()) {
    const auto n = reader->Read(bytes);
    if (n <= 0) {
      return false;
    }
    bytes = bytes.subspan(static_cast<std::size_t>(n));
  }
  return true;
}
}  // namespace

FontSources::View::View(const File& file) noexcept
    : partition_(file.partition), bytes_(partition_ ? partition_->Map(file.at, file.size) : file.ram) {}

FontSources::View::~View() {
  if (partition_ && !bytes_.empty()) {
    partition_->Unmap(bytes_);
  }
}

FontSources::File FontSources::Script(core::ByteMap& partition, std::size_t at, std::size_t end,
                                      std::uint32_t& checksum) noexcept {
  const auto slot = partition.Map(at, end - at);
  if (slot.empty()) {
    return {};
  }
  File file{};
  const auto size = core::LoadLe32(slot, 4);
  if (core::LoadLe32(slot, 0) == Pack::kScriptMagic && size <= slot.size() - Pack::kScriptHeader) {
    const auto bytes = slot.subspan(Pack::kScriptHeader, size);
    if (TrueType(bytes) && core::Crc32(bytes) == core::LoadLe32(slot, 8)) {
      file = {.ram = {}, .partition = &partition, .at = at + Pack::kScriptHeader, .size = size};
      checksum = core::Crc32(slot.first(Pack::kScriptHeader), checksum);
    }
  }
  partition.Unmap(slot);
  return file;
}

bool FontSources::UseFlash(core::ByteMap& partition, Flash& flash) noexcept {
  const bool safe = Pack::CanStoreSources(partition);
  partition_ = safe ? &partition : nullptr;
  flash_ = safe ? &flash : nullptr;
  return safe;
}

void FontSources::Reset() noexcept {
  used_ = front_ = 0;
  back_ = Pack::kSourceBytes;
}

FontSources::Transfer::Transfer(FontSources& owner, core::BlockFile& file, epub::ZipEntryReader& zip,
                                const epub::ZipEntry* entry, std::span<std::uint8_t> scratch) noexcept
    : owner_(owner), file_(file), zip_(zip), scratch_(scratch) {
  const auto size = entry ? entry->size : file.Size();
  if (size < 12 || size > 16 * Pack::kMiB) {
    return;
  }
  if (entry) {
    entry_ = *entry;
  }
  if (size <= owner.ram_.size() - owner.used_) {
    source_ = {.ram = owner.ram_.subspan(owner.used_, size), .size = size};
    return;
  }
  // The book's fonts fill the space from the front, and the card's from the
  // back. The card's fonts then stay in the same place when the viewer opens
  // another book, and need no new write. Each file begins at a page boundary,
  // so that the device can map it.
  constexpr auto kPage = Pack::kPageBytes;
  space_ = (size + kPage - 1) / kPage * kPage;
  if (!owner.flash_ || space_ > owner.back_ - owner.front_ || scratch.size() < kSector) {
    return;
  }
  source_ = {.ram = {},
             .partition = owner.partition_,
             .at = Pack::kSourcesAt + (entry ? owner.front_ : owner.back_ - space_),
             .size = size};
  view_.emplace(source_);
  if (view_->Bytes().empty()) {
    source_ = {};
  }
}

bool FontSources::Transfer::Step() noexcept {
  if (complete_ || source_.size == 0 || (at_ == 0 && entry_ && zip_.Open(file_, *entry_) != epub::ZipStatus::kOk)) {
    return false;
  }
  const auto size = std::min(kSector, source_.size - at_);
  const auto bytes = view_ ? scratch_.first(size) : owner_.ram_.subspan(owner_.used_ + at_, size);
  if (!Read(file_, entry_ ? &zip_ : nullptr, static_cast<std::uint32_t>(at_), bytes) ||
      (at_ == 0 && !TrueType(bytes))) {
    return false;
  }

  // Compare every byte each time, because a power loss can leave a partial file
  // in flash. The first pass only checks the source and compares it, so an
  // invalid source does not change the flash.
  if (view_) {
    const auto old = view_->Bytes().subspan(at_, size);
    if (!std::ranges::equal(old, bytes)) {
      match_ = false;
      if (repair_) {
        const bool erase = !std::ranges::all_of(old, [](auto b) { return b == 0xff; });
        if (!owner_.flash_->Replace(source_.at - Pack::kSourcesAt + at_, bytes, erase) ||
            !std::ranges::equal(old, bytes)) {
          return false;
        }
      }
    }
  }
  at_ += size;
  if (at_ < source_.size) {
    return true;
  }
  if (entry_ && !zip_.Finished()) {
    return false;
  }
  if (!match_ && !repair_) {
    at_ = 0;
    repair_ = true;
    return true;
  }
  if (!view_) {
    owner_.used_ += source_.size;
  } else if (entry_) {
    owner_.front_ += space_;
  } else {
    owner_.back_ -= space_;
  }
  complete_ = true;
  return false;
}
}  // namespace bn::fonts
