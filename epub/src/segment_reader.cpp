#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

#include "core/checksum.h"
#include "core/endian.h"
#include "core/text.h"
#include "epub/segment.h"
#include "segment_format.h"

namespace bn::epub {

namespace {

using core::LoadLe16;
using core::LoadLe32;
using segment_format::kAnchorOther;
using segment_format::kCharactersEntry;
using segment_format::kColumnBytes;
using segment_format::kDirectoryHead;
using segment_format::kHead;
using segment_format::kIndexRecord;
using segment_format::kPage;
using segment_format::kPageEntry;
using segment_format::kPictureEntry;
using segment_format::kTableEntry;

constexpr std::size_t kMostTags = kSegmentLanguages * (kSegmentMostLanguage + 1);
// The longest a directory can be: every page, every picture, every table,
// every tag.
constexpr std::size_t kMostDirectory = kDirectoryHead + ((kSegmentIndexPages + kSegmentAnchorPages) * kPageEntry) +
                                       (kSegmentPictures * kPictureEntry) + (kSegmentTables * kTableEntry) +
                                       kCharactersEntry + kMostTags;
static_assert(kSegmentTables * kTableEntry <= kPage);
// How many of the directory's entries the segment reader keeps at once.
constexpr std::size_t kEntriesKept = 8;
constexpr std::uint8_t kFamilyClassBits = 7;
constexpr std::uint8_t kFamilyFromBook = 8;

bool IsPage(std::uint8_t kind) noexcept {
  return kind == kSegmentIndexPage || kind == kSegmentAnchorPage || kind == kSegmentColumnsPage ||
         kind == kSegmentCharactersPage;
}

bool IsColumnsHead(std::span<const std::uint8_t, kHead> head) noexcept {
  return head[0] == kSegmentColumnsPage && head[1] >= 2 && head[1] <= kSegmentTableColumns &&
         LoadLe16(head, 2) == head[1] * kColumnBytes;
}

StyleLength LengthAt(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
  StyleLength length;
  length.em = static_cast<std::int16_t>(LoadLe16(bytes, at));
  length.px = static_cast<std::int16_t>(LoadLe16(bytes, at + 2));
  length.percent = static_cast<std::int16_t>(LoadLe16(bytes, at + 4));
  return length;
}

// Of the `count` records of `bytes` bytes each in `page`, returns the last
// whose number at offset `at` is at most `value`, or the first if none is.
std::size_t LastAtOrBefore(std::span<const std::uint8_t> page, std::size_t count, std::size_t bytes, std::size_t at,
                           std::uint32_t value) noexcept {
  std::size_t low = 0;
  std::size_t high = count;
  while (high - low > 1) {
    const std::size_t middle = (low + high) / 2;
    if (LoadLe32(page, (middle * bytes) + at) <= value) {
      low = middle;
    } else {
      high = middle;
    }
  }
  return low;
}

}  // namespace

SegmentReader::SegmentReader(std::span<std::uint8_t> page) noexcept
    : page_(page.size() >= kPage ? page.first(kPage) : std::span<std::uint8_t>()) {}

void SegmentReader::Close() noexcept {
  file_ = nullptr;
  open_ = false;
  job_ = Job::kNone;
  status_ = SegmentStatus::kMisused;
  entriesCount_ = 0;
  anchorsBytes_ = 0;
  charactersInHand_ = 0;
  indexInHand_ = false;
  inBlock_ = false;
  anchorPageBytes_ = 0;
  position_ = 0;
  blockIndex_ = 0;
  charactersBefore_ = 0;
  unknownItems_ = 0;
  place_ = SegmentPlace{};
}

SegmentStatus SegmentReader::Fail(SegmentStatus status) noexcept {
  if (job_ == Job::kOpening) {
    open_ = false;
  }
  job_ = Job::kNone;
  status_ = status;
  return status;
}

SegmentStatus SegmentReader::Done(SegmentStatus status) noexcept {
  job_ = Job::kNone;
  status_ = status;
  return status;
}

void SegmentReader::GiveUp() noexcept {
  if (job_ != Job::kNone) {
    Fail(SegmentStatus::kMisused);
  }
}

bool SegmentReader::ReadAt(std::uint32_t offset, std::span<std::uint8_t> dst) noexcept {
  // Any read may overwrite the page, which then no longer holds an index
  // page.
  indexInHand_ = false;
  const std::uint64_t at = std::uint64_t{segmentOffset_} + offset;
  return at + dst.size() <= file_->Size() && file_->ReadAt(static_cast<std::uint32_t>(at), dst);
}

std::uint32_t SegmentReader::IndexedBlocks() const noexcept {
  return std::min<std::uint32_t>(blocks_, kSegmentIndexedBlocks);
}

std::size_t SegmentReader::RecordsInPage(std::size_t number) const noexcept {
  return number + 1 < indexPages_ ? kSegmentBlocksInPage : IndexedBlocks() - (number * kSegmentBlocksInPage);
}

SegmentStatus SegmentReader::BeginOpen(core::BlockFile& file, const BundleChapter& record) noexcept {
  Close();
  if (page_.empty() || !file.IsOpen() || !HoldsText(record.state)) {
    return status_;
  }
  status_ = SegmentStatus::kDamaged;
  if (record.segmentBytes == 0 || std::uint64_t{record.segmentOffset} + record.segmentBytes > file.Size() ||
      record.directoryBytes < kDirectoryHead || record.directoryBytes > kMostDirectory ||
      std::uint64_t{record.directoryOffset} + record.directoryBytes > record.segmentBytes) {
    return status_;
  }
  file_ = &file;
  segmentOffset_ = record.segmentOffset;
  directoryOffset_ = record.directoryOffset;
  directoryBytes_ = record.directoryBytes;
  directoryChecksum_ = record.directoryChecksum;
  recordBlocks_ = record.blocks;
  recordCharacters_ = record.characters;
  job_ = Job::kOpening;
  stage_ = Stage::kDirectory;
  done_ = 0;
  checksum_ = 0;
  tagsBytes_ = 0;
  characterRows_ = 0;
  charactersWhole_ = true;
  status_ = SegmentStatus::kOk;
  return status_;
}

SegmentStatus SegmentReader::Open(core::BlockFile& file, const BundleChapter& record) noexcept {
  if (BeginOpen(file, record) == SegmentStatus::kOk) {
    while (Step()) {
    }
  }
  return status_;
}

bool SegmentReader::Step() noexcept {
  switch (job_) {
    case Job::kNone:
      return false;
    case Job::kOpening:
      anchorsBytes_ = 0;
      charactersInHand_ = 0;
      StepOpen();
      break;
    case Job::kFindBlock:
    case Job::kFindCharacters:
    case Job::kFindSource:
    case Job::kFindAnchor:
    case Job::kReadAnchors:
      anchorsBytes_ = 0;
      charactersInHand_ = 0;
      StepFind();
      break;
    case Job::kReadColumns:
      anchorsBytes_ = 0;
      charactersInHand_ = 0;
      StepColumns();
      break;
    case Job::kReadCharacters:
      anchorsBytes_ = 0;
      charactersInHand_ = 0;
      StepCharacters();
      break;
  }
  return job_ != Job::kNone;
}

void SegmentReader::StepOpen() noexcept {
  const std::size_t bytes = std::min<std::size_t>(kPage, directoryBytes_ - done_);
  const std::span<std::uint8_t> piece = page_.first(bytes);
  if (!ReadAt(directoryOffset_ + done_, piece)) {
    Fail(SegmentStatus::kStoreFailed);
    return;
  }
  checksum_ = core::Crc32(piece, checksum_);
  if (done_ == 0) {
    // The directory's head, which determines how long the rest is.
    indexPages_ = LoadLe16(piece, segment_format::kDirectoryAtIndexPages);
    anchorPages_ = LoadLe16(piece, segment_format::kDirectoryAtAnchorPages);
    pictures_ = LoadLe16(piece, segment_format::kDirectoryAtPictures);
    languages_ = LoadLe16(piece, segment_format::kDirectoryAtLanguages);
    blocks_ = LoadLe32(piece, segment_format::kDirectoryAtBlocks);
    characters_ = LoadLe32(piece, segment_format::kDirectoryAtCharacters);
    sourceBytes_ = LoadLe32(piece, segment_format::kDirectoryAtSourceBytes);
    tables_ = LoadLe16(piece, segment_format::kDirectoryAtTables);
    const std::uint16_t rows = LoadLe16(piece, segment_format::kDirectoryAtCharacterRows);
    characterRows_ = std::uint32_t{rows} & ~std::uint32_t{kSegmentCharactersLeftOut};
    charactersWhole_ = (std::uint32_t{rows} & std::uint32_t{kSegmentCharactersLeftOut}) == 0;
    const std::size_t pagesWanted = (IndexedBlocks() + kSegmentBlocksInPage - 1) / kSegmentBlocksInPage;
    const std::size_t before = kDirectoryHead + ((indexPages_ + anchorPages_) * kPageEntry) +
                               (pictures_ * kPictureEntry) + (tables_ * kTableEntry) +
                               (characterRows_ > 0 ? kCharactersEntry : 0);
    if (indexPages_ != pagesWanted || anchorPages_ > kSegmentAnchorPages || pictures_ > kSegmentPictures ||
        languages_ > kSegmentLanguages || tables_ > kSegmentTables || characterRows_ > kCharacterSetRows ||
        blocks_ != recordBlocks_ || characters_ != recordCharacters_ || before > directoryBytes_ ||
        directoryBytes_ - before > kMostTags) {
      Fail(SegmentStatus::kDamaged);
      return;
    }
    tagsBytes_ = directoryBytes_ - before;
  }
  // As each piece goes by, keeps the directory's last bytes: the tables'
  // entries, the entry of the page of characters and the languages' tags.
  const std::size_t tagsBegin = directoryBytes_ - tagsBytes_;
  const std::size_t charactersBegin = tagsBegin - (characterRows_ > 0 ? kCharactersEntry : 0);
  KeepPassing(piece, charactersBegin - (tables_ * kTableEntry), std::span(tableEntries_).first(tables_ * kTableEntry));
  KeepPassing(piece, charactersBegin, std::span(charactersEntry_).first(tagsBegin - charactersBegin));
  KeepPassing(piece, tagsBegin, std::span(tags_).first(tagsBytes_));
  done_ += static_cast<std::uint32_t>(bytes);
  if (done_ < directoryBytes_) {
    return;
  }
  if (checksum_ != directoryChecksum_ || !CheckDirectory()) {
    Fail(SegmentStatus::kDamaged);
    return;
  }
  open_ = true;
  Done(SegmentStatus::kOk);
}

void SegmentReader::KeepPassing(std::span<const std::uint8_t> piece, std::size_t begin,
                                std::span<std::uint8_t> kept) const noexcept {
  static_assert(std::tuple_size_v<decltype(tableEntries_)> == kSegmentTables * kTableEntry);
  // The part of [begin, begin + kept) that the piece of the directory read
  // from done_ holds.
  const std::size_t from = std::max<std::size_t>(begin, done_);
  const std::size_t to = std::min<std::size_t>(begin + kept.size(), done_ + piece.size());
  if (from < to) {
    std::memcpy(kept.data() + (from - begin), piece.data() + (from - done_), to - from);
  }
}

bool SegmentReader::CheckDirectory() noexcept {
  // The directory must hold as many tags as it records, each of a length a
  // tag may have, and nothing after them.
  std::size_t at = 0;
  for (std::size_t i = 0; i < languages_; ++i) {
    if (at >= tagsBytes_ || tags_[at] == 0 || tags_[at] > kSegmentMostLanguage || at + 1 + tags_[at] > tagsBytes_) {
      return false;
    }
    at += 1 + tags_[at];
  }
  return at == tagsBytes_;
}

std::string_view SegmentReader::Language(std::size_t number) const noexcept {
  if (!open_ || number == 0 || number > languages_) {
    return {};
  }
  std::size_t at = 0;
  for (std::size_t i = 1; i < number; ++i) {
    at += 1 + tags_[at];
  }
  return core::TextOf(std::span(tags_).subspan(at + 1, tags_[at]));
}

std::expected<SegmentPicture, SegmentStatus> SegmentReader::ReadPictureAt(std::size_t index) noexcept {
  if (!open_ || job_ != Job::kNone || index >= pictures_) {
    return std::unexpected(SegmentStatus::kMisused);
  }
  std::array<std::uint8_t, kPictureEntry> entry{};
  const std::size_t at = kDirectoryHead + ((indexPages_ + anchorPages_) * kPageEntry) + (index * kPictureEntry);
  if (!ReadAt(directoryOffset_ + static_cast<std::uint32_t>(at), entry)) {
    return std::unexpected(SegmentStatus::kStoreFailed);
  }
  return SegmentPicture{
      .number = LoadLe16(entry, 0), .width = LoadLe16(entry, 2), .height = LoadLe16(entry, 4), .sized = entry[6] != 0};
}

std::expected<std::optional<SegmentPicture>, SegmentStatus> SegmentReader::ReadPicture(std::uint16_t number) noexcept {
  if (!open_ || job_ != Job::kNone) {
    return std::unexpected(SegmentStatus::kMisused);
  }
  if (pictures_ == 0) {
    return std::nullopt;
  }
  anchorsBytes_ = 0;
  charactersInHand_ = 0;
  const std::span<std::uint8_t> entries = page_.first(pictures_ * kPictureEntry);
  const std::size_t at = kDirectoryHead + ((indexPages_ + anchorPages_) * kPageEntry);
  if (!ReadAt(directoryOffset_ + static_cast<std::uint32_t>(at), entries)) {
    return std::unexpected(SegmentStatus::kStoreFailed);
  }
  std::size_t low = 0;
  std::size_t high = pictures_;
  while (low < high) {
    const std::size_t middle = (low + high) / 2;
    if (LoadLe16(entries, middle * kPictureEntry) < number) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  if (low < pictures_ && LoadLe16(entries, low * kPictureEntry) == number) {
    const std::span<const std::uint8_t> entry = entries.subspan(low * kPictureEntry, kPictureEntry);
    return SegmentPicture{
        .number = number, .width = LoadLe16(entry, 2), .height = LoadLe16(entry, 4), .sized = entry[6] != 0};
  }
  return std::nullopt;
}

SegmentStatus SegmentReader::BeginReadColumns(std::uint32_t table) noexcept {
  columnCount_ = 0;
  if (!open_ || job_ != Job::kNone) {
    return SegmentStatus::kMisused;
  }
  const std::size_t found = TableEntryOf(table);
  if (found == tables_) {
    return Done(SegmentStatus::kOk);  // No page for that table.
  }
  const std::span<const std::uint8_t> entries = std::span(tableEntries_).first(tables_ * kTableEntry);
  entry_.offset = LoadLe32(entries, (found * kTableEntry) + 4);
  entry_.checksum = LoadLe32(entries, (found * kTableEntry) + 8);
  job_ = Job::kReadColumns;
  stage_ = Stage::kPage;
  status_ = SegmentStatus::kOk;
  return status_;
}

std::size_t SegmentReader::TableEntryOf(std::uint32_t table) const noexcept {
  // The tables' entries are in the chapter's order, which is their first
  // blocks' order.
  const std::span<const std::uint8_t> entries = std::span(tableEntries_).first(tables_ * kTableEntry);
  const std::size_t found = LastAtOrBefore(entries, tables_, kTableEntry, 0, table);
  return tables_ != 0 && LoadLe32(entries, found * kTableEntry) == table ? found : tables_;
}

bool SegmentReader::MayHaveColumns(std::uint32_t table) const noexcept {
  // Once the directory is full, the writer leaves out the pages of the
  // tables after that.
  return tables_ == kSegmentTables || TableEntryOf(table) != tables_;
}

void SegmentReader::StepColumns() noexcept {
  const std::expected<std::size_t, SegmentStatus> count = LoadColumns(entry_.offset, entry_.checksum, columns_);
  if (!count) {
    Fail(count.error());
    return;
  }
  columnCount_ = *count;
  Done(SegmentStatus::kOk);
}

std::expected<std::size_t, SegmentStatus> SegmentReader::ReadColumns(
    std::uint32_t table, std::span<SegmentColumn, kSegmentTableColumns> columns) noexcept {
  if (BeginReadColumns(table) == SegmentStatus::kOk) {
    while (Step()) {
    }
  }
  if (status_ != SegmentStatus::kOk) {
    return std::unexpected(status_);
  }
  std::copy_n(columns_.begin(), columnCount_, columns.begin());
  return columnCount_;
}

SegmentStatus SegmentReader::ReadColumnsAt(std::size_t index, std::uint32_t& table,
                                           std::span<SegmentColumn, kSegmentTableColumns> columns,
                                           std::size_t& count) noexcept {
  count = 0;
  if (!open_ || job_ != Job::kNone || index >= tables_) {
    return SegmentStatus::kMisused;
  }
  anchorsBytes_ = 0;
  charactersInHand_ = 0;
  const std::span<const std::uint8_t> entry = std::span(tableEntries_).subspan(index * kTableEntry, kTableEntry);
  table = LoadLe32(entry, 0);
  const std::expected<std::size_t, SegmentStatus> loaded = LoadColumns(LoadLe32(entry, 4), LoadLe32(entry, 8), columns);
  if (!loaded) {
    return loaded.error();
  }
  count = *loaded;
  return SegmentStatus::kOk;
}

std::expected<std::size_t, SegmentStatus> SegmentReader::LoadColumns(
    std::uint32_t offset, std::uint32_t checksum, std::span<SegmentColumn, kSegmentTableColumns> columns) noexcept {
  // The entry records where the page's columns begin, after its head. Reads
  // the page with its head in one read, up to the most a page can hold or up
  // to the directory, whichever comes first.
  if (offset < kHead || offset > directoryOffset_) {
    return std::unexpected(SegmentStatus::kDamaged);
  }
  const std::span<std::uint8_t> page = page_.first(
      std::min<std::size_t>(kHead + (kSegmentTableColumns * kColumnBytes), kHead + (directoryOffset_ - offset)));
  if (!ReadAt(offset - static_cast<std::uint32_t>(kHead), page)) {
    return std::unexpected(SegmentStatus::kStoreFailed);
  }
  const std::size_t columnCount = page[1];
  const std::size_t bytes = LoadLe16(page, 2);
  if (!IsColumnsHead(page.first<kHead>()) || kHead + bytes > page.size()) {
    return std::unexpected(SegmentStatus::kDamaged);
  }
  const std::span<const std::uint8_t> body = page.subspan(kHead, bytes);
  if (core::Crc32(body) != checksum) {
    return std::unexpected(SegmentStatus::kDamaged);
  }
  for (std::size_t i = 0; i < columnCount; ++i) {
    columns[i].word = LoadLe16(body, i * kColumnBytes);
    columns[i].line = LoadLe16(body, (i * kColumnBytes) + 2);
  }
  return columnCount;
}

SegmentStatus SegmentReader::BeginReadCharacters() noexcept {
  if (!open_ || job_ != Job::kNone) {
    return SegmentStatus::kMisused;
  }
  anchorsBytes_ = 0;
  charactersInHand_ = 0;
  if (characterRows_ == 0) {
    return Done(SegmentStatus::kOk);
  }
  job_ = Job::kReadCharacters;
  status_ = SegmentStatus::kOk;
  return status_;
}

void SegmentReader::StepCharacters() noexcept {
  // The entry records where the page's rows begin, after its head. Reads
  // the page with its head in one read.
  const std::uint32_t offset = LoadLe32(charactersEntry_, 0);
  const std::size_t bytes = characterRows_ * kCharacterRowBytes;
  if (offset < kHead || offset > directoryOffset_ || bytes > directoryOffset_ - offset) {
    Fail(SegmentStatus::kDamaged);
    return;
  }
  const std::span<std::uint8_t> page = page_.first(kHead + bytes);
  if (!ReadAt(offset - static_cast<std::uint32_t>(kHead), page)) {
    Fail(SegmentStatus::kStoreFailed);
    return;
  }
  const std::span<const std::uint8_t> body = page.subspan(kHead);
  if (page[0] != kSegmentCharactersPage || page[1] != characterRows_ || LoadLe16(page, 2) != bytes ||
      core::Crc32(body) != LoadLe32(charactersEntry_, 4)) {
    Fail(SegmentStatus::kDamaged);
    return;
  }
  // The rows must be in the order of their numbers, and each must be a
  // valid row with at least one character in it.
  for (std::size_t i = 0; i < characterRows_; ++i) {
    const std::span<const std::uint8_t> row = body.subspan(i * kCharacterRowBytes, kCharacterRowBytes);
    const std::uint32_t number = LoadLe16(row, 0);
    const bool none = std::ranges::all_of(row.subspan(2), [](std::uint8_t byte) { return byte == 0; });
    if (number > kLastCharacterRow || none || (i > 0 && number <= LoadLe16(body, (i - 1) * kCharacterRowBytes))) {
      Fail(SegmentStatus::kDamaged);
      return;
    }
  }
  charactersInHand_ = characterRows_;
  Done(SegmentStatus::kOk);
}

bool SegmentReader::CharacterRowAt(std::size_t index, std::uint32_t& row,
                                   std::span<const std::uint8_t, kCharacterRowBits>& bits) const noexcept {
  if (index >= charactersInHand_) {
    return false;
  }
  const std::span<const std::uint8_t> bytes = page_.subspan(kHead + (index * kCharacterRowBytes), kCharacterRowBytes);
  row = LoadLe16(bytes, 0);
  bits = bytes.subspan(2).first<kCharacterRowBits>();
  return true;
}

SegmentStatus SegmentReader::ReadCharacters(CharacterSet& set) noexcept {
  if (BeginReadCharacters() == SegmentStatus::kOk) {
    while (Step()) {
    }
  }
  if (status_ != SegmentStatus::kOk) {
    return status_;
  }
  std::uint32_t row = 0;
  std::span<const std::uint8_t, kCharacterRowBits> bits = page_.first<kCharacterRowBits>();
  for (std::size_t i = 0; CharacterRowAt(i, row, bits); ++i) {
    set.AddRow(row, bits);
  }
  if (!charactersWhole_) {
    set.MarkNotWhole();
  }
  return status_;
}

bool SegmentReader::LoadEntry(bool anchors, std::size_t number, Entry& entry) noexcept {
  if (entriesCount_ == 0 || entriesAnchors_ != anchors || number < entriesFirst_ ||
      number >= entriesFirst_ + entriesCount_) {
    const std::size_t all = anchors ? anchorPages_ : indexPages_;
    const std::size_t count = std::min(kEntriesKept, all - number);
    const std::size_t at = kDirectoryHead + ((anchors ? indexPages_ : 0) + number) * kPageEntry;
    entriesCount_ = 0;
    if (!ReadAt(directoryOffset_ + static_cast<std::uint32_t>(at), std::span(entries_).first(count * kPageEntry))) {
      Fail(SegmentStatus::kStoreFailed);
      return false;
    }
    entriesAnchors_ = anchors;
    entriesFirst_ = number;
    entriesCount_ = count;
  }
  const std::span<const std::uint8_t> bytes =
      std::span(entries_).subspan((number - entriesFirst_) * kPageEntry, kPageEntry);
  entry.offset = LoadLe32(bytes, 0);
  entry.first = LoadLe32(bytes, 4);
  entry.bytes = LoadLe16(bytes, 4);
  entry.ids = LoadLe16(bytes, 6);
  entry.checksum = LoadLe32(bytes, 8);
  return true;
}

bool SegmentReader::LoadIndexPage(const Entry& entry, std::size_t number, std::size_t& records) noexcept {
  records = RecordsInPage(number);
  const std::span<std::uint8_t> page = page_.first(records * kIndexRecord);
  if (std::uint64_t{entry.offset} + page.size() > directoryOffset_) {
    Fail(SegmentStatus::kDamaged);
    return false;
  }
  if (!ReadAt(entry.offset, page)) {
    Fail(SegmentStatus::kStoreFailed);
    return false;
  }
  if (core::Crc32(page) != entry.checksum) {
    Fail(SegmentStatus::kDamaged);
    return false;
  }
  return true;
}

bool SegmentReader::RecordPlace(std::size_t number, std::size_t record, SegmentPlace& place) const noexcept {
  const std::span<const std::uint8_t> bytes = page_.subspan(record * kIndexRecord, kIndexRecord);
  place = SegmentPlace{};
  place.found = true;
  place.block = static_cast<std::uint32_t>((number * kSegmentBlocksInPage) + record);
  place.offset = LoadLe32(bytes, segment_format::kIndexAtOffset);
  place.charactersBefore = LoadLe32(bytes, segment_format::kIndexAtCharacters);
  place.source = LoadLe32(bytes, segment_format::kIndexAtSource);
  place.kind = bytes[segment_format::kIndexAtKind];
  place.breaking = LoadLe16(bytes, segment_format::kIndexAtBreaking);
  if (place.offset >= directoryOffset_) {
    place = SegmentPlace{};
    return false;
  }
  return true;
}

bool SegmentReader::PlaceFromRecord(std::size_t number, std::size_t record) noexcept {
  if (!RecordPlace(number, record, place_)) {
    Fail(SegmentStatus::kDamaged);
    return false;
  }
  return true;
}

bool SegmentReader::PlaceInHand(std::uint32_t block, SegmentPlace& place) const noexcept {
  place = SegmentPlace{};
  if (!open_ || job_ != Job::kNone || !indexInHand_ || block / kSegmentBlocksInPage != indexNumber_ ||
      block % kSegmentBlocksInPage >= indexRecords_) {
    return false;
  }
  return RecordPlace(indexNumber_, block % kSegmentBlocksInPage, place);
}

void SegmentReader::PlaceAtEnd() noexcept {
  place_ = SegmentPlace{};
  place_.found = true;
  place_.atEnd = true;
  place_.block = blocks_;
  place_.charactersBefore = characters_;
}

SegmentStatus SegmentReader::BeginFind(Job job) noexcept {
  if (!open_ || job_ != Job::kNone) {
    return SegmentStatus::kMisused;
  }
  job_ = job;
  status_ = SegmentStatus::kOk;
  place_ = SegmentPlace{};
  indexInHand_ = false;
  resolving_ = false;
  into_ = 0;
  return status_;
}

SegmentStatus SegmentReader::BeginFindBlock(std::uint32_t block) noexcept {
  if (const SegmentStatus status = BeginFind(Job::kFindBlock); status != SegmentStatus::kOk) {
    return status;
  }
  if (block >= IndexedBlocks()) {
    return Done(SegmentStatus::kOk);
  }
  target_ = block;
  number_ = block / kSegmentBlocksInPage;
  stage_ = Stage::kEntry;
  return status_;
}

SegmentStatus SegmentReader::BeginFindCharacters(std::uint32_t characters) noexcept {
  if (const SegmentStatus status = BeginFind(Job::kFindCharacters); status != SegmentStatus::kOk) {
    return status;
  }
  if (characters >= characters_ || indexPages_ == 0) {
    PlaceAtEnd();
    return Done(SegmentStatus::kOk);
  }
  target_ = characters;
  stage_ = Stage::kEntries;
  return status_;
}

SegmentStatus SegmentReader::BeginFindSource(std::uint32_t source) noexcept {
  if (const SegmentStatus status = BeginFind(Job::kFindSource); status != SegmentStatus::kOk) {
    return status;
  }
  if (indexPages_ == 0) {
    return Done(SegmentStatus::kOk);
  }
  target_ = source;
  low_ = 0;
  high_ = indexPages_;
  stage_ = Stage::kEntry;
  return status_;
}

SegmentStatus SegmentReader::BeginFindAnchor(std::string_view name) noexcept {
  if (const SegmentStatus status = BeginFind(Job::kFindAnchor); status != SegmentStatus::kOk) {
    return status;
  }
  if (anchorPages_ == 0 || name.empty() || name.size() > kSegmentMostName) {
    return Done(SegmentStatus::kOk);
  }
  name_ = name;
  number_ = 0;
  stage_ = Stage::kEntry;
  return status_;
}

SegmentStatus SegmentReader::FindBlock(std::uint32_t block) noexcept {
  if (const SegmentStatus status = BeginFindBlock(block); status != SegmentStatus::kOk) {
    return status;
  }
  while (Step()) {
  }
  return status_;
}

SegmentStatus SegmentReader::FindCharacters(std::uint32_t characters) noexcept {
  if (const SegmentStatus status = BeginFindCharacters(characters); status != SegmentStatus::kOk) {
    return status;
  }
  while (Step()) {
  }
  return status_;
}

SegmentStatus SegmentReader::FindSource(std::uint32_t source) noexcept {
  if (const SegmentStatus status = BeginFindSource(source); status != SegmentStatus::kOk) {
    return status;
  }
  while (Step()) {
  }
  return status_;
}

SegmentStatus SegmentReader::FindAnchor(std::string_view name) noexcept {
  if (const SegmentStatus status = BeginFindAnchor(name); status != SegmentStatus::kOk) {
    return status;
  }
  while (Step()) {
  }
  return status_;
}

SegmentStatus SegmentReader::BeginReadAnchors(std::size_t page) noexcept {
  if (const SegmentStatus status = BeginFind(Job::kReadAnchors); status != SegmentStatus::kOk) {
    return status;
  }
  if (page >= anchorPages_) {
    return Done(SegmentStatus::kMisused);
  }
  number_ = page;
  stage_ = Stage::kEntry;
  return status_;
}

bool SegmentReader::NextAnchor(SegmentAnchor& anchor) noexcept {
  if (!open_ || job_ != Job::kNone || anchorsAt_ >= anchorsBytes_) {
    return false;
  }
  // SearchAnchorPage() checked the page when it read it: every id is whole.
  const std::span<const std::uint8_t> page = page_.first(anchorsBytes_);
  const std::size_t length = page[anchorsAt_];
  anchor.name = core::TextOf(page.subspan(anchorsAt_ + 1, length));
  anchor.block = LoadLe16(page, anchorsAt_ + 1 + length);
  anchor.into = LoadLe32(page, anchorsAt_ + 3 + length);
  anchorsAt_ += length + kAnchorOther;
  return true;
}

void SegmentReader::StepFind() noexcept {
  const bool anchors = job_ == Job::kReadAnchors || (job_ == Job::kFindAnchor && !resolving_);
  if (stage_ == Stage::kEntries) {
    // Reads every index page's entry, to choose the page by the characters
    // before it.
    const std::span<std::uint8_t> entries = page_.first(indexPages_ * kPageEntry);
    if (!ReadAt(directoryOffset_ + static_cast<std::uint32_t>(kDirectoryHead), entries)) {
      Fail(SegmentStatus::kStoreFailed);
      return;
    }
    number_ = LastAtOrBefore(entries, indexPages_, kPageEntry, 4, target_);
    entry_.offset = LoadLe32(entries, number_ * kPageEntry);
    entry_.first = LoadLe32(entries, (number_ * kPageEntry) + 4);
    entry_.checksum = LoadLe32(entries, (number_ * kPageEntry) + 8);
    stage_ = Stage::kPage;
    return;
  }
  if (stage_ == Stage::kEntry) {
    if (job_ == Job::kFindSource) {
      number_ = high_ - low_ > 1 ? (low_ + high_) / 2 : low_;
    }
    if (LoadEntry(anchors, number_, entry_)) {
      stage_ = Stage::kPage;
    }
    return;
  }
  if (anchors) {
    SearchAnchorPage();
    return;
  }
  std::size_t records = 0;
  if (!LoadIndexPage(entry_, number_, records)) {
    return;
  }
  std::size_t record = 0;
  if (job_ == Job::kFindSource) {
    if (high_ - low_ > 1) {
      // The pages are in the document's order, so this page's first block
      // shows which side of the page the place is on.
      if (LoadLe32(page_, segment_format::kIndexAtSource) <= target_) {
        low_ = number_;
      } else {
        high_ = number_;
      }
      if (high_ - low_ > 1 || low_ != number_) {
        stage_ = Stage::kEntry;
        return;
      }
    }
    record = LastAtOrBefore(page_, records, kIndexRecord, segment_format::kIndexAtSource, target_);
  } else if (job_ == Job::kFindCharacters) {
    record = LastAtOrBefore(page_, records, kIndexRecord, segment_format::kIndexAtCharacters, target_);
  } else {
    record = target_ % kSegmentBlocksInPage;
    if (record >= records) {
      Fail(SegmentStatus::kDamaged);
      return;
    }
  }
  if (!PlaceFromRecord(number_, record)) {
    return;
  }
  if (job_ == Job::kFindCharacters) {
    place_.into = target_ >= place_.charactersBefore ? target_ - place_.charactersBefore : 0;
  } else {
    place_.into = into_;
  }
  indexInHand_ = true;
  indexNumber_ = number_;
  indexRecords_ = records;
  Done(SegmentStatus::kOk);
}

void SegmentReader::SearchAnchorPage() noexcept {
  if (entry_.bytes > kPage || std::uint64_t{entry_.offset} + entry_.bytes > directoryOffset_) {
    Fail(SegmentStatus::kDamaged);
    return;
  }
  const std::span<std::uint8_t> page = page_.first(entry_.bytes);
  if (!ReadAt(entry_.offset, page)) {
    Fail(SegmentStatus::kStoreFailed);
    return;
  }
  if (core::Crc32(page) != entry_.checksum) {
    Fail(SegmentStatus::kDamaged);
    return;
  }
  // Checks that every id of the page is whole and in a block that exists,
  // and finds the first id with the name looked for, if there is one.
  std::size_t ids = 0;
  bool found = false;
  std::uint32_t block = 0;
  for (std::size_t at = 0; at < page.size(); ++ids) {
    const std::size_t length = page[at];
    if (length == 0 || at + length + kAnchorOther > page.size() ||
        (LoadLe16(page, at + 1 + length) != blocks_ && LoadLe16(page, at + 1 + length) >= IndexedBlocks())) {
      Fail(SegmentStatus::kDamaged);
      return;
    }
    if (!found && job_ == Job::kFindAnchor && name_ == core::TextOf(page.subspan(at + 1, length))) {
      found = true;
      block = LoadLe16(page, at + 1 + length);
      into_ = LoadLe32(page, at + 3 + length);
    }
    at += length + kAnchorOther;
  }
  if (ids != entry_.ids) {
    Fail(SegmentStatus::kDamaged);
    return;
  }
  if (job_ == Job::kReadAnchors) {
    anchorsBytes_ = page.size();
    anchorsAt_ = 0;
    Done(SegmentStatus::kOk);
    return;
  }
  if (found) {
    if (block == blocks_) {
      PlaceAtEnd();
      Done(SegmentStatus::kOk);
      return;
    }
    // Looks up the block's record in the index, to find where it is.
    resolving_ = true;
    target_ = block;
    number_ = block / kSegmentBlocksInPage;
    stage_ = Stage::kEntry;
    return;
  }
  ++number_;
  if (number_ == anchorPages_) {
    Done(SegmentStatus::kOk);  // The chapter has no such id.
    return;
  }
  stage_ = Stage::kEntry;
}

SegmentStatus SegmentReader::Seek(const SegmentPlace& place) noexcept {
  if (!open_ || job_ != Job::kNone || !place.found || place.atEnd || place.offset >= directoryOffset_) {
    return SegmentStatus::kMisused;
  }
  position_ = place.offset;
  blockIndex_ = place.block;
  charactersBefore_ = place.charactersBefore;
  inBlock_ = false;
  anchorPageBytes_ = 0;
  return SegmentStatus::kOk;
}

SegmentStatus SegmentReader::SeekStart() noexcept {
  if (!open_ || job_ != Job::kNone) {
    return SegmentStatus::kMisused;
  }
  position_ = 0;
  blockIndex_ = 0;
  charactersBefore_ = 0;
  inBlock_ = false;
  anchorPageBytes_ = 0;
  return SegmentStatus::kOk;
}

SegmentStatus SegmentReader::ReadBlock(SegmentBlock& block) noexcept {
  if (!open_ || job_ != Job::kNone || inBlock_) {
    return SegmentStatus::kMisused;
  }
  anchorsBytes_ = 0;
  charactersInHand_ = 0;
  if (blockIndex_ >= blocks_) {
    return SegmentStatus::kEnd;
  }
  if (anchorPageBytes_ != 0) {
    return PassAnchorPage();
  }
  // The directory records another block, so its head must be here.
  std::array<std::uint8_t, kHead> head{};
  if (std::uint64_t{position_} + kHead > directoryOffset_) {
    return SegmentStatus::kDamaged;
  }
  if (!ReadAt(position_, head)) {
    return SegmentStatus::kStoreFailed;
  }
  const std::uint8_t kind = head[0];
  const std::size_t length = LoadLe16(head, 2);
  if (std::uint64_t{position_} + kHead + length > directoryOffset_) {
    return SegmentStatus::kDamaged;
  }
  if (IsPage(kind)) {
    return PassPage(head);
  }
  if (kind == 0 || kind >= kSegmentIndexPage || length > kBlockStyleMostBytes) {
    return SegmentStatus::kDamaged;
  }
  const std::span<std::uint8_t> record = page_.first(length);
  if (!ReadAt(position_ + static_cast<std::uint32_t>(kHead), record)) {
    return SegmentStatus::kStoreFailed;
  }
  if (!LoadBlockStyle(record, block.style)) {
    return SegmentStatus::kDamaged;
  }
  block.kind = kind;
  block.level = head[1];
  block.index = blockIndex_;
  block.offset = position_;
  block.charactersBefore = charactersBefore_;
  blockChecksum_ = core::Crc32(record, core::Crc32(head));
  blockCharacters_ = 0;
  position_ += static_cast<std::uint32_t>(kHead + length);
  inBlock_ = true;
  return SegmentStatus::kOk;
}

SegmentStatus SegmentReader::PassPage(std::span<const std::uint8_t, kHead> head) noexcept {
  const std::size_t length = LoadLe16(head, 2);
  bool sound = false;
  switch (head[0]) {
    case kSegmentIndexPage:
      // After every 256 blocks, so it is full where another block follows it.
      sound = !inBlock_ && length == kSegmentBlocksInPage * kIndexRecord;
      break;
    case kSegmentColumnsPage: {
      if (inBlock_ || tables_ == 0 || !IsColumnsHead(head)) {
        break;
      }
      // The count and the length can both be wrong. The tables' entries are
      // in page order and give the offset and checksum of the columns alone.
      const std::uint32_t begin = position_ + static_cast<std::uint32_t>(kHead);
      const auto entries = std::span(tableEntries_).first(tables_ * kTableEntry);
      const std::size_t number = LastAtOrBefore(entries, tables_, kTableEntry, 4, begin);
      const auto entry = entries.subspan(number * kTableEntry, kTableEntry);
      if (LoadLe32(entry, 4) != begin) {
        break;
      }
      const auto body = page_.first(length);
      if (!ReadAt(begin, body)) {
        return SegmentStatus::kStoreFailed;
      }
      sound = core::Crc32(body) == LoadLe32(entry, 8);
      break;
    }
    case kSegmentAnchorPage:
      // As long as its ids are, which only the directory records. The next call
      // reads that, so that no call requests more than it may.
      if (length != 0 && anchorPages_ != 0) {
        anchorPageBytes_ = static_cast<std::uint32_t>(length);
        return SegmentStatus::kMore;
      }
      break;
    default:  // The page of characters, which comes after every block.
      break;
  }
  if (!sound) {
    inBlock_ = false;
    return SegmentStatus::kDamaged;
  }
  position_ += static_cast<std::uint32_t>(kHead + length);
  return SegmentStatus::kMore;
}

SegmentStatus SegmentReader::PassAnchorPage() noexcept {
  static_assert(kSegmentAnchorPages * kPageEntry <= kPage);
  const std::uint32_t begin = position_ + static_cast<std::uint32_t>(kHead);
  const std::span<std::uint8_t> entries = page_.first(anchorPages_ * kPageEntry);
  const std::size_t at = kDirectoryHead + (indexPages_ * kPageEntry);
  if (!ReadAt(directoryOffset_ + static_cast<std::uint32_t>(at), entries)) {
    return SegmentStatus::kStoreFailed;
  }
  // The entries are in the order in which the pages lie in the segment.
  const std::size_t number = LastAtOrBefore(entries, anchorPages_, kPageEntry, 0, begin);
  if (LoadLe32(entries, number * kPageEntry) != begin ||
      LoadLe16(entries, (number * kPageEntry) + 4) != anchorPageBytes_) {
    inBlock_ = false;
    return SegmentStatus::kDamaged;
  }
  position_ = begin + anchorPageBytes_;
  anchorPageBytes_ = 0;
  return SegmentStatus::kMore;
}

SegmentStatus SegmentReader::PeekEnd(bool& ends) noexcept {
  std::string_view empty;
  return GatherText(empty, ends);
}

SegmentStatus SegmentReader::GatherText(std::string_view& text, bool& ends) noexcept {
  ends = false;
  if (!open_ || job_ != Job::kNone || !inBlock_) {
    return SegmentStatus::kMisused;
  }
  if (anchorPageBytes_ != 0) {
    return SegmentStatus::kOk;
  }
  std::array<std::uint8_t, kHead> head{};
  if (std::uint64_t{position_} + kHead > directoryOffset_) {
    return SegmentStatus::kDamaged;
  }
  if (!ReadAt(position_, head)) {
    return SegmentStatus::kStoreFailed;
  }
  if (!text.empty() && head[0] == std::to_underlying(ItemKind::kText)) {
    if (text.data() != core::TextOf(page_).data() || text.size() > kSegmentMostText) {
      return SegmentStatus::kMisused;
    }
    const auto length = LoadLe16(head, 2);
    if (length != 0 && length <= kSegmentMostText - text.size()) {
      const auto status = ReadText(head, text);
      return status == SegmentStatus::kOk ? SegmentStatus::kMore : status;
    }
  }
  ends = head[0] == std::to_underlying(ItemKind::kEnd) && head[1] == 0 &&
         LoadLe16(head, 2) == segment_format::kEndBytes &&
         std::uint64_t{position_} + kHead + segment_format::kEndBytes <= directoryOffset_;
  return SegmentStatus::kOk;
}

SegmentStatus SegmentReader::ReadText(std::span<const std::uint8_t, 4> head, std::string_view& text) noexcept {
  const auto length = LoadLe16(head, 2);
  if (std::uint64_t{position_} + kHead + length > directoryOffset_ ||
      length > kSegmentMostBlockCharacters - blockCharacters_) {
    inBlock_ = false;
    return SegmentStatus::kDamaged;
  }
  const auto bytes = page_.subspan(text.size(), length);
  if (!ReadAt(position_ + static_cast<std::uint32_t>(kHead), bytes)) {
    return SegmentStatus::kStoreFailed;
  }
  position_ += static_cast<std::uint32_t>(kHead + length);
  blockChecksum_ = core::Crc32(bytes, core::Crc32(head, blockChecksum_));
  blockCharacters_ += length;
  text = core::TextOf(page_.first(text.size() + length));
  return SegmentStatus::kOk;
}

SegmentStatus SegmentReader::NextItem(SegmentItem& item) noexcept {
  if (!open_ || job_ != Job::kNone || !inBlock_) {
    return SegmentStatus::kMisused;
  }
  anchorsBytes_ = 0;
  charactersInHand_ = 0;
  if (anchorPageBytes_ != 0) {
    return PassAnchorPage();
  }
  std::array<std::uint8_t, kHead> head{};
  if (std::uint64_t{position_} + kHead > directoryOffset_) {
    inBlock_ = false;
    return SegmentStatus::kDamaged;
  }
  if (!ReadAt(position_, head)) {
    return SegmentStatus::kStoreFailed;
  }
  const std::uint8_t kind = head[0];
  const std::size_t length = LoadLe16(head, 2);
  if (std::uint64_t{position_} + kHead + length > directoryOffset_) {
    inBlock_ = false;
    return SegmentStatus::kDamaged;
  }
  if (IsPage(kind)) {
    return PassPage(head);
  }
  if (kind == 0 || kind >= kSegmentIndexPage || length > kSegmentMostItem) {
    inBlock_ = false;
    return SegmentStatus::kDamaged;
  }
  if (kind == std::to_underlying(ItemKind::kText)) {
    item = SegmentItem{};
    item.kind = ItemKind::kText;
    return ReadText(head, item.text);
  }
  const std::span<std::uint8_t> bytes = page_.first(length);
  if (!ReadAt(position_ + static_cast<std::uint32_t>(kHead), bytes)) {
    return SegmentStatus::kStoreFailed;
  }
  position_ += static_cast<std::uint32_t>(kHead + length);
  item = SegmentItem{};
  bool sound = true;
  if (kind == std::to_underlying(ItemKind::kEnd)) {
    // The block's characters, and the checksum of all the block's bytes
    // before the checksum itself.
    inBlock_ = false;
    if (length != segment_format::kEndBytes || (head[1] != 0 && head[1] != kEndCarriedOn)) {
      return SegmentStatus::kDamaged;
    }
    const std::uint32_t characters = LoadLe32(bytes, 0);
    const std::uint32_t checksum = core::Crc32(bytes.first(4), core::Crc32(head, blockChecksum_));
    if (checksum != LoadLe32(bytes, 4) || characters != (blockCharacters_ == 0 ? 1U : blockCharacters_)) {
      return SegmentStatus::kDamaged;
    }
    item.kind = ItemKind::kEnd;
    item.characters = characters;
    item.carriedOn = head[1] == kEndCarriedOn;
    ++blockIndex_;
    charactersBefore_ += characters;
    return SegmentStatus::kOk;
  }
  blockChecksum_ = core::Crc32(bytes, core::Crc32(head, blockChecksum_));
  switch (kind) {
    case std::to_underlying(ItemKind::kStyle):
      item.kind = ItemKind::kStyle;
      sound = length == segment_format::kStyleBytes || length == segment_format::kNamedStyleBytes;
      if (sound) {
        item.style.bits = LoadLe16(bytes, 0);
        item.style.fromBook = LoadLe16(bytes, 2);
        item.style.familyClass = bytes[4] & kFamilyClassBits;
        item.style.familyFromBook = (bytes[4] & kFamilyFromBook) != 0;
        item.style.familyKey =
            length == segment_format::kNamedStyleBytes ? LoadLe32(bytes, segment_format::kStyleBytes) : 0;
        item.style.language = bytes[5];
        item.style.size = LoadLe16(bytes, 6);
        item.style.letterSpacing = static_cast<std::int16_t>(LoadLe16(bytes, 8));
        sound = item.style.language <= languages_;
      }
      break;
    case std::to_underlying(ItemKind::kLinkStart):
      item.kind = ItemKind::kLinkStart;
      sound = length >= segment_format::kLinkBytes && length == segment_format::kLinkBytes + bytes[2] &&
              head[1] <= std::to_underlying(LinkKind::kBacklink);
      if (sound) {
        item.link = static_cast<LinkKind>(head[1]);
        item.chapter = LoadLe16(bytes, 0);
        item.text = core::TextOf(bytes.subspan(segment_format::kLinkBytes));
      }
      break;
    case std::to_underlying(ItemKind::kLinkEnd):
      item.kind = ItemKind::kLinkEnd;
      sound = length == 0;
      break;
    case std::to_underlying(ItemKind::kPicture):
      item.kind = ItemKind::kPicture;
      sound = length >= segment_format::kPictureBytes && length <= segment_format::kPictureBytes + kSegmentMostName;
      if (sound) {
        item.picture = LoadLe16(bytes, 0);
        item.pictureBits = LoadLe16(bytes, 2);
        item.width = LengthAt(bytes, 4);
        item.height = LengthAt(bytes, 10);
        item.text = core::TextOf(bytes.subspan(segment_format::kPictureBytes));
        ++blockCharacters_;
      }
      break;
    default:
      // A kind that SegmentReader does not know: the item is part of the
      // block, and SegmentReader does not interpret it.
      ++unknownItems_;
      return SegmentStatus::kMore;
  }
  // A block with more characters than the writer puts in any block is
  // damaged, so that reading it never costs more than a valid block may cost.
  if (!sound || blockCharacters_ > kSegmentMostBlockCharacters) {
    inBlock_ = false;
    return SegmentStatus::kDamaged;
  }
  return SegmentStatus::kOk;
}

}  // namespace bn::epub
