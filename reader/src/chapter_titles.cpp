#include "reader/chapter_titles.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <string_view>

#include "core/endian.h"
#include "epub/book_bundle.h"
#include "epub/segment.h"

namespace bn::reader {

namespace {

// An entry's start in the contents: its depth, its id's length, its
// document, and its label's length (epub/book_bundle.h).
constexpr std::size_t kEntryHead = 6;

// Whether `one` is at `other` or before it.
bool AtOrBefore(const layout::ChapterPlace& one, const layout::ChapterPlace& other) noexcept {
  return one.block < other.block || (one.block == other.block && one.into <= other.into);
}

}  // namespace

// The segment reader that places the entries, and its page.
struct ChapterTitles::Placer {
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> page{};
  epub::SegmentReader reader{page};
  bool opened = false;
};

ChapterTitles::ChapterTitles() noexcept = default;
ChapterTitles::~ChapterTitles() = default;

void ChapterTitles::Begin(epub::Bundle& bundle, core::BlockFile& file, std::size_t chapter,
                          const epub::BundleChapter& record) noexcept {
  Forget();
  bundle_ = &bundle;
  file_ = &file;
  chapter_ = chapter;
  record_ = record;
  state_ = State::kReading;
}

void ChapterTitles::Forget() noexcept {
  placer_.reset();
  state_ = State::kNone;
  entry_ = 0;
  at_ = 0;
  count_ = 0;
  hasBefore_ = false;
  beforeDocument_ = 0;
  placing_ = 0;
  labelOf_ = kNoLabel;
  labelBytes_ = 0;
}

bool ChapterTitles::Step() noexcept {
  switch (state_) {
    case State::kReading:
      ReadStep();
      break;
    case State::kPlacing:
      PlaceStep();
      break;
    case State::kNone:
    case State::kFound:
      break;
  }
  return state_ == State::kReading || state_ == State::kPlacing;
}

void ChapterTitles::ReadStep() noexcept {
  if (bundle_ == nullptr || !bundle_->IsOpen()) {
    Forget();
    return;
  }
  const std::size_t entries = bundle_->Book().contents;
  for (std::size_t read = 0; read < kEntriesPerStep; ++read) {
    if (entry_ >= entries) {
      placing_ = 0;
      state_ = State::kPlacing;
      NextPlace();
      return;
    }
    std::array<std::uint8_t, kEntryHead> head{};
    if (bundle_->ReadTable(epub::BundleTable::kContents, at_, head) != epub::BundleStatus::kOk) {
      // The entries read so far are all there are.
      entry_ = entries;
      continue;
    }
    const std::uint8_t idBytes = head[1];
    const std::uint16_t document = core::LoadLe16(std::span(head).subspan<2, 2>());
    const std::uint16_t labelBytes = core::LoadLe16(std::span(head).subspan<4, 2>());
    const Entry entry{.labelAt = static_cast<std::uint32_t>(at_ + kEntryHead + idBytes),
                      .labelBytes = labelBytes,
                      .idBytes = idBytes,
                      .place = {}};
    if (document == chapter_) {
      if (count_ < kMostEntries) {
        entries_[count_++] = entry;
      }
    } else if (document < chapter_ && (!hasBefore_ || document >= beforeDocument_)) {
      hasBefore_ = true;
      before_ = entry;
      beforeDocument_ = document;
    }
    at_ = entry.labelAt + labelBytes;
    ++entry_;
  }
}

void ChapterTitles::NextPlace() noexcept {
  for (; placing_ < count_; ++placing_) {
    const Entry& entry = entries_[placing_];
    if (entry.idBytes == 0) {
      continue;
    }
    if (placer_ == nullptr) {
      // The first entry with an id: the reader opens the chapter's segment
      // first, and PlaceStep() comes back here once it has.
      placer_.reset(new (std::nothrow) Placer);
      if (placer_ == nullptr || placer_->reader.BeginOpen(*file_, record_) != epub::SegmentStatus::kOk) {
        // Every entry stays at the chapter's start.
        break;
      }
      return;
    }
    const std::span<std::uint8_t> id(reinterpret_cast<std::uint8_t*>(id_.data()), entry.idBytes);
    if (bundle_->ReadTable(epub::BundleTable::kContents, entry.labelAt - entry.idBytes, id) ==
            epub::BundleStatus::kOk &&
        placer_->reader.BeginFindAnchor({id_.data(), entry.idBytes}) == epub::SegmentStatus::kOk) {
      return;
    }
  }
  Finish();
}

void ChapterTitles::PlaceStep() noexcept {
  if (bundle_ == nullptr || !bundle_->IsOpen() || placer_ == nullptr) {
    Forget();
    return;
  }
  if (placer_->reader.Step()) {
    return;
  }
  if (!placer_->opened) {
    // The segment's directory is read: the searches can begin.
    if (placer_->reader.Status() != epub::SegmentStatus::kOk) {
      Finish();
      return;
    }
    placer_->opened = true;
    NextPlace();
    return;
  }
  const epub::SegmentPlace& found = placer_->reader.Place();
  if (placer_->reader.Status() == epub::SegmentStatus::kOk && found.found) {
    entries_[placing_].place = {.block = found.block, .into = found.into};
  }
  ++placing_;
  NextPlace();
}

void ChapterTitles::Finish() noexcept {
  placer_.reset();
  state_ = State::kFound;
}

std::string_view ChapterTitles::TitleAt(layout::ChapterPlace place) noexcept {
  if (state_ != State::kFound) {
    return {};
  }
  std::size_t index = hasBefore_ ? kMostEntries : kNoLabel;
  bool placed = false;
  layout::ChapterPlace latest;
  for (std::size_t at = 0; at < count_; ++at) {
    const layout::ChapterPlace& entry = entries_[at].place;
    if (AtOrBefore(entry, place) && (!placed || AtOrBefore(latest, entry))) {
      placed = true;
      latest = entry;
      index = at;
    }
  }
  return Label(index);
}

std::string_view ChapterTitles::Label(std::size_t index) noexcept {
  if (index == labelOf_) {
    return {label_.data(), labelBytes_};
  }
  labelOf_ = index;
  labelBytes_ = 0;
  if (index == kNoLabel || bundle_ == nullptr || !bundle_->IsOpen()) {
    return {};
  }
  const Entry& entry = index == kMostEntries ? before_ : entries_[index];
  std::size_t bytes = std::min<std::size_t>(entry.labelBytes, kMostTitleBytes);
  const std::span<std::uint8_t> room(reinterpret_cast<std::uint8_t*>(label_.data()), bytes);
  if (bundle_->ReadTable(epub::BundleTable::kContents, entry.labelAt, room) != epub::BundleStatus::kOk) {
    labelOf_ = kNoLabel;
    return {};
  }
  // A label cut short ends at the last whole character.
  if (bytes < entry.labelBytes) {
    while (bytes > 0 && (static_cast<std::uint8_t>(label_[bytes]) & 0xC0U) == 0x80U) {
      --bytes;
    }
  }
  labelBytes_ = bytes;
  return {label_.data(), labelBytes_};
}

}  // namespace bn::reader
