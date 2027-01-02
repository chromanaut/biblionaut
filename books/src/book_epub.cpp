#include "books/book_epub.h"

#include <expected>

namespace bn::reader {

void BookEpub::Book(std::string_view path) {
  path_ = path;
  state_ = State::kUnknown;
  if (file_) {
    file_->Close();
  }
}

bool BookEpub::Allocate(WorkspaceRegion* block, WorkspaceRegion* rest) noexcept {
  block_ = ArrayIn<std::uint8_t, alignof(std::uint32_t)>(block, kBlockBytes);
  if (block_) {
    file_ = MakeIn<core::BlockFile>(rest, std::span{block_.get(), kBlockBytes});
    archive_ = MakeIn<epub::ZipArchive>(rest);
    sum_ = MakeIn<epub::ZipDirectorySum>(rest);
  }
  if (!file_ || !archive_ || !sum_) {
    Release();
    return false;
  }
  return true;
}

void BookEpub::Release() noexcept {
  state_ = Found() ? State::kReleased : State::kUnknown;
  sum_.reset();
  archive_.reset();
  file_.reset();  // Closes the file.
  block_.reset();
}

void BookEpub::Forget() noexcept {
  if (state_ == State::kReleased) {
    state_ = State::kUnknown;
  }
}

BookEpub::Search BookEpub::Step(const Identity& identity, std::span<std::uint8_t> page) noexcept {
  switch (state_) {
    case State::kUnknown:
    case State::kReleased:
      state_ = Open(identity) ? State::kFinding : State::kAbsent;
      return Search::kMore;
    case State::kFinding: {
      const auto status = archive_->OpenStep(*file_);
      if (status == epub::ZipStatus::kOk) {
        sum_->Begin(*archive_, *file_, page);
        state_ = State::kSumming;
      } else if (status != epub::ZipStatus::kMore) {
        file_->Close();
        state_ = State::kAbsent;
      }
      return Search::kMore;
    }
    case State::kSumming:
      if (!sum_->Step()) {
        const bool same = sum_->Status() == epub::ZipStatus::kOk && sum_->Checksum() == identity.directoryChecksum;
        state_ = same ? State::kOpen : State::kAbsent;
        if (!same) {
          file_->Close();
        }
      }
      return Search::kMore;
    case State::kOpen:
      return Search::kOpen;
    case State::kAbsent:
      break;
  }
  return Search::kAbsent;
}

bool BookEpub::Open(const Identity& identity) noexcept {
  if (path_.empty()) {
    return false;
  }
  const std::expected<core::FileInfo, core::StorageStatus> info = storage_.Stat(path_);
  if (!info || info->isDirectory || info->size != identity.bytes ||
      file_->Open(storage_, path_, core::OpenMode::kRead) != core::StorageStatus::kOk) {
    return false;
  }
  // A previous book may have left a directory search in progress.
  archive_->Close();
  return true;
}

bool BookEpub::OpenEntry(const epub::ZipEntry& entry, epub::ZipEntryReader& reader) noexcept {
  if (file_->Failed() && file_->Reopen(storage_, path_) != core::StorageStatus::kOk) {
    return false;
  }
  return reader.Open(*file_, entry) == epub::ZipStatus::kOk;
}

}  // namespace bn::reader
