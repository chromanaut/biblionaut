#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/storage.h"
#include "core/trace_stream.h"

namespace bn::reader {
class LogLine;
}  // namespace bn::reader

namespace bn::checks {

// Finds the books on a card for a check that works through all of them (the
// book check and the import check), one call to storage a step.
//
// A book is a file that reader::IsBookName() accepts. The walk looks in
// /books and in each folder in it, one level down and no further, in the
// order in which storage lists them. If there is no /books, or no book in it,
// the walk looks in the top directory and its folders instead. It skips a
// folder whose name begins with a dot, since computers and other firmware
// keep such folders for themselves, and a folder whose name leaves no room in
// a path for a book's name.
//
// The walk logs where it looks instead of /books, and how many folders it
// skipped because they are inside a folder. The check logs everything else.
class BookWalk {
 public:
  // What a step did.
  enum class Found : std::uint8_t {
    kNothing,  // No book yet: the next step continues.
    kBook,     // Path() and the functions after it describe a book.
    kNoMore,   // Every book has been found. The walk is over.
    kFailed,   // Storage failed (AddFailure()). The walk is over.
  };
  // What the next step does.
  enum class Work : std::uint8_t { kOpenDirectory, kOpenFolder, kList };

  // `check` is the name that begins each line the walk logs, such as "book
  // check". The caller owns everything passed in, which outlives the walk.
  BookWalk(core::Storage& storage, core::TraceStream& stream, std::string_view check) noexcept
      : storage_(storage), stream_(stream), check_(check) {}

  BookWalk(const BookWalk&) = delete;
  BookWalk& operator=(const BookWalk&) = delete;
  ~BookWalk() { Close(); }

  // Starts from the beginning.
  void Begin() noexcept;
  // Makes at most one call to storage that opens a directory or reads one
  // entry of it. Call it after Begin(), until the walk is over.
  Found Step() noexcept;
  Work Next() const noexcept { return work_; }
  // Closes the directories that the walk is listing: at most two at once.
  void Close() noexcept;

  // The book that the last step found: its path, its length in bytes, and when
  // it was last modified, as storage reports them. These and Position() hold
  // only until the next step, which reads another name into the path.
  std::string_view Path() const noexcept { return {path_.data(), pathLength_}; }
  std::uint32_t Size() const noexcept { return size_; }
  std::uint32_t Modified() const noexcept { return modified_; }
  // Its position in the listing of its folder, counted from 1, with every file
  // and folder counted.
  std::uint32_t Position() const noexcept { return listed_[depth_]; }

  // Once a step has returned kFailed, adds what failed to `line`: "The check
  // cannot list /books: absent", or "The listing stopped: failed".
  void AddFailure(reader::LogLine& line) const noexcept;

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
  // The directories that the walk is listing: the one it looks for books in,
  // and one folder in it at a time; and how many entries each has returned.
  std::array<core::DirectoryHandle, 2> listings_{core::kNoDirectory, core::kNoDirectory};
  std::array<std::uint32_t, 2> listed_{};
  std::size_t depth_ = 0;  // Which of the two the walk is listing.
  bool inTopDirectory_ = false;
  bool foundHere_ = false;               // A book, in this directory or a folder in it.
  std::uint32_t foldersPassedOver_ = 0;  // Folders inside a folder.
  // The path of a book is its directory's path, a '/', and its name. These are
  // the lengths of the part before the name in each of the two directories.
  std::array<std::size_t, 2> prefixLengths_{};
  std::array<char, core::Storage::kMaxPath> path_{};
  std::size_t pathLength_ = 0;
  std::uint32_t size_ = 0;
  std::uint32_t modified_ = 0;
};

}  // namespace bn::checks
