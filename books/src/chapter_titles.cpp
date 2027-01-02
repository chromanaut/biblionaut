#include "books/chapter_titles.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>

#include "books/contents_places.h"
#include "core/endian.h"
#include "epub/segment.h"

namespace bn::reader {

namespace {

// The size of an entry's fixed part in the contents: its depth, its id's
// length, its document, and its label's length (epub/book_bundle.h).
constexpr std::size_t kEntryHead = 6;

// Returns whether `one` is at or before `other`.
bool AtOrBefore(const layout::ChapterPlace& one, const layout::ChapterPlace& other) noexcept {
  return one.block < other.block || (one.block == other.block && one.into <= other.into);
}

}  // namespace

bool ChapterTitles::Earlier(const Entry& one, const Entry& other) noexcept {
  if (!(one.place == other.place)) {
    return AtOrBefore(one.place, other.place);
  }
  // An entry whose place is known takes precedence over an entry that is here
  // only because its id was not found.
  if (one.placed != other.placed) {
    return !one.placed;
  }
  // If the places are known, the last entry in the contents is the most
  // specific. If neither is known, the first entry is the most likely to begin
  // here.
  return one.placed ? one.index < other.index : one.index > other.index;
}

// The entries whose ids to look for, and the segment reader that looks for
// them.
struct ChapterTitles::Placer {
  static_assert(kMostGatheredIdBytes >= epub::kSegmentMostName);

  // Forgets the gathered entries.
  void Clear() noexcept {
    count = 0;
    idBytes = 0;
    placed = 0;
    next = 0;
  }

  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> page{};
  epub::SegmentReader reader{page};
  // The gathered entries, in the order of the contents, and their ids without
  // separators.
  std::array<Entry, kMostGathered> entries{};
  std::array<char, kMostGatheredIdBytes> ids{};
  std::size_t count = 0;
  std::size_t idBytes = 0;
  std::size_t placed = 0;  // How many of the entries have a place.
  // The next anchor page to read or, in State::kSaving, the next entry to save.
  std::size_t next = 0;
};

ChapterTitles::ChapterTitles(WorkspaceRegion* scratch) noexcept : scratch_(scratch) {}
ChapterTitles::~ChapterTitles() = default;

void ChapterTitles::Begin(epub::Bundle& bundle, core::BlockFile& file, std::size_t chapter,
                          const epub::BundleChapter& record, layout::ChapterPlace place, bool inherit) noexcept {
  Forget();
  bundle_ = &bundle;
  file_ = &file;
  chapter_ = chapter;
  record_ = record;
  target_ = place;
  nextDocument_ = bundle.Book().documents;
  nextHasStart_ = false;
  previousHasIds_ = false;
  previousHasSeveral_ = false;
  inherit_ = inherit;
  ofStart_ = record.state == epub::ChapterState::kStarted;
  readingPrevious_ = false;
  hasStart_ = false;
  complete_ = true;
  state_ = State::kReading;
}

void ChapterTitles::UsePlaces(core::Storage& storage, const BookShelf& shelf, bool update) noexcept {
  storage_ = &storage;
  shelf_ = &shelf;
  update_ = update;
}

void ChapterTitles::Forget() noexcept {
  storage_ = nullptr;
  shelf_ = nullptr;
  places_.reset();
  placer_.reset();
  state_ = State::kNone;
  ofStart_ = false;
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
    case State::kLookup:
      LookupStep();
      break;
    case State::kOpening:
      OpenStep();
      break;
    case State::kPlacing:
      PlaceStep();
      break;
    case State::kSaving:
      SaveStep();
      break;
    case State::kFlushing:
      places_->Flush();
      state_ = State::kClosing;
      break;
    case State::kClosing:
      places_.reset();
      state_ = State::kFound;
      break;
    case State::kNone:
    case State::kFound:
      break;
  }
  return state_ != State::kNone && state_ != State::kFound;
}

