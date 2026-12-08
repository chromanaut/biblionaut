#include "epub/place_file.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/checksum.h"
#include "core/endian.h"

namespace bn::epub {

namespace {

constexpr std::array<std::uint8_t, 4> kMagic = {'B', 'N', 'P', 'L'};
constexpr std::size_t kAtFormat = 4;
constexpr std::size_t kAtTextRules = 6;
constexpr std::size_t kAtSequence = 8;
constexpr std::size_t kAtEpubBytes = 12;
constexpr std::size_t kAtEpubModified = 16;
constexpr std::size_t kAtEpubDirectory = 20;
constexpr std::size_t kAtChapter = 24;
constexpr std::size_t kAtBlock = 28;
constexpr std::size_t kAtInto = 32;
constexpr std::size_t kAtSource = 36;
constexpr std::size_t kAtChecksum = kPlaceSlotBytes - 4;

template <std::size_t At>
void Put16(std::span<std::uint8_t, kPlaceSlotBytes> out, std::uint16_t value) noexcept {
  core::StoreLe16(out.subspan<At, 2>(), value);
}
template <std::size_t At>
void Put32(std::span<std::uint8_t, kPlaceSlotBytes> out, std::uint32_t value) noexcept {
  core::StoreLe32(out.subspan<At, 4>(), value);
}
template <std::size_t At>
std::uint16_t Get16(std::span<const std::uint8_t, kPlaceSlotBytes> in) noexcept {
  return core::LoadLe16(in.subspan<At, 2>());
}
template <std::size_t At>
std::uint32_t Get32(std::span<const std::uint8_t, kPlaceSlotBytes> in) noexcept {
  return core::LoadLe32(in.subspan<At, 4>());
}

}  // namespace

const char* PlaceStatusName(PlaceStatus status) noexcept {
  switch (status) {
    case PlaceStatus::kOk:
      return "ok";
    case PlaceStatus::kNone:
      return "none";
    case PlaceStatus::kStoreFailed:
      return "store failed";
  }
  return "?";
}

void PlaceTheBook(const BundleBook& book, SavedPlace& place) noexcept {
  place.epubBytes = book.epubBytes;
  place.epubModified = book.epubModified;
  place.epubDirectoryChecksum = book.epubDirectoryChecksum;
  place.textRules = book.textRules;
}

bool PlaceIsOf(const SavedPlace& place, const BundleBook& book) noexcept {
  return place.epubBytes == book.epubBytes && place.epubDirectoryChecksum == book.epubDirectoryChecksum;
}

void StorePlaceSlot(const SavedPlace& place, std::uint32_t sequence,
                    std::span<std::uint8_t, kPlaceSlotBytes> out) noexcept {
  std::fill(out.begin(), out.end(), std::uint8_t{0});
  std::copy(kMagic.begin(), kMagic.end(), out.begin());
  Put16<kAtFormat>(out, kPlaceFormat);
  Put16<kAtTextRules>(out, place.textRules);
  Put32<kAtSequence>(out, sequence);
  Put32<kAtEpubBytes>(out, place.epubBytes);
  Put32<kAtEpubModified>(out, place.epubModified);
  Put32<kAtEpubDirectory>(out, place.epubDirectoryChecksum);
  Put32<kAtChapter>(out, place.chapter);
  Put32<kAtBlock>(out, place.block);
  Put32<kAtInto>(out, place.into);
  Put32<kAtSource>(out, place.source);
  Put32<kAtChecksum>(out, core::Crc32(out.first<kAtChecksum>()));
}

bool LoadPlaceSlot(std::span<const std::uint8_t, kPlaceSlotBytes> in, SavedPlace& place,
                   std::uint32_t& sequence) noexcept {
  if (!std::equal(kMagic.begin(), kMagic.end(), in.begin()) || Get16<kAtFormat>(in) != kPlaceFormat ||
      Get32<kAtChecksum>(in) != core::Crc32(in.first<kAtChecksum>())) {
    return false;
  }
  place.textRules = Get16<kAtTextRules>(in);
  sequence = Get32<kAtSequence>(in);
  place.epubBytes = Get32<kAtEpubBytes>(in);
  place.epubModified = Get32<kAtEpubModified>(in);
  place.epubDirectoryChecksum = Get32<kAtEpubDirectory>(in);
  place.chapter = Get32<kAtChapter>(in);
  place.block = Get32<kAtBlock>(in);
  place.into = Get32<kAtInto>(in);
  place.source = Get32<kAtSource>(in);
  return true;
}

PlaceInChapter PlaceUnderItsRules(const SavedPlace& place, std::uint32_t blocks) noexcept {
  if (blocks == 0) {
    return {};
  }
  if (place.block >= blocks) {
    return {.block = blocks - 1, .into = place.into};
  }
  return {.block = place.block, .into = place.into};
}

PlaceInChapter PlaceFromSource(const SavedPlace& place, const SegmentPlace& found, std::uint32_t blocks) noexcept {
  if (!found.found || blocks == 0 || found.block >= blocks) {
    return {};
  }
  if (found.source == place.source) {
    return {.block = found.block, .into = place.into};
  }
  if (found.source < place.source) {
    // No block begins at that position now: use the first block that
    // begins after it.
    return {.block = found.block + 1, .into = 0};
  }
  // The chapter's first block begins after that position.
  return {};
}

PlaceStatus PlaceFile::Failed(core::StorageStatus status) noexcept {
  storeStatus_ = status == core::StorageStatus::kOk ? core::StorageStatus::kFailed : status;
  file_.Close();
  return PlaceStatus::kStoreFailed;
}

std::expected<PlaceFile::NewerSlot, PlaceStatus> PlaceFile::ReadSlots() noexcept {
  bool any = false;
  NewerSlot newer;
  for (std::size_t at = 0; at < 2; ++at) {
    // A slot the file is too short to hold whole was never written whole.
    if (file_.Size() < (at + 1) * kPlaceSlotBytes) {
      break;
    }
    if (!file_.ReadAt(static_cast<std::uint32_t>(at * kPlaceSlotBytes), slot_)) {
      return std::unexpected(Failed(file_.LastStatus()));
    }
    SavedPlace read;
    std::uint32_t number = 0;
    // Keep the slot with the later number. Numbers wrap around from the
    // largest value to 0, so that they never run out.
    if (LoadPlaceSlot(slot_, read, number) && (!any || static_cast<std::int32_t>(number - newer.sequence) > 0)) {
      any = true;
      newer = {.slot = at, .place = read, .sequence = number};
    }
  }
  if (!any) {
    return std::unexpected(PlaceStatus::kNone);
  }
  return newer;
}

std::expected<SavedPlace, PlaceStatus> PlaceFile::Read(std::string_view path) noexcept {
  storeStatus_ = core::StorageStatus::kOk;
  const core::StorageStatus opened = file_.Open(storage_, path, core::OpenMode::kRead);
  if (opened == core::StorageStatus::kNotFound) {
    return std::unexpected(PlaceStatus::kNone);
  }
  if (opened != core::StorageStatus::kOk) {
    return std::unexpected(Failed(opened));
  }
  const std::expected<NewerSlot, PlaceStatus> newer = ReadSlots();
  file_.Close();
  return newer.transform([](const NewerSlot& slot) { return slot.place; });
}

PlaceStatus PlaceFile::Write(std::string_view path, const SavedPlace& place) noexcept {
  storeStatus_ = core::StorageStatus::kOk;
  core::StorageStatus opened = file_.Open(storage_, path, core::OpenMode::kUpdate);
  if (opened == core::StorageStatus::kNotFound) {
    opened = file_.Open(storage_, path, core::OpenMode::kCreate);
  }
  if (opened != core::StorageStatus::kOk) {
    return Failed(opened);
  }
  // Write over the slot that is not the newer whole one, or over the first
  // slot where neither is whole.
  const std::expected<NewerSlot, PlaceStatus> newer = ReadSlots();
  if (!newer && newer.error() == PlaceStatus::kStoreFailed) {
    return newer.error();
  }
  // PlaceFile writes the second slot only after the first is whole, so the
  // file is long enough for the second slot to begin at its offset.
  const std::size_t slot = newer ? 1 - newer->slot : 0;
  StorePlaceSlot(place, newer ? newer->sequence + 1 : 1, slot_);
  if (!file_.Seek(static_cast<std::uint32_t>(slot * kPlaceSlotBytes)) || !file_.Write(slot_) || !file_.Sync()) {
    return Failed(file_.LastStatus());
  }
  file_.Close();
  return PlaceStatus::kOk;
}

}  // namespace bn::epub
