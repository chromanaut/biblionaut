#include "epub/place_file.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

#include "core/endian.h"
#include "core/slot_file.h"

namespace bn::epub {

namespace {

constexpr std::size_t kAtTextRules = 6;
constexpr std::size_t kAtEpubBytes = 12;
constexpr std::size_t kAtEpubModified = 16;
constexpr std::size_t kAtEpubDirectory = 20;
constexpr std::size_t kAtChapter = 24;
constexpr std::size_t kAtBlock = 28;
constexpr std::size_t kAtInto = 32;
constexpr std::size_t kAtSource = 36;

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
  Put16<kAtTextRules>(out, place.textRules);
  Put32<kAtEpubBytes>(out, place.epubBytes);
  Put32<kAtEpubModified>(out, place.epubModified);
  Put32<kAtEpubDirectory>(out, place.epubDirectoryChecksum);
  Put32<kAtChapter>(out, place.chapter);
  Put32<kAtBlock>(out, place.block);
  Put32<kAtInto>(out, place.into);
  Put32<kAtSource>(out, place.source);
  core::SealSlot(kPlaceKind, sequence, out);
}

bool LoadPlaceSlot(std::span<const std::uint8_t, kPlaceSlotBytes> in, SavedPlace& place,
                   std::uint32_t& sequence) noexcept {
  if (!core::SlotIsWhole(kPlaceKind, in, sequence)) {
    return false;
  }
  place.textRules = Get16<kAtTextRules>(in);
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

namespace {

PlaceStatus PlaceStatusOf(core::SlotStatus status) noexcept {
  switch (status) {
    case core::SlotStatus::kOk:
      return PlaceStatus::kOk;
    case core::SlotStatus::kNone:
      return PlaceStatus::kNone;
    case core::SlotStatus::kStoreFailed:
      return PlaceStatus::kStoreFailed;
  }
  return PlaceStatus::kStoreFailed;
}

}  // namespace

std::expected<SavedPlace, PlaceStatus> PlaceFile::Read(std::string_view path) noexcept {
  const core::SlotStatus read = file_.Read(path, slot_);
  if (read != core::SlotStatus::kOk) {
    return std::unexpected(PlaceStatusOf(read));
  }
  SavedPlace place;
  std::uint32_t sequence = 0;
  // SlotFile returns only a whole slot, and a whole slot of a place file
  // loads.
  if (!LoadPlaceSlot(slot_, place, sequence)) {
    return std::unexpected(PlaceStatus::kNone);
  }
  return place;
}

PlaceStatus PlaceFile::Write(std::string_view path, const SavedPlace& place) noexcept {
  // SlotFile fills in the sequence number when it seals the slot.
  StorePlaceSlot(place, 0, slot_);
  return PlaceStatusOf(file_.Write(path, slot_));
}

}  // namespace bn::epub