void ChapterTitles::ReadStep() noexcept {
  if (bundle_ == nullptr || !bundle_->IsOpen()) {
    Forget();
    return;
  }
  const std::size_t entries = bundle_->Book().contents;
  for (std::size_t read = 0; read < kEntriesPerStep; ++read) {
    if (entry_ >= entries) {
      if (placer_ && placer_->count != 0) {
        BeginPlacing();
      } else {
        Finish();
      }
      return;
    }
    std::array<std::uint8_t, kEntryHead> head{};
    if (bundle_->ReadTable(epub::BundleTable::kContents, at_, head) != epub::BundleStatus::kOk) {
      // Continues as if the contents ended before this entry.
      complete_ = false;
      entry_ = entries;
      continue;
    }
    const std::uint8_t idBytes = head[1];
    const std::uint16_t document = core::LoadLe16(std::span(head).subspan<2, 2>());
    const std::uint16_t labelBytes = core::LoadLe16(std::span(head).subspan<4, 2>());
    // The index fits in 16 bits, because a bundle holds at most 65,535 entries.
    // An entry without an id points to the document's start.
    const Entry entry{.labelAt = static_cast<std::uint32_t>(at_ + kEntryHead + idBytes),
                      .labelBytes = labelBytes,
                      .index = static_cast<std::uint16_t>(entry_),
                      .idBytes = idBytes,
                      .placed = idBytes == 0,
                      .place = {}};
    at_ = entry.labelAt + labelBytes;
    ++entry_;
    if (readingPrevious_ && document != previousDocument_) {
      continue;
    }
    if (readingPrevious_ || document == chapter_) {
      pending_ = entry;
      if (idBytes == 0 || cannotPlace_) {
        Keep(entry);
        continue;
      }
      state_ = State::kLookup;
      return;
    }
    if (document < chapter_ && (!hasPrevious_ || document >= previousDocument_)) {
      previousHasSeveral_ = hasPrevious_ && document == previousDocument_;
      if (!previousHasSeveral_) {
        previousHasIds_ = false;
      }
      previousHasIds_ = previousHasIds_ || idBytes != 0;
      hasPrevious_ = true;
      previous_ = entry;
      previousDocument_ = document;
    } else if (document > chapter_ && document <= nextDocument_) {
      if (document < nextDocument_) {
        nextDocument_ = document;
        nextHasStart_ = false;
      }
      nextHasStart_ = nextHasStart_ || idBytes == 0;
    }
  }
}

void ChapterTitles::OpenPlaces() noexcept {
  places_ = MakeIn<ContentsPlaces>(scratch_, *storage_, *shelf_, update_);
  storage_ = nullptr;
}

void ChapterTitles::LookupStep() noexcept {
  if (!bundle_ || !bundle_->IsOpen()) {
    Forget();
    return;
  }
  if (storage_ && !update_) {
    OpenPlaces();
    return;
  }
  // The importer has just written the chapter, so it finds every id in the
  // segment and ignores the saved places.
  if (places_ && !update_) {
    key_ = ContentsPlaces::Key(*bundle_, readingPrevious_ ? previousDocument_ : chapter_, record_);
    if (places_->More(pending_.index)) {
      return;
    }
    if (const auto place = places_->Place(key_, record_.blocks)) {
      pending_.place = *place;
      pending_.placed = true;
      Keep(pending_);
      state_ = State::kReading;
      return;
    }
  }
  if (!Gather()) {
    // ReadStep() reads this entry again after the gathered entries have places.
    entry_ = pending_.index;
    at_ = static_cast<std::uint32_t>(pending_.labelAt - pending_.idBytes - kEntryHead);
    BeginPlacing();
    return;
  }
  state_ = State::kReading;
}

bool ChapterTitles::Gather() noexcept {
  if (!placer_) {
    placer_ = MakeIn<Placer>(scratch_);
    if (!placer_) {
      // This entry and all later ones stay at the chapter's start.
      cannotPlace_ = true;
      Keep(pending_);
      return true;
    }
  }
  Placer& placer = *placer_;
  if (placer.count == placer.entries.size() || placer.ids.size() - placer.idBytes < pending_.idBytes) {
    return false;
  }
  const std::span<std::uint8_t> id(reinterpret_cast<std::uint8_t*>(placer.ids.data()) + placer.idBytes,
                                   pending_.idBytes);
  if (bundle_->ReadTable(epub::BundleTable::kContents, pending_.labelAt - pending_.idBytes, id) !=
      epub::BundleStatus::kOk) {
    complete_ = false;
    Keep(pending_);
    return true;
  }
  placer.entries[placer.count++] = pending_;
  placer.idBytes += pending_.idBytes;
  return true;
}

