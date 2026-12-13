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

// Whether an entry at `one`, `oneIndex` in the contents' order, comes before
// one at `other`, `otherIndex`: by place, and among entries at the same
// place, in the contents' order.
bool Earlier(const layout::ChapterPlace& one, std::uint16_t oneIndex, const layout::ChapterPlace& other,
             std::uint16_t otherIndex) noexcept {
  return one == other ? oneIndex < otherIndex : AtOrBefore(one, other);
}

// How many bytes the UTF-8 character that begins with `first` has.
std::size_t CharacterBytes(std::uint8_t first) noexcept {
  if (first >= 0xF0U) {
    return 4;
  }
  if (first >= 0xE0U) {
    return 3;
  }
  if (first >= 0xC0U) {
    return 2;
  }
  return 1;
}

}  // namespace

// The segment reader that places the entries, and its page.
struct ChapterTitles::Placer {
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> page{};
  epub::SegmentReader reader{page};
};

ChapterTitles::ChapterTitles() noexcept = default;
ChapterTitles::~ChapterTitles() = default;

void ChapterTitles::Begin(epub::Bundle& bundle, core::BlockFile& file, std::size_t chapter,
                          const epub::BundleChapter& record, layout::ChapterPlace place) noexcept {
  Forget();
  bundle_ = &bundle;
  file_ = &file;
  chapter_ = chapter;
  record_ = record;
  target_ = place;
  state_ = State::kReading;
}

void ChapterTitles::Forget() noexcept {
  placer_.reset();
  state_ = State::kNone;
  entry_ = 0;
  at_ = 0;
  hasPrevious_ = false;
  previousDocument_ = 0;
  cannotPlace_ = false;
  atOrBeforeCount_ = 0;
  afterCount_ = 0;
  leftOutBefore_ = false;
  leftOutAfter_ = false;
  firstLeftOut_ = {};
  labelOf_ = nullptr;
  labelBytes_ = 0;
}

bool ChapterTitles::Step() noexcept {
  switch (state_) {
    case State::kReading:
      ReadStep();
      break;
    case State::kOpening:
      OpenStep();
      break;
    case State::kPlacing:
      PlaceStep();
      break;
    case State::kNone:
    case State::kFound:
      break;
  }
  return state_ == State::kReading || state_ == State::kOpening || state_ == State::kPlacing;
}

