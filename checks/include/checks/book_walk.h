#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/storage.h"
#include "core/trace_stream.h"

namespace bn::core {
class LogLine;
}  // namespace bn::core

namespace bn::checks {

// Finds the books on a card for a check that processes all of them (the book
// check and the import check). docs/book-walk.md describes where it looks and
// what it skips.
//
// Call Begin(), and then Step() until it returns kNoMore or kFailed. Each step
// makes at most one call to storage that opens a directory or reads one entry.
//
// The walk logs when it looks in the top directory instead of /books, and how
// many folders it skipped because they are inside another folder. The check
// logs everything else.
class BookWalk {
 public:
  // The result of a step.
  enum class Found : std::uint8_t {
    kNothing,  // No book yet. Call Step() again.
    kBook,     // Path() and the functions after it describe a book.
    kNoMore,   // The walk has returned every book, and is over.
    kFailed,   // Storage failed (AddFailure()). The walk is over.
  };
  // The work of the next step.
  enum class Work : std::uint8_t { kOpenDirectory, kOpenFolder, kList };

  // `check` is the name that begins each line that the walk logs, such as "book
  // check". Everything passed in must outlast the walk.
  BookWalk(core::Storage& storage, core::TraceStream& stream, std::string_view check) noexcept
      : storage_(storage), stream_(stream), check_(check) {}

  BookWalk(const BookWalk&) = delete;
  BookWalk& operator=(const BookWalk&) = delete;
  ~BookWalk() { Close(); }

  // Starts from the beginning, and closes any directories that are still open.
  void Begin() noexcept;
  // Does the next step. Call it only after Begin(), and only until the walk is
  // over.
  Found Step() noexcept;
  Work Next() const noexcept { return work_; }
  // Closes the directories that the walk is listing, at most two.
  void Close() noexcept;

  // The path, the length in bytes, and the modification time of the book that
  // the last step found, as storage reports them. These and Position() are
  // valid only until the next step.
  std::string_view Path() const noexcept { return {path_.data(), pathLength_}; }
  std::uint32_t Size() const noexcept { return size_; }
  std::uint32_t Modified() const noexcept { return modified_; }
  // The book's position in the listing of its folder, counted from 1. Every
  // file and folder counts.
  std::uint32_t Position() const noexcept { return listed_[depth_]; }

  // Adds the reason to `line` after a step has returned kFailed: "The check
  // cannot list /books: absent", or "The listing stopped: failed".
  void AddFailure(core::LogLine& line) const noexcept;

 private:
  Found OpenDirectory() noexcept;
  Found OpenFolder() noexcept;
  Found List() noexcept;
  Found EndDirectory() noexcept;

  core::Storage& storage_;
  core::TraceStream& stream_;
  std::string_view check_;

  Work work_ = Work::kOpenDirectory;
  core::StorageStatus failure_ = core::StorageStatus::kOk;
  // The directories that the walk is listing: the one that it searches, and one
  // folder in it. `listed_` is how many entries each has returned.
  std::array<core::DirectoryHandle, 2> listings_{core::kNoDirectory, core::kNoDirectory};
  std::array<std::uint32_t, 2> listed_{};
  std::size_t depth_ = 0;  // The index of the directory that the walk is listing now.
  bool inTopDirectory_ = false;
  bool foundHere_ = false;               // Whether the walk has found a book in this directory or in a folder in it.
  std::uint32_t foldersPassedOver_ = 0;  // Folders inside another folder.
  // The length of the part of the path before the name, in each of the two
  // directories. It includes the '/'.
  std::array<std::size_t, 2> prefixLengths_{};
  std::array<char, core::Storage::kMaxPath> path_{};
  std::size_t pathLength_ = 0;
  std::uint32_t size_ = 0;
  std::uint32_t modified_ = 0;
};

}  // namespace bn::checks