void ChapterTitles::BeginPlacing() noexcept {
  if (placer_->reader.IsOpen()) {
    NextPage();
    return;
  }
  if (placer_->reader.BeginOpen(*file_, record_) != epub::SegmentStatus::kOk) {
    CannotPlace();
    return;
  }
  state_ = State::kOpening;
}

void ChapterTitles::CannotPlace() noexcept {
  cannotPlace_ = true;
  KeepGathered();
  placer_.reset();
}

void ChapterTitles::OpenStep() noexcept {
  if (bundle_ == nullptr || !bundle_->IsOpen() || placer_ == nullptr) {
    Forget();
    return;
  }
  if (placer_->reader.Step()) {
    return;
  }
  if (placer_->reader.Status() != epub::SegmentStatus::kOk) {
    CannotPlace();
    return;
  }
  NextPage();
}

void ChapterTitles::NextPage() noexcept {
  Placer& placer = *placer_;
  if (placer.placed == placer.count || placer.next == placer.reader.AnchorPages()) {
    EndPlacing();
    return;
  }
  if (placer.reader.BeginReadAnchors(placer.next) != epub::SegmentStatus::kOk) {
    complete_ = false;
    EndPlacing();
    return;
  }
  ++placer.next;
  state_ = State::kPlacing;
}

void ChapterTitles::PlaceStep() noexcept {
  if (bundle_ == nullptr || !bundle_->IsOpen() || placer_ == nullptr) {
    Forget();
    return;
  }
  if (placer_->reader.Step()) {
    return;
  }
  if (placer_->reader.Status() != epub::SegmentStatus::kOk) {
    complete_ = false;
    EndPlacing();
    return;
  }
  PlaceFromPage();
  NextPage();
}

void ChapterTitles::PlaceFromPage() noexcept {
  Placer& placer = *placer_;
  epub::SegmentAnchor anchor;
  while (placer.placed < placer.count && placer.reader.NextAnchor(anchor)) {
    std::size_t at = 0;
    for (Entry& entry : std::span(placer.entries).first(placer.count)) {
      // Does not stop at the first match, because entries may share an id. If
      // the chapter repeats an id, its first place counts.
      if (!entry.placed && anchor.name == std::string_view(placer.ids.data() + at, entry.idBytes)) {
        entry.place = {.block = anchor.block, .into = anchor.into};
        entry.placed = true;
        ++placer.placed;
      }
      at += entry.idBytes;
    }
  }
}

void ChapterTitles::EndPlacing() noexcept {
  if (update_ && (storage_ || places_)) {
    key_ = ContentsPlaces::Key(*bundle_, readingPrevious_ ? previousDocument_ : chapter_, record_);
    placer_->next = 0;
    state_ = State::kSaving;
    return;
  }
  KeepGathered();
}

void ChapterTitles::SaveStep() noexcept {
  if (bundle_ == nullptr || !bundle_->IsOpen() || placer_ == nullptr) {
    Forget();
    return;
  }
  Placer& placer = *placer_;
  // Skips the entries whose ids were not found, or are after the chapter's last
  // block.
  while (placer.next < placer.count &&
         (!placer.entries[placer.next].placed || placer.entries[placer.next].place.block >= placer.reader.Blocks())) {
    ++placer.next;
  }
  if (placer.next == placer.count) {
    KeepGathered();
    return;
  }
  // Do not create an empty file for a chapter with no usable anchors.
  if (storage_) {
    OpenPlaces();
    if (!places_) {
      KeepGathered();
    }
    return;
  }
  const Entry& entry = placer.entries[placer.next];
  if (places_->More(entry.index)) {
    return;
  }
  // ContentsPlaces::Keep() removes the entry's saved rank, so this calls it
  // only if the place has changed.
  if (places_->Place(key_, record_.blocks) != entry.place) {
    places_->Keep(key_, entry.place);
  }
  ++placer.next;
}

