#include "epub/bundle.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <span>
#include <string_view>
#include <utility>

#include "core/checksum.h"
#include "core/endian.h"
#include "core/text.h"
#include "epub/trace_ids.h"

namespace bn::epub {

namespace {

using core::LoadLe16;
using core::LoadLe32;
using core::StoreLe16;
using core::StoreLe32;

constexpr std::uint32_t kPage = 4096;
constexpr std::uint32_t kSector = 512;
constexpr std::uint32_t kChapterBytes = 88;
constexpr std::uint32_t kFileBytes = 24;
constexpr std::uint64_t kMostBytes = std::numeric_limits<std::uint32_t>::max();

// The header page: the offset of each field in it.
constexpr std::array<std::uint8_t, 4> kMagic = {'B', 'N', 'B', 'K'};
constexpr std::size_t kAtFormat = 4;
constexpr std::size_t kAtTextRules = 6;
constexpr std::size_t kAtImporter = 8;
constexpr std::size_t kAtEpubBytes = 12;
constexpr std::size_t kAtEpubModified = 16;
constexpr std::size_t kAtEpubDirectory = 20;
constexpr std::size_t kAtPackage = 24;
constexpr std::size_t kAtDocuments = 28;
constexpr std::size_t kAtPictures = 30;
constexpr std::size_t kAtContents = 32;
constexpr std::size_t kAtAmiss = 34;
constexpr std::size_t kAtSlotOffset = 36;
constexpr std::size_t kAtSlotBytes = 40;
constexpr std::size_t kAtDataBegin = 44;
constexpr std::size_t kAtTables = 48;  // Twelve bytes each: offset, length, checksum.
constexpr std::size_t kAtMadeBy = 108;
constexpr std::size_t kAtHeaderChecksum = 4092;

// A slot: the offset of each field in it. Its checksum is the last four of
// the bytes it uses.
constexpr std::array<std::uint8_t, 4> kSlotMagic = {'B', 'N', 'S', 'L'};
constexpr std::uint32_t kSlotAtSequence = 4;
constexpr std::uint32_t kSlotAtUsed = 8;
constexpr std::uint32_t kSlotAtDataEnd = 12;
constexpr std::uint32_t kSlotAtRecords = 16;
constexpr std::uint32_t kSlotAtRecordBytes = 18;
constexpr std::uint32_t kSlotAtFirstRecord = 20;

// The sequence numbers of the two slots of a new bundle: the first slot is
// the one in force.
constexpr std::array<std::uint32_t, 2> kFirstSequences = {2, 1};

// What a commit pads a segment with: less than a sector of zeros.
constexpr std::array<std::uint8_t, kSector> kZeros{};

std::uint64_t RoundUp(std::uint64_t value, std::uint64_t to) noexcept { return ((value + to - 1) / to) * to; }

// How many of a slot's bytes a book of `documents` documents uses.
std::uint32_t SlotUsed(std::size_t documents) noexcept {
  return static_cast<std::uint32_t>(kBundleSlotOtherBytes + (documents * kBundleChapterBytes));
}

// The code reads and writes a slot a page at a time: `page` holds the
// slot's bytes from `start` bytes into it. These three functions work on
// the part of some range of the slot that the page holds.

// Copies `bytes`, which belong `at` bytes into the slot, over the part of
// them that the page holds.
void PutIn(std::span<std::uint8_t> page, std::uint32_t start, std::uint32_t at,
           std::span<const std::uint8_t> bytes) noexcept {
  const std::uint64_t from = std::max<std::uint64_t>(at, start);
  const std::uint64_t to =
      std::min<std::uint64_t>(std::uint64_t{at} + bytes.size(), std::uint64_t{start} + page.size());
  if (from < to) {
    const std::span<const std::uint8_t> part =
        bytes.subspan(static_cast<std::size_t>(from - at), static_cast<std::size_t>(to - from));
    std::ranges::copy(part, page.begin() + static_cast<std::ptrdiff_t>(from - start));
  }
}

// The part of the slot's bytes from `at` up to `end` that the page holds.
std::span<const std::uint8_t> PartOf(std::span<const std::uint8_t> page, std::uint32_t start, std::uint32_t at,
                                     std::uint32_t end) noexcept {
  const std::uint64_t from = std::max<std::uint64_t>(at, start);
  const std::uint64_t to = std::min<std::uint64_t>(end, std::uint64_t{start} + page.size());
  return from < to ? page.subspan(static_cast<std::size_t>(from - start), static_cast<std::size_t>(to - from))
                   : std::span<const std::uint8_t>{};
}

// Adds to a checksum the part of the page that the slot's checksum
// covers: all the bytes the slot uses except the last four.
std::uint32_t Sum(std::span<const std::uint8_t> page, std::uint32_t start, std::uint32_t used,
                  std::uint32_t checksum) noexcept {
  return core::Crc32(PartOf(page, start, 0, used - 4), checksum);
}

// Puts zeros in the part of a page of a slot after the bytes the slot uses,
// and the slot's checksum in its place, if any of it falls on this page.
void PadSlotPage(std::span<std::uint8_t> page, std::uint32_t start, std::uint32_t used,
                 std::uint32_t checksum) noexcept {
  if (std::uint64_t{start} + page.size() > used) {
    const std::size_t from = used > start ? used - start : 0;
    std::fill(page.begin() + static_cast<std::ptrdiff_t>(from), page.end(), std::uint8_t{0});
  }
  std::array<std::uint8_t, 4> stored{};
  core::StoreLe32(stored, checksum);
  PutIn(page, start, used - 4, stored);
}

// Finishes a page of a slot that is being written: zeros after the bytes
// the slot uses, the bytes before the slot's checksum added to `checksum`,
// and the checksum stored in its place, if any of it falls on this page.
// By the page that holds the checksum, every byte that the checksum covers
// has been added, so `checksum` is complete by then.
void FinishSlotPage(std::span<std::uint8_t> page, std::uint32_t start, std::uint32_t used,
                    std::uint32_t& checksum) noexcept {
  checksum = Sum(page, start, used, checksum);
  PadSlotPage(page, start, used, checksum);
}

// The checksum of the bytes of a slot that its checksum covers, `covered` of
// them, once the four-byte number at `at` changes by `difference` (its old
// value XOR its new one).
std::uint32_t ChangeNumber(std::uint32_t checksum, std::uint32_t at, std::uint32_t difference,
                           std::uint32_t covered) noexcept {
  std::array<std::uint8_t, 4> bytes{};
  core::StoreLe32(bytes, difference);
  return core::Crc32Change(checksum, bytes, covered - (at + 4));
}

}  // namespace

const char* BundleStatusName(BundleStatus status) noexcept {
  switch (status) {
    case BundleStatus::kOk:
      return "ok";
    case BundleStatus::kNotBundle:
      return "not a bundle";
    case BundleStatus::kOtherVersion:
      return "unsupported version";
    case BundleStatus::kDamaged:
      return "damaged";
    case BundleStatus::kStoreFailed:
      return "store failed";
    case BundleStatus::kTooBig:
      return "too big";
    case BundleStatus::kMisused:
      return "misused";
  }
  return "?";
}

const char* BundleTableName(BundleTable table) noexcept {
  switch (table) {
    case BundleTable::kStrings:
      return "strings";
    case BundleTable::kSpine:
      return "spine";
    case BundleTable::kPictures:
      return "pictures";
    case BundleTable::kContents:
      return "contents";
    case BundleTable::kPaths:
      return "paths";
  }
  return "?";
}

const char* ChapterStateName(ChapterState state) noexcept {
  switch (state) {
    case ChapterState::kNotImported:
      return "not imported";
    case ChapterState::kWhole:
      return "whole";
    case ChapterState::kCutShort:
      return "cut short";
    case ChapterState::kNotDocument:
      return "no document";
    case ChapterState::kRefused:
      return "refused";
    case ChapterState::kStarted:
      return "started";
  }
  return "?";
}

void StoreBundleFile(const BundleFile& file, std::span<std::uint8_t, kBundleFileBytes> out) noexcept {
  const std::span<std::uint8_t> bytes = out;
  StoreLe32(bytes, 0, file.entry.headerOffset);
  StoreLe32(bytes, 4, file.entry.compressedSize);
  StoreLe32(bytes, 8, file.entry.size);
  StoreLe32(bytes, 12, file.entry.crc32);
  StoreLe16(bytes, 16, file.entry.method);
  StoreLe16(bytes, 18, file.entry.flags);
  StoreLe16(bytes, 20, file.entry.nameLength);
  bytes[22] = file.kind;
  bytes[23] = file.flags;
}

BundleFile LoadBundleFile(std::span<const std::uint8_t, kBundleFileBytes> in) noexcept {
  const std::span<const std::uint8_t> bytes = in;
  BundleFile file;
  file.entry.headerOffset = LoadLe32(bytes, 0);
  file.entry.compressedSize = LoadLe32(bytes, 4);
  file.entry.size = LoadLe32(bytes, 8);
  file.entry.crc32 = LoadLe32(bytes, 12);
  file.entry.method = LoadLe16(bytes, 16);
  file.entry.flags = LoadLe16(bytes, 18);
  file.entry.nameLength = LoadLe16(bytes, 20);
  file.kind = bytes[22];
  file.flags = bytes[23];
  return file;
}

void StoreBundleChapter(const BundleChapter& chapter, std::span<std::uint8_t, kBundleChapterBytes> out) noexcept {
  const std::span<std::uint8_t> bytes = out;
  bytes[0] = std::to_underlying(chapter.state);
  bytes[1] = chapter.reason;
  StoreLe16(bytes, 2, chapter.leftOut);
  StoreLe32(bytes, 4, chapter.segmentOffset);
  StoreLe32(bytes, 8, chapter.segmentBytes);
  StoreLe32(bytes, 12, chapter.directoryOffset);
  StoreLe32(bytes, 16, chapter.directoryBytes);
  StoreLe32(bytes, 20, chapter.directoryChecksum);
  StoreLe32(bytes, 24, chapter.blocks);
  StoreLe32(bytes, 28, chapter.characters);
  for (std::size_t i = 0; i < kBundleClasses; ++i) {
    StoreLe32(bytes, 32 + (i * 4), chapter.classCharacters[i]);
  }
  std::ranges::copy(chapter.characterRows, bytes.begin() + 56);
}

bool LoadBundleChapter(std::span<const std::uint8_t, kBundleChapterBytes> in, BundleChapter& chapter) noexcept {
  const std::span<const std::uint8_t> bytes = in;
  if (bytes[0] > std::to_underlying(ChapterState::kStarted)) {
    return false;
  }
  chapter.state = static_cast<ChapterState>(bytes[0]);
  chapter.reason = bytes[1];
  chapter.leftOut = LoadLe16(bytes, 2);
  chapter.segmentOffset = LoadLe32(bytes, 4);
  chapter.segmentBytes = LoadLe32(bytes, 8);
  chapter.directoryOffset = LoadLe32(bytes, 12);
  chapter.directoryBytes = LoadLe32(bytes, 16);
  chapter.directoryChecksum = LoadLe32(bytes, 20);
  chapter.blocks = LoadLe32(bytes, 24);
  chapter.characters = LoadLe32(bytes, 28);
  for (std::size_t i = 0; i < kBundleClasses; ++i) {
    chapter.classCharacters[i] = LoadLe32(bytes, 32 + (i * 4));
  }
  const std::span<const std::uint8_t> rows = bytes.subspan(56, chapter.characterRows.size());
  std::ranges::copy(rows, chapter.characterRows.begin());
  return true;
}

std::uint32_t BundleSlotBytes(std::size_t documents) noexcept {
  return static_cast<std::uint32_t>(RoundUp(SlotUsed(std::min(documents, kBundleMostOfEach)), kPage));
}

// ---- Making a bundle ----

BundleMaker::BundleMaker(std::span<std::uint8_t> page) noexcept : page_(page) {}

BundleStatus BundleMaker::Fail(BundleStatus status) noexcept {
  status_ = status;
  stage_ = Stage::kIdle;
  return status;
}

bool BundleMaker::WritePage(std::uint32_t offset) noexcept {
  if (!file_->Seek(offset) || !file_->Write(page_)) {
    Fail(BundleStatus::kStoreFailed);
    return false;
  }
  return true;
}

BundleStatus BundleMaker::Begin(core::BlockFile& file) noexcept {
  stage_ = Stage::kIdle;
  status_ = BundleStatus::kMisused;
  if (page_.size() != kPage || !file.IsOpen() || file.Size() != 0) {
    return status_;
  }
  file_ = &file;
  book_ = {};
  tablesBegun_ = 0;
  tableOffset_.fill(0);
  tableBytes_.fill(0);
  tableChecksum_.fill(0);
  filled_ = 0;
  // For now, zeros fill the header page's place. BundleMaker writes the
  // header page last, over them, so that the file is not a bundle until
  // everything else is in it.
  std::ranges::fill(page_, std::uint8_t{0});
  status_ = BundleStatus::kOk;
  if (!WritePage(0)) {
    return status_;
  }
  pageOffset_ = kPage;
  stage_ = Stage::kTables;
  return status_;
}

BundleStatus BundleMaker::BeginTable(BundleTable table) noexcept {
  if (stage_ != Stage::kTables || std::size_t{std::to_underlying(table)} != tablesBegun_) {
    return BundleStatus::kMisused;
  }
  tableOffset_[tablesBegun_] = pageOffset_ + static_cast<std::uint32_t>(filled_);
  ++tablesBegun_;
  return BundleStatus::kOk;
}

BundleStatus BundleMaker::Write(std::span<const std::uint8_t> bytes) noexcept {
  if (stage_ != Stage::kTables || tablesBegun_ == 0) {
    return BundleStatus::kMisused;
  }
  const std::size_t table = tablesBegun_ - 1;
  // The tables, the slots after them and a segment have to fit in a file.
  if (std::uint64_t{pageOffset_} + filled_ + bytes.size() > kMostBytes / 2) {
    return Fail(BundleStatus::kTooBig);
  }
  tableChecksum_[table] = core::Crc32(bytes, tableChecksum_[table]);
  tableBytes_[table] += static_cast<std::uint32_t>(bytes.size());
  while (!bytes.empty()) {
    const std::size_t count = std::min(bytes.size(), page_.size() - filled_);
    std::copy(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(count),
              page_.begin() + static_cast<std::ptrdiff_t>(filled_));
    filled_ += count;
    bytes = bytes.subspan(count);
    if (filled_ == page_.size()) {
      if (!WritePage(pageOffset_)) {
        return status_;
      }
      pageOffset_ += kPage;
      filled_ = 0;
    }
  }
  return BundleStatus::kOk;
}

BundleStatus BundleMaker::WriteFile(const BundleFile& file) noexcept {
  std::array<std::uint8_t, kBundleFileBytes> record{};
  StoreBundleFile(file, record);
  return Write(record);
}

BundleStatus BundleMaker::Finish(const BundleBook& book) noexcept {
  if (stage_ != Stage::kTables || tablesBegun_ != kBundleTables ||
      tableBytes_[std::to_underlying(BundleTable::kSpine)] != book.documents * kFileBytes ||
      tableBytes_[std::to_underlying(BundleTable::kPictures)] != book.pictures * kFileBytes ||
      tableBytes_[std::to_underlying(BundleTable::kPaths)] != BundlePathsBytes(book.documents, book.pictures)) {
    return BundleStatus::kMisused;
  }
  book_ = book;
  if (filled_ != 0) {
    std::fill(page_.begin() + static_cast<std::ptrdiff_t>(filled_), page_.end(), std::uint8_t{0});
    if (!WritePage(pageOffset_)) {
      return status_;
    }
    pageOffset_ += kPage;
    filled_ = 0;
  }
  slotOffset_ = pageOffset_;
  slotBytes_ = BundleSlotBytes(book_.documents);
  slotUsed_ = SlotUsed(book_.documents);
  if (std::uint64_t{slotOffset_} + (std::uint64_t{slotBytes_} * 2) > kMostBytes / 2) {
    return Fail(BundleStatus::kTooBig);
  }
  slot_ = 0;
  slotDone_ = 0;
  slotChecksum_ = 0;
  stage_ = Stage::kSlots;
  return BundleStatus::kOk;
}

void BundleMaker::FillSlotPage() noexcept {
  // A slot of a new bundle holds nothing but its first twenty bytes and its
  // checksum: a record of zeros is a chapter not imported.
  std::ranges::fill(page_, std::uint8_t{0});
  std::array<std::uint8_t, kSlotAtFirstRecord> first{};
  const std::span<std::uint8_t> bytes = first;
  std::ranges::copy(kSlotMagic, first.begin());
  StoreLe32(bytes, kSlotAtSequence, kFirstSequences[slot_]);
  StoreLe32(bytes, kSlotAtUsed, slotUsed_);
  StoreLe32(bytes, kSlotAtDataEnd, slotOffset_ + (slotBytes_ * 2));
  StoreLe16(bytes, kSlotAtRecords, book_.documents);
  StoreLe16(bytes, kSlotAtRecordBytes, static_cast<std::uint16_t>(kChapterBytes));
  PutIn(page_, slotDone_, 0, first);
  FinishSlotPage(page_, slotDone_, slotUsed_, slotChecksum_);
}

void BundleMaker::FillHeaderPage() noexcept {
  std::ranges::fill(page_, std::uint8_t{0});
  std::ranges::copy(kMagic, page_.begin());
  StoreLe16(page_, kAtFormat, kBundleFormat);
  StoreLe16(page_, kAtTextRules, book_.textRules);
  StoreLe16(page_, kAtImporter, book_.importer);
  StoreLe32(page_, kAtEpubBytes, book_.epubBytes);
  StoreLe32(page_, kAtEpubModified, book_.epubModified);
  StoreLe32(page_, kAtEpubDirectory, book_.epubDirectoryChecksum);
  StoreLe32(page_, kAtPackage, book_.packageChecksum);
  StoreLe16(page_, kAtDocuments, book_.documents);
  StoreLe16(page_, kAtPictures, book_.pictures);
  StoreLe16(page_, kAtContents, book_.contents);
  StoreLe16(page_, kAtAmiss, book_.amiss);
  StoreLe32(page_, kAtSlotOffset, slotOffset_);
  StoreLe32(page_, kAtSlotBytes, slotBytes_);
  StoreLe32(page_, kAtDataBegin, slotOffset_ + (slotBytes_ * 2));
  for (std::size_t table = 0; table < kBundleTables; ++table) {
    StoreLe32(page_, kAtTables + (table * 12), tableOffset_[table]);
    StoreLe32(page_, kAtTables + (table * 12) + 4, tableBytes_[table]);
    StoreLe32(page_, kAtTables + (table * 12) + 8, tableChecksum_[table]);
  }
  std::ranges::copy(book_.madeBy, page_.begin() + kAtMadeBy);
  StoreLe32(page_, kAtHeaderChecksum, core::Crc32(page_.first(kAtHeaderChecksum)));
}

bool BundleMaker::Step() noexcept {
  switch (stage_) {
    case Stage::kIdle:
    case Stage::kTables:
    case Stage::kDone:
      return false;
    case Stage::kSlots:
      FillSlotPage();
      if (!WritePage(slotOffset_ + (static_cast<std::uint32_t>(slot_) * slotBytes_) + slotDone_)) {
        return false;
      }
      slotDone_ += kPage;
      if (slotDone_ >= slotBytes_) {
        slotDone_ = 0;
        slotChecksum_ = 0;
        ++slot_;
        if (slot_ == 2) {
          stage_ = Stage::kHeader;
        }
      }
      return true;
    case Stage::kHeader:
      FillHeaderPage();
      if (!WritePage(0)) {
        return false;
      }
      stage_ = Stage::kSync;
      return true;
    case Stage::kSync:
      if (!file_->Sync()) {
        Fail(BundleStatus::kStoreFailed);
        return false;
      }
      stage_ = Stage::kDone;
      return false;
  }
  return false;
}

// ---- A bundle that is open ----

Bundle::Bundle(std::span<std::uint8_t> page) noexcept : page_(page) {}

void Bundle::Close() noexcept {
  file_ = nullptr;
  open_ = false;
  heldAt_ = kNoPage;
  // Whatever opens next, what its other slot holds is unknown: an older
  // slot, or what a commit cut short left there. Opening begins here.
  otherIsBefore_ = false;
  job_ = Job::kNone;
  status_ = BundleStatus::kMisused;
}

bool Bundle::End(BundleStatus status) noexcept {
  status_ = status;
  job_ = Job::kNone;
  return false;
}

bool Bundle::ReadPage(std::uint32_t offset, std::size_t bytes) noexcept {
  return file_->ReadAt(offset, page_.first(bytes));
}

std::uint32_t Bundle::SlotOffset(std::size_t slot) const noexcept {
  return slotOffset_ + (static_cast<std::uint32_t>(slot) * slotBytes_);
}

BundleStatus Bundle::ReadRecord(std::uint32_t offset, std::span<std::uint8_t> record) noexcept {
  return file_->ReadAt(offset, record) ? BundleStatus::kOk : BundleStatus::kStoreFailed;
}

BundleStatus Bundle::ReadSlotRecord(std::size_t chapter, std::span<std::uint8_t, kBundleChapterBytes> record) noexcept {
  const std::uint32_t at = RecordAt(chapter);
  if (heldSlot_ == current_ && heldAt_ != kNoPage && at >= heldAt_ && at + kChapterBytes <= heldAt_ + kPage) {
    const std::span<const std::uint8_t> held = page_.subspan(at - heldAt_, kChapterBytes);
    std::ranges::copy(held, record.begin());
    return BundleStatus::kOk;
  }
  return ReadRecord(SlotOffset(current_) + at, record);
}

bool Bundle::IsOf(std::uint32_t epubBytes, std::uint32_t epubModified,
                  std::uint32_t epubDirectoryChecksum) const noexcept {
  return open_ && book_.epubBytes == epubBytes && book_.epubModified == epubModified &&
         book_.epubDirectoryChecksum == epubDirectoryChecksum;
}

Bundle::Place Bundle::Table(BundleTable table) const noexcept {
  const std::size_t index = std::to_underlying(table);
  return open_ && index < kBundleTables ? tables_[index] : Place{};
}

BundleStatus Bundle::BeginOpen(core::BlockFile& file) noexcept {
  Close();
  if (page_.size() != kPage || !file.IsOpen()) {
    return status_;
  }
  file_ = &file;
  job_ = Job::kOpening;
  stage_ = Stage::kHeader;
  status_ = BundleStatus::kOk;
  return status_;
}

BundleStatus Bundle::Open(core::BlockFile& file) noexcept {
  if (BeginOpen(file) == BundleStatus::kOk) {
    while (Step()) {
    }
  }
  return status_;
}

bool Bundle::Step() noexcept {
  if (job_ == Job::kNone) {
    return false;
  }
  // Each step of a commit is a span in the trace, named for what it did,
  // and the last step ends the commit's span.
  const bool committing = job_ == Job::kCommitting;
  const std::uint32_t began = BN_TRACE_NOW();
  switch (stage_) {
    case Stage::kHeader:
      OpenHeader();
      break;
    case Stage::kHeads:
      OpenHead();
      break;
    case Stage::kSlot:
      OpenSlot();
      break;
    case Stage::kFill:
      Fill();
      BN_TRACE_SPAN_SINCE(kSpanCommitFill, began, 0);
      break;
    case Stage::kSyncSegment: {
      const bool synced = file_->Sync();
      BN_TRACE_SPAN_SINCE(kSpanCommitSyncSegment, began, 0);
      if (synced) {
        stage_ = Stage::kCopy;
      } else {
        open_ = false;
        End(BundleStatus::kStoreFailed);
      }
      break;
    }
    case Stage::kCopy: {
      const std::uint32_t page = done_ / kPage;
      Copy();
      BN_TRACE_SPAN_SINCE(kSpanCommitCopy, began, page);
      break;
    }
    case Stage::kSyncSlot: {
      const bool synced = file_->Sync();
      BN_TRACE_SPAN_SINCE(kSpanCommitSyncSlot, began, 0);
      if (!synced) {
        open_ = false;
        End(BundleStatus::kStoreFailed);
        break;
      }
      // The slot just written is the one in force, and the other is the
      // slot in force as it was before this commit.
      current_ = 1 - current_;
      ++sequence_;
      dataEnd_ = newDataEnd_;
      inForceChecksum_ = checksum_;
      otherIsBefore_ = true;
      lastChapter_ = chapter_;
      totals_.notImported -= IsImported(before_.state) ? 0 : 1;
      totals_.notImported += IsImported(after_.state) ? 0 : 1;
      totals_.characters += IsImported(after_.state) ? after_.characters : 0;
      totals_.characters -= IsImported(before_.state) ? before_.characters : 0;
      for (std::size_t i = 0; i < kBundleClasses; ++i) {
        totals_.classCharacters[i] += after_.classCharacters[i];
        totals_.classCharacters[i] -= before_.classCharacters[i];
      }
      End(BundleStatus::kOk);
      break;
    }
    case Stage::kTable:
      CheckSome();
      break;
  }
  if (committing && job_ == Job::kNone) {
    BN_TRACE_TOP_SPAN_SINCE(kSpanBundleCommit, commitBegan_, static_cast<std::uint32_t>(chapter_));
  }
  return job_ != Job::kNone;
}

void Bundle::OpenHeader() noexcept {
  if (file_->Size() < kPage) {
    End(BundleStatus::kNotBundle);
    return;
  }
  if (!ReadPage(0, kPage)) {
    End(BundleStatus::kStoreFailed);
    return;
  }
  const std::span<const std::uint8_t> page = page_;
  if (!std::equal(kMagic.begin(), kMagic.end(), page.begin())) {
    End(BundleStatus::kNotBundle);
    return;
  }
  if (LoadLe16(page, kAtFormat) != kBundleFormat) {
    End(BundleStatus::kOtherVersion);
    return;
  }
  if (LoadLe32(page, kAtHeaderChecksum) != core::Crc32(page.first(kAtHeaderChecksum))) {
    End(BundleStatus::kDamaged);
    return;
  }
  book_.textRules = LoadLe16(page, kAtTextRules);
  book_.importer = LoadLe16(page, kAtImporter);
  book_.epubBytes = LoadLe32(page, kAtEpubBytes);
  book_.epubModified = LoadLe32(page, kAtEpubModified);
  book_.epubDirectoryChecksum = LoadLe32(page, kAtEpubDirectory);
  book_.packageChecksum = LoadLe32(page, kAtPackage);
  book_.documents = LoadLe16(page, kAtDocuments);
  book_.pictures = LoadLe16(page, kAtPictures);
  book_.contents = LoadLe16(page, kAtContents);
  book_.amiss = LoadLe16(page, kAtAmiss);
  const std::span<const std::uint8_t> madeBy = page.subspan(kAtMadeBy, book_.madeBy.size());
  std::ranges::copy(madeBy, book_.madeBy.begin());
  slotOffset_ = LoadLe32(page, kAtSlotOffset);
  slotBytes_ = LoadLe32(page, kAtSlotBytes);
  dataBegin_ = LoadLe32(page, kAtDataBegin);
  slotUsed_ = SlotUsed(book_.documents);

  // The header passed its checksum, but its values must still be valid.
  // The tables follow the header page and one another, the slots begin on
  // the page after them, and the segments begin after the slots.
  std::uint64_t end = kPage;
  for (std::size_t table = 0; table < kBundleTables; ++table) {
    tables_[table] = {.offset = LoadLe32(page, kAtTables + (table * 12)),
                      .bytes = LoadLe32(page, kAtTables + (table * 12) + 4),
                      .checksum = LoadLe32(page, kAtTables + (table * 12) + 8)};
    if (tables_[table].offset != end) {
      End(BundleStatus::kDamaged);
      return;
    }
    end += tables_[table].bytes;
  }
  if (tables_[std::to_underlying(BundleTable::kSpine)].bytes != book_.documents * kFileBytes ||
      tables_[std::to_underlying(BundleTable::kPictures)].bytes != book_.pictures * kFileBytes ||
      tables_[std::to_underlying(BundleTable::kPaths)].bytes != BundlePathsBytes(book_.documents, book_.pictures) ||
      slotOffset_ != RoundUp(end, kPage) || slotBytes_ != BundleSlotBytes(book_.documents) ||
      dataBegin_ != std::uint64_t{slotOffset_} + (std::uint64_t{slotBytes_} * 2) || file_->Size() < dataBegin_) {
    End(BundleStatus::kDamaged);
    return;
  }
  heads_ = {};
  wanting_ = {};
  slot_ = 0;
  stage_ = Stage::kHeads;
}

void Bundle::OpenHead() noexcept {
  if (!ReadPage(SlotOffset(slot_), kPage)) {
    End(BundleStatus::kStoreFailed);
    return;
  }
  const std::span<const std::uint8_t> page = page_;
  Head& head = heads_[slot_];
  head.sequence = LoadLe32(page, kSlotAtSequence);
  head.dataEnd = LoadLe32(page, kSlotAtDataEnd);
  head.plausible = std::equal(kSlotMagic.begin(), kSlotMagic.end(), page.begin()) &&
                   LoadLe32(page, kSlotAtUsed) == slotUsed_ && LoadLe16(page, kSlotAtRecords) == book_.documents &&
                   LoadLe16(page, kSlotAtRecordBytes) == kChapterBytes && head.dataEnd >= dataBegin_ &&
                   head.dataEnd <= file_->Size() && head.dataEnd % kSector == 0;
  wanting_[slot_] = !head.plausible;
  ++slot_;
  if (slot_ == heads_.size() && !ChooseSlot()) {
    End(BundleStatus::kDamaged);
  }
}

bool Bundle::ChooseSlot() noexcept {
  if (wanting_[0] && wanting_[1]) {
    return false;
  }
  slot_ = wanting_[0] || (!wanting_[1] && heads_[1].sequence > heads_[0].sequence) ? 1 : 0;
  done_ = 0;
  checksum_ = 0;
  counted_ = {};
  recordFilled_ = 0;
  stored_ = {};
  stage_ = Stage::kSlot;
  return true;
}

bool Bundle::CountRecord() noexcept {
  BundleChapter chapter;
  if (!LoadBundleChapter(record_, chapter)) {
    return false;
  }
  if (chapter.segmentBytes != 0) {
    // Its segment is among the segments, and its directory is in it.
    const std::uint64_t end = std::uint64_t{chapter.segmentOffset} + chapter.segmentBytes;
    if (chapter.segmentOffset < dataBegin_ || chapter.segmentOffset % kSector != 0 || end > heads_[slot_].dataEnd ||
        std::uint64_t{chapter.directoryOffset} + chapter.directoryBytes > chapter.segmentBytes) {
      return false;
    }
  }
  counted_.notImported += IsImported(chapter.state) ? 0 : 1;
  counted_.characters += IsImported(chapter.state) ? chapter.characters : 0;
  for (std::size_t i = 0; i < kBundleClasses; ++i) {
    counted_.classCharacters[i] += chapter.classCharacters[i];
  }
  return true;
}

bool Bundle::Count(std::span<const std::uint8_t> bytes) noexcept {
  while (!bytes.empty()) {
    const std::size_t count = std::min(bytes.size(), record_.size() - recordFilled_);
    std::copy(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(count),
              record_.begin() + static_cast<std::ptrdiff_t>(recordFilled_));
    recordFilled_ += count;
    bytes = bytes.subspan(count);
    if (recordFilled_ == record_.size()) {
      recordFilled_ = 0;
      if (!CountRecord()) {
        return false;
      }
    }
  }
  return true;
}

void Bundle::OpenSlot() noexcept {
  if (!ReadPage(SlotOffset(slot_) + done_, kPage)) {
    End(BundleStatus::kStoreFailed);
    return;
  }
  const std::span<const std::uint8_t> page = page_;
  checksum_ = Sum(page, done_, slotUsed_, checksum_);
  // The part of the slot's stored checksum that the page holds, to compare
  // with the checksum computed once the whole slot has been read.
  const std::span<const std::uint8_t> carried = PartOf(page, done_, slotUsed_ - 4, slotUsed_);
  if (!carried.empty()) {
    const std::size_t at = std::max(done_, slotUsed_ - 4) - (slotUsed_ - 4);
    std::ranges::copy(carried, stored_.begin() + static_cast<std::ptrdiff_t>(at));
  }
  bool whole = Count(PartOf(page, done_, kSlotAtFirstRecord, slotUsed_ - 4));
  done_ += kPage;
  if (whole && done_ < slotUsed_) {
    return;  // More of it to come.
  }
  whole = whole && core::LoadLe32(stored_) == checksum_;
  if (whole) {
    current_ = slot_;
    sequence_ = heads_[slot_].sequence;
    dataEnd_ = heads_[slot_].dataEnd;
    inForceChecksum_ = checksum_;
    totals_ = counted_;
    open_ = true;
    // The page holds the slot's last page, which passed the checksum.
    heldSlot_ = slot_;
    heldAt_ = done_ - kPage;
    End(BundleStatus::kOk);
    return;
  }
  wanting_[slot_] = true;
  if (!ChooseSlot()) {
    End(BundleStatus::kDamaged);
  }
}

std::expected<BundleFile, BundleStatus> Bundle::ReadSpine(std::size_t index) noexcept {
  if (!Idle() || index >= book_.documents) {
    return std::unexpected(BundleStatus::kMisused);
  }
  std::array<std::uint8_t, kBundleFileBytes> record{};
  const std::uint32_t offset =
      tables_[std::to_underlying(BundleTable::kSpine)].offset + (static_cast<std::uint32_t>(index) * kFileBytes);
  if (const BundleStatus status = ReadRecord(offset, record); status != BundleStatus::kOk) {
    return std::unexpected(status);
  }
  return LoadBundleFile(record);
}

std::expected<BundleFile, BundleStatus> Bundle::ReadPicture(std::size_t index) noexcept {
  if (!Idle() || index >= book_.pictures) {
    return std::unexpected(BundleStatus::kMisused);
  }
  std::array<std::uint8_t, kBundleFileBytes> record{};
  const std::uint32_t offset =
      tables_[std::to_underlying(BundleTable::kPictures)].offset + (static_cast<std::uint32_t>(index) * kFileBytes);
  if (const BundleStatus status = ReadRecord(offset, record); status != BundleStatus::kOk) {
    return std::unexpected(status);
  }
  return LoadBundleFile(record);
}

std::expected<BundleChapter, BundleStatus> Bundle::ReadChapter(std::size_t index) noexcept {
  if (!Idle() || index >= book_.documents) {
    return std::unexpected(BundleStatus::kMisused);
  }
  std::array<std::uint8_t, kBundleChapterBytes> record{};
  if (const BundleStatus status = ReadSlotRecord(index, record); status != BundleStatus::kOk) {
    return std::unexpected(status);
  }
  // The slot passed its checksum with a valid record here, so bytes that
  // are not a valid record now have changed since.
  BundleChapter chapter;
  if (!LoadBundleChapter(record, chapter)) {
    return std::unexpected(BundleStatus::kDamaged);
  }
  return chapter;
}

BundleStatus Bundle::ReadTable(BundleTable table, std::uint32_t at, std::span<std::uint8_t> dst) noexcept {
  const std::size_t index = std::to_underlying(table);
  if (!Idle() || index >= kBundleTables || std::uint64_t{at} + dst.size() > tables_[index].bytes) {
    return BundleStatus::kMisused;
  }
  return dst.empty() ? BundleStatus::kOk : ReadRecord(tables_[index].offset + at, dst);
}

std::expected<std::string_view, BundleStatus> Bundle::ReadString(BundleString which,
                                                                 std::span<std::uint8_t> room) noexcept {
  const auto number = std::size_t{std::to_underlying(which)};
  if (!Idle() || number >= kBundleStrings) {
    return std::unexpected(BundleStatus::kMisused);
  }
  // Each string is its length, in two bytes, and then its bytes.
  const Place& table = tables_[std::to_underlying(BundleTable::kStrings)];
  std::uint64_t at = 0;
  std::uint32_t length = 0;
  for (std::size_t i = 0; i <= number; ++i) {
    at += length;
    std::array<std::uint8_t, 2> said{};
    if (at + said.size() > table.bytes) {
      return std::unexpected(BundleStatus::kDamaged);
    }
    if (const BundleStatus status = ReadRecord(table.offset + static_cast<std::uint32_t>(at), said);
        status != BundleStatus::kOk) {
      return std::unexpected(status);
    }
    at += said.size();
    length = core::LoadLe16(said);
  }
  if (at + length > table.bytes) {
    return std::unexpected(BundleStatus::kDamaged);
  }
  const std::span<std::uint8_t> kept = room.first(std::min<std::size_t>(length, room.size()));
  if (!kept.empty()) {
    if (const BundleStatus status = ReadRecord(table.offset + static_cast<std::uint32_t>(at), kept);
        status != BundleStatus::kOk) {
      return std::unexpected(status);
    }
  }
  return core::TextOf(kept);
}

BundleStatus Bundle::BeginCheck(BundleTable table) noexcept {
  const std::size_t index = std::to_underlying(table);
  if (!Idle() || index >= kBundleTables) {
    return BundleStatus::kMisused;
  }
  table_ = index;
  done_ = 0;
  checksum_ = 0;
  heldAt_ = kNoPage;  // The check reads the table into the page.
  job_ = Job::kChecking;
  stage_ = Stage::kTable;
  status_ = BundleStatus::kOk;
  return status_;
}

BundleStatus Bundle::Check(BundleTable table) noexcept {
  const BundleStatus began = BeginCheck(table);
  if (began != BundleStatus::kOk) {
    return began;
  }
  while (Step()) {
  }
  return status_;
}

void Bundle::CheckSome() noexcept {
  const Place& place = tables_[table_];
  if (done_ < place.bytes) {
    // Read up to the end of the file's page that holds `at`, so that a
    // step is one read of storage.
    const std::uint32_t at = place.offset + done_;
    const std::uint32_t count = std::min<std::uint32_t>(place.bytes - done_, kPage - (at % kPage));
    if (!ReadPage(at, count)) {
      End(BundleStatus::kStoreFailed);
      return;
    }
    checksum_ = core::Crc32(page_.first(count), checksum_);
    done_ += count;
  }
  if (done_ == place.bytes) {
    End(checksum_ == place.checksum ? BundleStatus::kOk : BundleStatus::kDamaged);
  }
}

BundleStatus Bundle::BeginCommit(std::size_t chapter, const BundleChapter& record) noexcept {
  if (!Idle() || chapter >= book_.documents || record.state > ChapterState::kStarted) {
    return BundleStatus::kMisused;
  }
  std::uint64_t end = dataEnd_;
  if (record.segmentBytes != 0) {
    end = RoundUp(std::uint64_t{record.segmentOffset} + record.segmentBytes, kSector);
    if (record.segmentOffset != dataEnd_ || std::uint64_t{record.segmentOffset} + record.segmentBytes > file_->Size() ||
        std::uint64_t{record.directoryOffset} + record.directoryBytes > record.segmentBytes) {
      return BundleStatus::kMisused;
    }
  } else if (record.segmentOffset != 0 || record.directoryOffset != 0 || record.directoryBytes != 0) {
    return BundleStatus::kMisused;
  }
  if (end > kMostBytes || sequence_ == std::numeric_limits<std::uint32_t>::max()) {
    return BundleStatus::kTooBig;
  }
  commitBegan_ = BN_TRACE_NOW();
  // The current record, to update the chapters' totals once the commit
  // changes it.
  std::array<std::uint8_t, kBundleChapterBytes> was{};
  if (ReadSlotRecord(chapter, was) != BundleStatus::kOk) {
    return BundleStatus::kStoreFailed;
  }
  if (!LoadBundleChapter(was, before_)) {
    return BundleStatus::kDamaged;
  }
  chapter_ = chapter;
  after_ = record;
  StoreBundleChapter(record, changed_);
  newDataEnd_ = static_cast<std::uint32_t>(end);
  // Where the other slot is the slot in force as it was before the last
  // commit, the commit writes only the pages in which the two slots will
  // differ, and computes the checksum of the slot it writes from the changes
  // alone: to this chapter's record, the sequence number and the segments'
  // end. Otherwise it copies every page, and adds each to the checksum.
  partial_ = otherIsBefore_;
  checksum_ = 0;
  readChecksum_ = 0;
  if (partial_) {
    std::array<std::uint8_t, kBundleChapterBytes> difference{};
    for (std::size_t i = 0; i < difference.size(); ++i) {
      difference[i] = was[i] ^ changed_[i];
    }
    const std::uint32_t covered = slotUsed_ - 4;
    const std::uint32_t at = RecordAt(chapter);
    checksum_ = core::Crc32Change(inForceChecksum_, difference, covered - (at + kChapterBytes));
    checksum_ = ChangeNumber(checksum_, kSlotAtSequence, sequence_ ^ (sequence_ + 1), covered);
    checksum_ = ChangeNumber(checksum_, kSlotAtDataEnd, dataEnd_ ^ newDataEnd_, covered);
  }
  // Such a commit writes first the page that the bundle holds, where that
  // is one of the pages it writes, and so does not read it. The order makes
  // no difference to the slot: it passes its checksum only once every page
  // that changes has been written. A commit that copies every page begins
  // with the first, because it adds the pages to the checksum in their order.
  first_ = partial_ && heldSlot_ == current_ && heldAt_ < slotUsed_ && NextPage(heldAt_) == heldAt_ ? heldAt_ : 0;
  done_ = first_;
  job_ = Job::kCommitting;
  stage_ = record.segmentBytes != 0 ? Stage::kFill : Stage::kCopy;
  status_ = BundleStatus::kOk;
  return status_;
}

BundleStatus Bundle::Commit(std::size_t chapter, const BundleChapter& record) noexcept {
  const BundleStatus began = BeginCommit(chapter, record);
  if (began != BundleStatus::kOk) {
    return began;
  }
  while (Step()) {
  }
  return status_;
}

void Bundle::Fill() noexcept {
  // Writes zeros from the segment's end to the end of its last sector,
  // whatever was there, so that the next segment begins on a sector of its
  // own.
  const std::uint32_t end = after_.segmentOffset + after_.segmentBytes;
  if (end < newDataEnd_) {
    // The zeros are a constant, so that the page keeps what it holds.
    if (!file_->Seek(end) || !file_->Write(std::span<const std::uint8_t>(kZeros).first(newDataEnd_ - end))) {
      open_ = false;
      End(BundleStatus::kStoreFailed);
      return;
    }
  }
  stage_ = Stage::kSyncSegment;
}

void Bundle::Copy() noexcept {
  // Copies a page of the slot in force to the other slot, with the
  // chapter's record, the sequence number and the segments' end changed. It
  // reads the page unless the page in memory is that page already.
  const bool held = heldSlot_ == current_ && heldAt_ == done_;
  if (!held && !ReadPage(SlotOffset(current_) + done_, kPage)) {
    heldAt_ = kNoPage;
    open_ = false;
    End(BundleStatus::kStoreFailed);
    return;
  }
  heldAt_ = kNoPage;  // The changes below make it a page of the other slot.
  if (!partial_) {
    // This copy computes the new slot's checksum from the bytes it reads.
    // So before it writes the page that holds that checksum, the last, it
    // checks that the bytes it read are those of the slot in force. If a
    // read returned wrong bytes without failing, the commit fails as the
    // read should have, without writing that page: the other slot then does
    // not match its checksum, or, where a slot is a single page, keeps its
    // older bytes and their checksum.
    readChecksum_ = Sum(page_, done_, slotUsed_, readChecksum_);
    if (done_ + kPage >= slotUsed_ && readChecksum_ != inForceChecksum_) {
      open_ = false;
      End(BundleStatus::kStoreFailed);
      return;
    }
  }
  std::array<std::uint8_t, 4> number{};
  core::StoreLe32(number, sequence_ + 1);
  PutIn(page_, done_, kSlotAtSequence, number);
  core::StoreLe32(number, newDataEnd_);
  PutIn(page_, done_, kSlotAtDataEnd, number);
  PutIn(page_, done_, RecordAt(chapter_), changed_);
  if (partial_) {
    PadSlotPage(page_, done_, slotUsed_, checksum_);
  } else {
    FinishSlotPage(page_, done_, slotUsed_, checksum_);
  }
  if (!file_->Seek(SlotOffset(1 - current_) + done_) || !file_->Write(page_)) {
    open_ = false;
    End(BundleStatus::kStoreFailed);
    return;
  }
  // The page in memory is now this page of the slot that the commit puts in
  // force.
  heldSlot_ = 1 - current_;
  heldAt_ = done_;
  // The pages after the first follow in the slot's order.
  std::uint32_t next = NextPage(done_ == first_ ? 0 : done_ + kPage);
  if (next == first_) {
    next = NextPage(next + kPage);
  }
  done_ = next;
  if (done_ >= slotUsed_) {
    stage_ = Stage::kSyncSlot;
  }
}

std::uint32_t Bundle::RecordAt(std::size_t chapter) noexcept {
  return kSlotAtFirstRecord + (static_cast<std::uint32_t>(chapter) * kChapterBytes);
}

std::uint32_t Bundle::NextPage(std::uint32_t from) const noexcept {
  if (!partial_) {
    return from;
  }
  // The pages in which the two slots differ: the first, with the sequence
  // number and the segments' end; those that hold the record that the last
  // commit changed, and this commit's; and the one that holds the checksum,
  // which is the last.
  std::uint32_t next = slotUsed_;
  const auto among = [from, &next](std::uint32_t begin, std::uint32_t end) {
    const std::uint32_t first = std::max(from, begin - (begin % kPage));
    if (first < end) {
      next = std::min(next, first);
    }
  };
  among(kSlotAtSequence, kSlotAtDataEnd + 4);
  among(RecordAt(lastChapter_), RecordAt(lastChapter_) + kChapterBytes);
  among(RecordAt(chapter_), RecordAt(chapter_) + kChapterBytes);
  among(slotUsed_ - 4, slotUsed_);
  return std::max(next, from);
}

}  // namespace bn::epub
