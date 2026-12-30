#include "books/page_index.h"

#include <algorithm>
#include <limits>
#include <span>
#include <string>

#include "books/card_paths.h"
#include "books/trace_ids.h"
#include "core/endian.h"
#include "core/trace.h"

namespace bn::reader {
namespace {

using core::LoadLe16;
using core::LoadLe32;
using core::StorageStatus;
using core::StoreLe16;
using core::StoreLe32;
using Status = PageIndexStatus;

constexpr core::SlotKind kDirectory{.magic = {'B', 'N', 'P', 'D'}, .version = kPageIndexFormat};
constexpr core::SlotKind kCount{.magic = {'B', 'N', 'P', 'C'}, .version = kPageIndexFormat};
constexpr std::uint32_t kSector = core::kSlotBytes;
constexpr std::uint32_t kPair = 2 * kSector;
constexpr std::size_t kOffsets = 12;
constexpr std::size_t kStarts = 28;
constexpr std::size_t kChapters = (core::kSlotAtChecksum - kOffsets) / 4;
constexpr std::size_t kPerPart = (core::kSlotAtChecksum - kStarts) / 4;

std::uint32_t DirectoryBytes(PageIndexEntry entry) noexcept {
  return static_cast<std::uint32_t>((entry.documents + kChapters - 1) / kChapters) * kPair;
}

std::uint16_t Group(PageIndexEntry entry) noexcept { return static_cast<std::uint16_t>(entry.chapter / kChapters); }

std::size_t OffsetAt(PageIndexEntry entry) noexcept { return kOffsets + (entry.chapter % kChapters) * 4; }

bool Valid(std::string_view epubPath, PageIndexEntry entry) noexcept {
  return entry.chapter < entry.documents && entry.blocks != 0 && core::IsStoragePath(epubPath) && epubPath != "/";
}

}  // namespace

void PageIndex::Cancel() noexcept {
  stage_ = Stage::kIdle;
  summary_ = nullptr;
  destination_ = nullptr;
  source_ = nullptr;
  file_.Close();
}

PageIndexStatus PageIndex::Finish(Status result) noexcept {
  if (summary_ && file_.IsOpen() && (result == Status::kOk || result == Status::kMiss)) {
    summary_ = nullptr;
    stage_ = Stage::kIdle;
  } else {
    Cancel();
  }
  return result;
}

PageIndexStatus PageIndex::Failed(StorageStatus status) noexcept {
  status_ = status == StorageStatus::kOk ? StorageStatus::kFailed : status;
  return Finish(Status::kStoreFailed);
}

PageIndexStatus PageIndex::Load(std::string_view epubPath, PageIndexEntry entry, PageCount& count) noexcept {
  Cancel();
  if (count.Chapter()) {
    return Status::kInvalid;
  }
  destination_ = &count;
  return Open(epubPath, entry);
}

PageIndexStatus PageIndex::Summarize(std::string_view epubPath, PageIndexEntry entry, layout::ChapterPlace cut,
                                     PageSummary& summary) noexcept {
  // Only a summary leaves the file open with no work in progress.
  const bool open = file_.IsOpen() && stage_ == Stage::kIdle && entry.documents == entry_.documents &&
                    entry.key.layout == entry_.key.layout;
  if (!open) {
    Cancel();
  }
  summary = {};
  summary_ = &summary;
  cut_ = cut;
  below_ = 0;
  exact_ = false;
  if (!open || !Valid(epubPath, entry)) {
    return Open(epubPath, entry);
  }
  const bool sameGroup = Group(entry) == Group(entry_);
  entry_ = entry;
  if (sameGroup) {
    return Locate();
  }
  stage_ = Stage::kDirectory;
  return Status::kMore;
}

PageIndexStatus PageIndex::Save(std::string_view epubPath, PageIndexEntry entry, const PageCount& count) noexcept {
  Cancel();
  {
    BN_TRACE_PROFILE_SCOPE(kSpanPageIndexValidate);
    if (!count.Done() || count.Chapter() != entry.chapter ||
        count.next_ != layout::ChapterPlace{.block = entry.blocks} || !count.ValidStarts(count.Pages(), count.next_)) {
      return Status::kInvalid;
    }
  }
  source_ = &count;
  return Open(epubPath, entry);
}

PageIndexStatus PageIndex::Open(std::string_view epubPath, PageIndexEntry entry) noexcept {
  status_ = StorageStatus::kOk;
  if (!Valid(epubPath, entry)) {
    return Finish(Status::kInvalid);
  }
  entry_ = entry;
  const std::string path = PageIndexPath(epubPath, entry.documents, entry.key.layout);
  StorageStatus opened = StorageStatus::kOk;
  {
    BN_TRACE_PROFILE_SCOPE(source_ ? kSpanPageIndexOpenUpdate : kSpanPageIndexOpenRead);
    opened = file_.Open(storage_, path, source_ ? core::OpenMode::kUpdate : core::OpenMode::kRead);
  }
  if (opened == StorageStatus::kNotFound) {
    if (!source_) {
      return Finish(Status::kMiss);
    }
    {
      BN_TRACE_PROFILE_SCOPE(kSpanPageIndexMakeDirectories);
      const StorageStatus made = core::MakeDirectories(storage_, kPageIndexFolder);
      if (made != StorageStatus::kOk && made != StorageStatus::kExists) {
        return Failed(made);
      }
    }
    BN_TRACE_PROFILE_SCOPE(kSpanPageIndexCreate);
    opened = file_.Open(storage_, path, core::OpenMode::kCreate);
  }
  if (opened != StorageStatus::kOk) {
    return Failed(opened);
  }
  stage_ = Stage::kDirectory;
  return Status::kMore;
}

PageIndexStatus PageIndex::Directory() noexcept {
  current_ = kSector;
  sequence_ = 0;
  bool any = false;
  const std::uint32_t offset = Group(entry_) * kPair;
  if (file_.Size() > offset) {
    // If a file ends partway through a pair, consider the same bytes
    // that a save will leave after padding the directory with zeros.
    const auto available = std::min(kPair, file_.Size() - offset);
    if (available < kPair) {
      slots_.fill(0);
    }
    if (!file_.ReadAt(offset, std::span(slots_).first(available))) {
      return Failed(file_.LastStatus());
    }
    for (std::size_t at = 0; at < kPair; at += kSector) {
      const core::ConstSlot slot(slots_.data() + at, kSector);
      std::uint32_t sequence = 0;
      if (core::SlotIsWhole(kDirectory, slot, sequence) && LoadLe16(slot, 6) == Group(entry_) &&
          (!any || static_cast<std::int32_t>(sequence - sequence_) > 0)) {
        current_ = at;
        sequence_ = sequence;
        any = true;
      }
    }
  }
  if (!any) {
    std::ranges::fill(DirectorySlot(), std::uint8_t{0});
  }
  return Locate();
}

// Finds the chapter's record in the sector of the directory that it holds.
PageIndexStatus PageIndex::Locate() noexcept {
  record_ = LoadLe32(DirectorySlot(), OffsetAt(entry_));
  if (record_ < DirectoryBytes(entry_) || record_ % kSector != 0 || record_ > file_.Size()) {
    return Miss();
  }
  stage_ = Stage::kRead;
  part_ = 0;
  return Status::kMore;
}

PageIndexStatus PageIndex::Read() noexcept {
  // Bound the offset before adding it, even on a card just short of 4 GB.
  if ((part_ + 1) * kSector > file_.Size() - record_) {
    return Miss();
  }
  const core::Slot slot = Scratch();
  if (!file_.ReadAt(record_ + static_cast<std::uint32_t>(part_) * kSector, slot)) {
    return Failed(file_.LastStatus());
  }
  std::uint32_t record = 0;
  if (!core::SlotIsWhole(kCount, slot, record) || record != record_ || LoadLe16(slot, 6) != part_ ||
      LoadLe32(slot, 12) != entry_.key.layout || LoadLe32(slot, 16) != entry_.key.chapter ||
      LoadLe32(slot, 20) != entry_.blocks || LoadLe16(slot, 24) != entry_.chapter) {
    return Miss();
  }
  const std::size_t pages = LoadLe16(slot, 26);
  if (part_ == 0) {
    if (pages == 0 || pages > PageCount::kMostPages || (source_ && pages != source_->Pages())) {
      return Miss();
    }
    pages_ = pages;
    kept_ = PageCount::KeptFor(pages);
  } else if (pages != pages_) {
    return Miss();
  }
  const std::size_t first = part_ * kPerPart;
  const std::size_t words = std::min(kPerPart, kept_ - first);
  const auto apart = PageCount::ApartFor(pages_);
  const auto cut = PageCount::PackOrLast(cut_);
  for (std::size_t i = 0; i < words; ++i) {
    const std::uint32_t start = LoadLe32(slot, kStarts + 4 * i);
    if (source_) {
      if (source_->kept_[first + i] != start) {
        return Miss();
      }
      continue;
    }
    // Carry the last word across sectors. A summary is subject to the
    // same validation as a load, even after we have passed the heading.
    if (first + i != 0 && !PageCount::ValidStretch(previous_, PageCount::Unpack(start), apart)) {
      return Miss();
    }
    previous_ = start;
    if (destination_) {
      destination_->kept_[first + i] = start;
    } else if (start < cut) {
      ++below_;
    } else if (start == cut) {
      exact_ = true;
    }
  }
  ++part_;
  if (first + words < kept_) {
    return Status::kMore;
  }
  if (source_) {
    // A retry can see the previous attempt's directory write even if
    // its final sync failed. Confirm durability before reporting success.
    stage_ = Stage::kFinish;
    return Status::kMore;
  }
  const layout::ChapterPlace end{.block = entry_.blocks};
  const auto last = pages_ - (kept_ - 1) * apart;
  if (!PageCount::ValidStretch(previous_, end, last)) {
    return Miss();
  }
  if (destination_) {
    destination_->Restore(entry_.chapter, pages_, end);
  } else {
    summary_->pages = pages_;
    if (cut_.block >= end.block || (below_ == kept_ && last == 1)) {
      summary_->before = pages_;
    } else if (apart == 1 || below_ == 0 || exact_) {
      summary_->before = below_ * apart;
    } else {
      summary_->least = (below_ - 1) * apart + 1;
      summary_->most = std::min<std::size_t>(below_ * apart, pages_);
    }
  }
  return Finish(Status::kOk);
}

PageIndexStatus PageIndex::Miss() noexcept {
  if (!source_) {
    return Finish(Status::kMiss);
  }
  // Append on a fresh sector. A failed append may have left a partial
  // sector behind. Only the chapter directory ever changes in place.
  const std::uint64_t size = std::max(file_.Size(), DirectoryBytes(entry_));
  const std::uint64_t record = ((size + kSector - 1) / kSector) * kSector;
  kept_ = source_->Kept();
  const std::uint64_t sectors = (kept_ + kPerPart - 1) / kPerPart;
  if (record + sectors * kSector > std::numeric_limits<std::uint32_t>::max()) {
    return Failed(StorageStatus::kTooBig);
  }
  record_ = static_cast<std::uint32_t>(record);
  part_ = 0;
  if (!file_.Seek(file_.Size())) {
    return Failed(file_.LastStatus());
  }
  if (file_.Size() < record_) {
    std::ranges::fill(Scratch(), std::uint8_t{0});
  }
  stage_ = file_.Size() < record_ ? Stage::kPad : Stage::kAppend;
  return Status::kMore;
}

PageIndexStatus PageIndex::Append() noexcept {
  const core::Slot slot = Scratch();
  std::ranges::fill(slot, std::uint8_t{0});
  StoreLe16(slot, 6, static_cast<std::uint16_t>(part_));
  StoreLe32(slot, 12, entry_.key.layout);
  StoreLe32(slot, 16, entry_.key.chapter);
  StoreLe32(slot, 20, entry_.blocks);
  StoreLe16(slot, 24, static_cast<std::uint16_t>(entry_.chapter));
  StoreLe16(slot, 26, static_cast<std::uint16_t>(source_->Pages()));
  const std::size_t first = part_ * kPerPart;
  const std::size_t words = std::min(kPerPart, kept_ - first);
  for (std::size_t i = 0; i < words; ++i) {
    StoreLe32(slot, kStarts + 4 * i, source_->kept_[first + i]);
  }
  core::SealSlot(kCount, record_, slot);
  if (!file_.Write(slot)) {
    return Failed(file_.LastStatus());
  }
  ++part_;
  if (first + words == kept_) {
    stage_ = Stage::kSync;
  }
  return Status::kMore;
}

PageIndexStatus PageIndex::Step() noexcept {
  switch (stage_) {
    case Stage::kIdle:
      return Status::kInvalid;
    case Stage::kDirectory:
      return Directory();
    case Stage::kRead:
      return Read();
    case Stage::kPad:
      if (!file_.Write(Scratch().first(std::min(kSector, record_ - file_.Size())))) {
        return Failed(file_.LastStatus());
      }
      if (file_.Size() == record_) {
        stage_ = Stage::kAppend;
      }
      break;
    case Stage::kAppend:
      return Append();
    case Stage::kSync:
      if (!file_.Sync()) {
        return Failed(file_.LastStatus());
      }
      stage_ = Stage::kPublish;
      break;
    case Stage::kPublish: {
      const core::Slot slot = DirectorySlot();
      StoreLe16(slot, 6, Group(entry_));
      StoreLe32(slot, OffsetAt(entry_), record_);
      core::SealSlot(kDirectory, sequence_ + 1, slot);
      const std::uint32_t other = kSector - static_cast<std::uint32_t>(current_);
      if (!file_.Seek(Group(entry_) * kPair + other) || !file_.Write(slot)) {
        return Failed(file_.LastStatus());
      }
      stage_ = Stage::kFinish;
      break;
    }
    case Stage::kFinish:
      if (!file_.Sync()) {
        return Failed(file_.LastStatus());
      }
      return Finish(Status::kOk);
  }
  return Status::kMore;
}

}  // namespace bn::reader