void ChapterTitles::KeepGathered() noexcept {
  const bool started = record_.state == epub::ChapterState::kStarted && complete_ && !cannotPlace_;
  for (Entry& entry : std::span(placer_->entries).first(placer_->count)) {
    if (started && !entry.placed) {
      // The id is not in the imported start, so the entry goes after its end
      // and titles no page of it.
      entry.place = {.block = record_.blocks, .into = 0};
      entry.placed = true;
    }
    Keep(entry);
  }
  placer_->Clear();
  state_ = State::kReading;
}

void ChapterTitles::Keep(const Entry& entry) noexcept {
  if (readingPrevious_) {
    if (!hasPrevious_ || Earlier(previous_, entry)) {
      previous_ = entry;
      hasPrevious_ = true;
    }
    return;
  }
  hasStart_ = hasStart_ || entry.place == layout::ChapterPlace{};
  if (AtOrBefore(entry.place, target_)) {
    if (atOrBeforeCount_ < kEntriesBefore) {
      atOrBefore_[atOrBeforeCount_++] = entry;
      return;
    }
    // Keeps the latest entries: `entry` replaces the window's earliest entry if
    // it comes after that entry.
    leftOutBefore_ = true;
    Entry* earliest = &atOrBefore_[0];
    for (std::size_t i = 1; i < atOrBeforeCount_; ++i) {
      if (Earlier(atOrBefore_[i], *earliest)) {
        earliest = &atOrBefore_[i];
      }
    }
    if (Earlier(*earliest, entry)) {
      *earliest = entry;
    }
    return;
  }
  if (afterCount_ < kEntriesAfter) {
    after_[afterCount_++] = entry;
    return;
  }
  // Keeps the earliest entries: `entry` replaces the window's latest entry if
  // it comes before that entry.
  Entry* latest = &after_[0];
  for (std::size_t i = 1; i < afterCount_; ++i) {
    if (Earlier(*latest, after_[i])) {
      latest = &after_[i];
    }
  }
  Entry out = entry;
  if (Earlier(entry, *latest)) {
    out = *latest;
    *latest = entry;
  }
  if (!leftOutAfter_ || AtOrBefore(out.place, firstLeftOut_)) {
    firstLeftOut_ = out.place;
    firstLeftOutIndex_ = out.index;
  }
  leftOutAfter_ = true;
}

void ChapterTitles::Finish() noexcept {
  placer_.reset();
  // The previous document's last entry in the contents may not be the last in
  // its text. A second pass finds the last in the text, but only if a page of
  // this chapter can have that entry's title.
  if (inherit_ && !readingPrevious_ && !hasStart_ && !leftOutBefore_ && previousHasSeveral_ && previousHasIds_ &&
      complete_ && !cannotPlace_) {
    const std::expected<epub::BundleChapter, epub::BundleStatus> record = bundle_->ReadChapter(previousDocument_);
    if (!record) {
      complete_ = false;
    } else if (record_ = *record; record_.blocks != 0 && record_.segmentBytes != 0) {
      readingPrevious_ = true;
      hasPrevious_ = false;
      entry_ = 0;
      at_ = 0;
      return;
    }
  }
  // Closing a writable file can itself write several sectors on the card.
  if (places_ && update_) {
    state_ = State::kFlushing;
    return;
  }
  places_.reset();
  state_ = State::kFound;
}

bool ChapterTitles::Covers(layout::ChapterPlace place) const noexcept {
  // An entry outside the window may title any page from firstLeftOut_ on.
  if (leftOutAfter_ && AtOrBefore(firstLeftOut_, place)) {
    return false;
  }
  if (!leftOutBefore_) {
    return true;
  }
  // An entry outside the window may title a page before the window's earliest
  // entry.
  const auto earliest = std::ranges::min_element(std::span(atOrBefore_).first(atOrBeforeCount_), Earlier);
  return AtOrBefore(earliest->place, place);
}

bool ChapterTitles::Serves(std::size_t chapter, layout::ChapterPlace place) const noexcept {
  if (chapter != chapter_) {
    return false;
  }
  switch (state_) {
    case State::kFound:
      return complete_ && !cannotPlace_ && Covers(place);
    case State::kReading:
    case State::kLookup:
    case State::kOpening:
    case State::kPlacing:
    case State::kSaving:
    case State::kFlushing:
    case State::kClosing:
      return place == target_;
    case State::kNone:
      break;
  }
  return false;
}