void ChapterTitles::ReadStep() noexcept {
  if (bundle_ == nullptr || !bundle_->IsOpen()) {
    Forget();
    return;
  }
  const std::size_t entries = bundle_->Book().contents;
  for (std::size_t read = 0; read < kEntriesPerStep; ++read) {
    if (entry_ >= entries) {
      Finish();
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
    // A bundle holds at most 65,535 entries, so the index fits.
    const Entry entry{.labelAt = static_cast<std::uint32_t>(at_ + kEntryHead + idBytes),
                      .labelBytes = labelBytes,
                      .index = static_cast<std::uint16_t>(entry_),
                      .idBytes = idBytes,
                      .place = {}};
    at_ = entry.labelAt + labelBytes;
    ++entry_;
    if (document == chapter_) {
      pending_ = entry;
      if (idBytes == 0 || cannotPlace_) {
        Keep(entry);
        continue;
      }
      if (placer_ == nullptr) {
        // The first entry with an id: the reader opens the chapter's segment
        // first, and OpenStep() then searches for the id.
        placer_.reset(new (std::nothrow) Placer);
        if (placer_ != nullptr && placer_->reader.BeginOpen(*file_, record_) == epub::SegmentStatus::kOk) {
          state_ = State::kOpening;
          return;
        }
        // This entry and every entry after it stay at the chapter's start.
        placer_.reset();
        cannotPlace_ = true;
        Keep(entry);
        continue;
      }
      if (Search()) {
        state_ = State::kPlacing;
        return;
      }
      Keep(entry);
    } else if (document < chapter_ && (!hasPrevious_ || document >= previousDocument_)) {
      hasPrevious_ = true;
      previous_ = entry;
      previousDocument_ = document;
    }
  }
}

void ChapterTitles::OpenStep() noexcept {
  if (bundle_ == nullptr || !bundle_->IsOpen() || placer_ == nullptr) {
    Forget();
    return;
  }
  if (placer_->reader.Step()) {
    return;
  }
  state_ = State::kReading;
  if (placer_->reader.Status() != epub::SegmentStatus::kOk) {
    // Every entry from this one on stays at the chapter's start.
    placer_.reset();
    cannotPlace_ = true;
    Keep(pending_);
    return;
  }
  if (Search()) {
    state_ = State::kPlacing;
    return;
  }
  Keep(pending_);
}

void ChapterTitles::PlaceStep() noexcept {
  if (bundle_ == nullptr || !bundle_->IsOpen() || placer_ == nullptr) {
    Forget();
    return;
  }
  if (placer_->reader.Step()) {
    return;
  }
  const epub::SegmentPlace& found = placer_->reader.Place();
  if (placer_->reader.Status() == epub::SegmentStatus::kOk && found.found) {
    pending_.place = {.block = found.block, .into = found.into};
  }
  Keep(pending_);
  state_ = State::kReading;
}

bool ChapterTitles::Search() noexcept {
  const std::span<std::uint8_t> id(reinterpret_cast<std::uint8_t*>(id_.data()), pending_.idBytes);
  return bundle_->ReadTable(epub::BundleTable::kContents, pending_.labelAt - pending_.idBytes, id) ==
             epub::BundleStatus::kOk &&
         placer_->reader.BeginFindAnchor({id_.data(), pending_.idBytes}) == epub::SegmentStatus::kOk;
}

void ChapterTitles::Keep(const Entry& entry) noexcept {
  const auto earlier = [](const Entry& one, const Entry& other) {
    return Earlier(one.place, one.index, other.place, other.index);
  };
  if (AtOrBefore(entry.place, target_)) {
    if (atOrBeforeCount_ < kEntriesBefore) {
      atOrBefore_[atOrBeforeCount_++] = entry;
      return;
    }
    // The window keeps the latest: the entry replaces the earliest kept, if
    // it comes after it.
    leftOutBefore_ = true;
    Entry* earliest = &atOrBefore_[0];
    for (std::size_t i = 1; i < atOrBeforeCount_; ++i) {
      if (earlier(atOrBefore_[i], *earliest)) {
        earliest = &atOrBefore_[i];
      }
    }
    if (earlier(*earliest, entry)) {
      *earliest = entry;
    }
    return;
  }
  if (afterCount_ < kEntriesAfter) {
    after_[afterCount_++] = entry;
    return;
  }
  // The window keeps the earliest: the entry replaces the latest kept, if it
  // comes before it.
  Entry* latest = &after_[0];
  for (std::size_t i = 1; i < afterCount_; ++i) {
    if (earlier(*latest, after_[i])) {
      latest = &after_[i];
    }
  }
  layout::ChapterPlace out = entry.place;
  if (earlier(entry, *latest)) {
    out = latest->place;
    *latest = entry;
  }
  if (!leftOutAfter_ || AtOrBefore(out, firstLeftOut_)) {
    firstLeftOut_ = out;
  }
  leftOutAfter_ = true;
}

void ChapterTitles::Finish() noexcept {
  placer_.reset();
  state_ = State::kFound;
}

bool ChapterTitles::Covers(layout::ChapterPlace place) const noexcept {
  // At the earliest entry left out after the page, or past it, that entry
  // or one the window does not have may be the title.
  if (leftOutAfter_ && AtOrBefore(firstLeftOut_, place)) {
    return false;
  }
  if (!leftOutBefore_) {
    return true;
  }
  // Before the earliest entry kept at or before the page, one that the window
  // left out may be the title.
  const auto earliest = std::ranges::min_element(
      std::span(atOrBefore_).first(atOrBeforeCount_),
      [](const Entry& one, const Entry& other) { return Earlier(one.place, one.index, other.place, other.index); });
  return AtOrBefore(earliest->place, place);
}

bool ChapterTitles::Serves(std::size_t chapter, layout::ChapterPlace place) const noexcept {
  if (chapter != chapter_) {
    return false;
  }
  switch (state_) {
    case State::kFound:
      return Covers(place);
    case State::kReading:
    case State::kOpening:
    case State::kPlacing:
      return place == target_;
    case State::kNone:
      break;
  }
  return false;
}

std::string_view ChapterTitles::TitleAt(layout::ChapterPlace place) noexcept {
  if (state_ != State::kFound) {
    return {};
  }
  // The entry of the chapter that comes latest at or before the page, or the
  // entry for a page before them all.
  const Entry* title = nullptr;
  const auto consider = [&title, place](const Entry& entry) {
    if (AtOrBefore(entry.place, place) &&
        (title == nullptr || Earlier(title->place, title->index, entry.place, entry.index))) {
      title = &entry;
    }
  };
  std::ranges::for_each(std::span(atOrBefore_).first(atOrBeforeCount_), consider);
  std::ranges::for_each(std::span(after_).first(afterCount_), consider);
  if (title == nullptr && hasPrevious_) {
    title = &previous_;
  }
  return Label(title);
}

std::string_view ChapterTitles::Label(const Entry* entry) noexcept {
  if (entry == nullptr || bundle_ == nullptr || !bundle_->IsOpen()) {
    return {};
  }
  if (entry == labelOf_) {
    return {label_.data(), labelBytes_};
  }
  labelOf_ = nullptr;
  labelBytes_ = 0;
  std::size_t bytes = std::min<std::size_t>(entry->labelBytes, kMostTitleBytes);
  const std::span<std::uint8_t> room(reinterpret_cast<std::uint8_t*>(label_.data()), bytes);
  if (bundle_->ReadTable(epub::BundleTable::kContents, entry->labelAt, room) != epub::BundleStatus::kOk) {
    return {};
  }
  // A label cut short ends at the last whole character: where the bytes read
  // end inside a character, the label ends before it.
  if (bytes < entry->labelBytes) {
    std::size_t first = bytes;
    while (first > 0 && (static_cast<std::uint8_t>(label_[first - 1]) & 0xC0U) == 0x80U) {
      --first;
    }
    if (first > 0) {
      --first;
      if (first + CharacterBytes(static_cast<std::uint8_t>(label_[first])) > bytes) {
        bytes = first;
      }
    }
  }
  labelOf_ = entry;
  labelBytes_ = bytes;
  return {label_.data(), labelBytes_};
}

}  // namespace bn::reader
