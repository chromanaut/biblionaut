#include "checks/book_walk.h"

#include <algorithm>
#include <expected>
#include <span>
#include <string_view>

#include "core/log_line.h"
#include "reader/card_paths.h"

namespace bn::checks {

namespace {

using core::StorageStatus;

constexpr std::string_view kTopDirectory = "/";
// The length of the shortest name a book could have: a character and the
// ending.
constexpr std::size_t kShortestBookName = 1 + reader::kBookEnding.size();

}  // namespace

void BookWalk::Begin() noexcept {
  Close();
  work_ = Work::kOpenDirectory;
  failure_ = StorageStatus::kOk;
  inTopDirectory_ = false;
  foldersPassedOver_ = 0;
  pathLength_ = 0;
}

BookWalk::Found BookWalk::Step() noexcept {
  switch (work_) {
    case Work::kOpenDirectory:
      return OpenDirectory();
    case Work::kOpenFolder:
      return OpenFolder();
    case Work::kList:
      return List();
  }
  return Found::kNoMore;
}

void BookWalk::Close() noexcept {
  for (core::DirectoryHandle& listing : listings_) {
    if (listing != core::kNoDirectory) {
      storage_.CloseDirectory(listing);
      listing = core::kNoDirectory;
    }
  }
}

BookWalk::Found BookWalk::OpenDirectory() noexcept {
  const std::expected<core::DirectoryHandle, StorageStatus> opened =
      storage_.OpenDirectory(inTopDirectory_ ? kTopDirectory : reader::kBooksFolder);
  listings_[0] = opened.value_or(core::kNoDirectory);
  if (!opened) {
    if (opened.error() == StorageStatus::kNotFound && !inTopDirectory_) {
      core::LogLine line;
      line.Text(check_).Text(": there is no /books. Looking in the top directory.");
      (void)stream_.SendText(line.View());
      inTopDirectory_ = true;
      return Found::kNothing;
    }
    failure_ = opened.error();
    return Found::kFailed;
  }
  // The path of anything the walk finds there starts with the directory's
  // path.
  const std::string_view before = inTopDirectory_ ? std::string_view{} : reader::kBooksFolder;
  std::copy(before.begin(), before.end(), path_.begin());
  path_[before.size()] = '/';
  prefixLengths_[0] = before.size() + 1;
  depth_ = 0;
  listed_[0] = 0;
  foundHere_ = false;
  work_ = Work::kList;
  return Found::kNothing;
}

BookWalk::Found BookWalk::OpenFolder() noexcept {
  // The folder's path is already in place, followed by its '/'.
  const std::string_view folder(path_.data(), prefixLengths_[1] - 1);
  const std::expected<core::DirectoryHandle, StorageStatus> opened = storage_.OpenDirectory(folder);
  listings_[1] = opened.value_or(core::kNoDirectory);
  if (!opened) {
    failure_ = opened.error();
    return Found::kFailed;
  }
  depth_ = 1;
  listed_[1] = 0;
  work_ = Work::kList;
  return Found::kNothing;
}

BookWalk::Found BookWalk::List() noexcept {
  // Storage writes the next name where the path needs it, and skips any
  // entry whose name does not fit there, which is any name that would make
  // the path too long.
  const std::size_t prefixLength = prefixLengths_[depth_];
  const std::span<char> name = std::span<char>(path_).subspan(prefixLength);
  std::size_t length = 0;
  core::FileInfo info;
  if (const StorageStatus status = storage_.NextInDirectory(listings_[depth_], name, length, info);
      status != StorageStatus::kOk) {
    failure_ = status;
    return Found::kFailed;
  }
  if (length == 0) {
    return EndDirectory();
  }
  ++listed_[depth_];
  const std::string_view found(name.data(), length);
  if (info.isDirectory) {
    if (found.front() == '.' || prefixLength + length + 1 + kShortestBookName > path_.size()) {
      return Found::kNothing;
    }
    if (depth_ == 1) {
      ++foldersPassedOver_;
      return Found::kNothing;
    }
    path_[prefixLength + length] = '/';
    prefixLengths_[1] = prefixLength + length + 1;
    work_ = Work::kOpenFolder;
    return Found::kNothing;
  }
  if (!reader::IsBookName(found)) {
    return Found::kNothing;
  }
  pathLength_ = prefixLength + length;
  size_ = info.size;
  modified_ = info.modified;
  foundHere_ = true;
  return Found::kBook;
}

BookWalk::Found BookWalk::EndDirectory() noexcept {
  storage_.CloseDirectory(listings_[depth_]);
  listings_[depth_] = core::kNoDirectory;
  if (depth_ == 1) {
    depth_ = 0;  // Back to the directory the folder is in.
    return Found::kNothing;
  }
  core::LogLine line;
  if (!foundHere_ && !inTopDirectory_) {
    line.Text(check_).Text(": no book in /books. Looking in the top directory.");
    (void)stream_.SendText(line.View());
    inTopDirectory_ = true;
    work_ = Work::kOpenDirectory;
    return Found::kNothing;
  }
  if (foldersPassedOver_ != 0) {
    line.Text(check_)
        .Text(": skipped ")
        .Count(foldersPassedOver_, " folder", " folders")
        .Text(" inside a folder: the check looks only one level down.");
    (void)stream_.SendText(line.View());
  }
  return Found::kNoMore;
}

void BookWalk::AddFailure(core::LogLine& line) const noexcept {
  switch (work_) {
    case Work::kOpenDirectory:
      line.Text("The check cannot list ").Text(inTopDirectory_ ? kTopDirectory : reader::kBooksFolder);
      break;
    case Work::kOpenFolder:
      line.Text("The check cannot list ").Text({path_.data(), prefixLengths_[1] - 1});
      break;
    case Work::kList:
      line.Text("The listing stopped");
      break;
  }
  line.Text(": ").Text(core::StorageStatusName(failure_));
}

}  // namespace bn::checks