std::optional<ChapterTitles::Boundary> ChapterTitles::Edge(bool last) const noexcept {
  if (state_ != State::kFound || !complete_ || cannotPlace_) {
    return std::nullopt;
  }
  // The window holds the first or last entry of the document, because the
  // caller began the search at that end.
  const Entry* edge = nullptr;
  const auto consider = [&](const Entry& entry) {
    if (edge == nullptr || (last ? Earlier(*edge, entry) : Earlier(entry, *edge))) {
      edge = &entry;
    }
  };
  std::ranges::for_each(std::span(atOrBefore_).first(atOrBeforeCount_), consider);
  std::ranges::for_each(std::span(after_).first(afterCount_), consider);
  return edge ? std::optional(Boundary{.place = edge->place, .index = edge->index}) : std::nullopt;
}

std::optional<ChapterTitles::Section> ChapterTitles::SectionAt(layout::ChapterPlace place) const noexcept {
  if (state_ != State::kFound || !complete_ || cannotPlace_ || !Covers(place)) {
    return std::nullopt;
  }
  Section section{.first = chapter_, .last = chapter_, .from = {}, .until = {}};
  const Entry* title = TitleEntry(place);
  if (title == &previous_) {
    section.first = previousDocument_;
    section.trimFirst = previousHasIds_;
  } else if (title != nullptr) {
    section.from = title->place;
    section.fromEntry = title->index;
  }
  // The section ends at the first entry after the page's start. Entries at the
  // same place are one boundary. If that entry is outside the window,
  // firstLeftOut_ is its place.
  const auto after = [&](const Entry& entry) {
    if (!AtOrBefore(entry.place, place) &&
        (section.until == layout::ChapterPlace{} || AtOrBefore(entry.place, section.until))) {
      section.until = entry.place;
      section.untilEntry = entry.index;
    }
  };
  if (leftOutAfter_) {
    section.until = firstLeftOut_;
    section.untilEntry = firstLeftOutIndex_;
  }
  std::ranges::for_each(std::span(atOrBefore_).first(atOrBeforeCount_), after);
  std::ranges::for_each(std::span(after_).first(afterCount_), after);
  if (section.until == layout::ChapterPlace{} && title != nullptr) {
    section.trimLast = nextDocument_ < bundle_->Book().documents && !nextHasStart_;
    section.last = section.trimLast ? nextDocument_ : nextDocument_ - 1;
  }
  return section;
}

std::string_view ChapterTitles::TitleAt(layout::ChapterPlace place) noexcept { return Label(TitleEntry(place)); }

std::optional<std::size_t> ChapterTitles::EntryAt(layout::ChapterPlace place) const noexcept {
  const Entry* const entry = TitleEntry(place);
  return entry != nullptr ? std::optional<std::size_t>(entry->index) : std::nullopt;
}

const ChapterTitles::Entry* ChapterTitles::TitleEntry(layout::ChapterPlace place) const noexcept {
  if (state_ != State::kFound) {
    return nullptr;
  }
  // Finds the chapter's latest entry at or before the page, or else previous_.
  const Entry* title = nullptr;
  const auto consider = [&title, place](const Entry& entry) {
    if (AtOrBefore(entry.place, place) && (title == nullptr || Earlier(*title, entry))) {
      title = &entry;
    }
  };
  std::ranges::for_each(std::span(atOrBefore_).first(atOrBeforeCount_), consider);
  std::ranges::for_each(std::span(after_).first(afterCount_), consider);
  if (title == nullptr && hasPrevious_) {
    title = &previous_;
  }
  return title;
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
  // The drawer shortens a longer title at a whole character.
  const std::size_t bytes = std::min<std::size_t>(entry->labelBytes, kMostTitleBytes);
  const std::span<std::uint8_t> room(reinterpret_cast<std::uint8_t*>(label_.data()), bytes);
  if (bundle_->ReadTable(epub::BundleTable::kContents, entry->labelAt, room) != epub::BundleStatus::kOk) {
    return {};
  }
  labelOf_ = entry;
  labelBytes_ = bytes;
  return {label_.data(), labelBytes_};
}

}  // namespace bn::reader
