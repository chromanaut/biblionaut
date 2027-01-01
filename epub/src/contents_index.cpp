#include "epub/contents_index.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

#include "core/endian.h"
#include "epub/book_bundle.h"
#include "epub/bundle.h"

namespace bn::epub {

namespace {

// The size of an entry's start: its depth (1 byte), the length of its id (1),
// its document (2), and the length of its label (2). The id and the label
// follow.
constexpr std::size_t kEntryHead = 6;

}  // namespace

void ContentsIndex::Begin(Bundle& bundle, std::size_t document) noexcept {
  Forget();
  if (!bundle.IsOpen()) {
    status_ = BundleStatus::kMisused;
    return;
  }
  bundle_ = &bundle;
  document_ = document;
  apart_ = Apart(bundle.Book().contents);
  reading_ = true;
}

void ContentsIndex::Forget() noexcept {
  bundle_ = nullptr;
  document_ = 0;
  count_ = 0;
  apart_ = 1;
  nearest_ = 0;
  nearestDocument_ = kBundleNoChapter;
  next_ = 0;
  nextAt_ = 0;
  hasLast_ = false;
  status_ = BundleStatus::kOk;
  reading_ = false;
}

bool ContentsIndex::Step() noexcept {
  for (std::size_t read = 0; reading_ && read < kEntriesPerStep; ++read) {
    // `apart_` comes from the same count, so every position fits in
    // `positions_`.
    if (count_ == bundle_->Book().contents) {
      Finish(BundleStatus::kOk);
      break;
    }
    const std::expected<ContentsEntry, BundleStatus> entry = ReadAt(nextAt_);
    if (!entry) {
      Finish(entry.error());
      break;
    }
    if (count_ % apart_ == 0) {
      positions_[count_ / apart_] = nextAt_;
    }
    // Keep the first entry of `document_`. Until Step() finds one, keep the
    // last entry of the closest earlier document.
    const std::uint16_t document = entry->document;
    if (document <= document_ && document != kBundleNoChapter && nearestDocument_ != document_ &&
        (nearestDocument_ == kBundleNoChapter || document >= nearestDocument_)) {
      nearest_ = count_;
      nearestDocument_ = document;
    }
    nextAt_ = entry->labelAt + entry->labelBytes;
    ++count_;
  }
  return reading_;
}

void ContentsIndex::Finish(BundleStatus status) noexcept {
  status_ = status;
  reading_ = false;
  next_ = count_;
}

std::expected<ContentsEntry, BundleStatus> ContentsIndex::Read(std::size_t index) noexcept {
  if (index >= Count()) {
    return std::unexpected(BundleStatus::kMisused);
  }
  if (hasLast_ && next_ == index + 1) {
    return last_;
  }
  // Start from the last position at or before the entry, unless entry `next_`
  // is between that position and the entry.
  const std::size_t kept = index / apart_;
  if (next_ > index || next_ < kept * apart_) {
    next_ = kept * apart_;
    nextAt_ = positions_[kept];
    hasLast_ = false;
  }
  for (;;) {
    const std::expected<ContentsEntry, BundleStatus> entry = ReadAt(nextAt_);
    if (!entry) {
      return entry;
    }
    nextAt_ = entry->labelAt + entry->labelBytes;
    last_ = *entry;
    hasLast_ = true;
    if (next_++ == index) {
      return entry;
    }
  }
}

std::expected<std::string_view, BundleStatus> ContentsIndex::ReadLabel(const ContentsEntry& entry,
                                                                       std::span<char> room) noexcept {
  return ReadText(entry.labelAt, entry.labelBytes, room);
}

std::expected<std::string_view, BundleStatus> ContentsIndex::ReadId(const ContentsEntry& entry,
                                                                    std::span<char> room) noexcept {
  return ReadText(entry.idAt, entry.idBytes, room);
}

std::expected<ContentsEntry, BundleStatus> ContentsIndex::ReadAt(std::uint32_t at) noexcept {
  if (bundle_ == nullptr || !bundle_->IsOpen()) {
    return std::unexpected(BundleStatus::kMisused);
  }
  const std::uint64_t bytes = bundle_->Table(BundleTable::kContents).bytes;
  if (std::uint64_t{at} + kEntryHead > bytes) {
    return std::unexpected(BundleStatus::kDamaged);
  }
  std::array<std::uint8_t, kEntryHead> head{};
  if (const BundleStatus status = bundle_->ReadTable(BundleTable::kContents, at, head); status != BundleStatus::kOk) {
    return std::unexpected(status);
  }
  ContentsEntry entry;
  entry.depth = head[0];
  entry.idBytes = head[1];
  entry.document = core::LoadLe16(std::span(head).subspan<2, 2>());
  entry.labelBytes = core::LoadLe16(std::span(head).subspan<4, 2>());
  if (std::uint64_t{at} + kEntryHead + entry.idBytes + entry.labelBytes > bytes) {
    return std::unexpected(BundleStatus::kDamaged);
  }
  entry.idAt = static_cast<std::uint32_t>(at + kEntryHead);
  entry.labelAt = entry.idAt + entry.idBytes;
  return entry;
}

std::expected<std::string_view, BundleStatus> ContentsIndex::ReadText(std::uint32_t at, std::size_t bytes,
                                                                      std::span<char> room) noexcept {
  if (bundle_ == nullptr || !bundle_->IsOpen()) {
    return std::unexpected(BundleStatus::kMisused);
  }
  const std::size_t read = std::min(bytes, room.size());
  const std::span<std::uint8_t> into(reinterpret_cast<std::uint8_t*>(room.data()), read);
  if (const BundleStatus status = bundle_->ReadTable(BundleTable::kContents, at, into); status != BundleStatus::kOk) {
    return std::unexpected(status);
  }
  return std::string_view(room.data(), read);
}

}  // namespace bn::epub
