#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "core/block_file.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "reader/book_progress.h"
#include "reader/card_paths.h"
#include "reader/workspace.h"

namespace bn::reader {

// What the library shows of a book (reader/library_screen.h). Only a book that
// has been opened is known: nothing but its file's name is known of another.
struct BookRow {
  bool known = false;
  // The whole index was read, and holds no record of the book. Where neither
  // this nor `known` is set, the index could not be read.
  bool isNew = false;
  std::string_view title = "";
  std::string_view author = "";
  // How much of the book had been read when it was last left, if the viewer
  // knew.
  std::optional<BookProgress::Share> share = std::nullopt;
};

// A record of the library's index. The texts view the slot that the record was
// loaded from.
struct LibraryRecord {
  std::string_view name = "";  // The EPUB's file name in the books folder.
  BookRow row = {};
};

// The version of the format that this reads and writes.
inline constexpr std::uint16_t kLibraryFormat = 1;
// The most bytes of each text that a record holds. A longer title or author is
// cut at a character. A book with a longer file name has no record.
inline constexpr std::size_t kLibraryNameBytes = 248;
inline constexpr std::size_t kLibraryTitleBytes = 120;
inline constexpr std::size_t kLibraryAuthorBytes = 64;

// Converts a record to a slot as the file holds it, and back. `read` says how
// recently the book was read: a later number is more recent.
// LoadLibraryRecord() returns false if the slot is not whole, or if a length or
// the percentage in it is out of range.
void StoreLibraryRecord(const LibraryRecord& record, std::uint32_t read, core::Slot out) noexcept;
[[nodiscard]] bool LoadLibraryRecord(core::ConstSlot in, LibraryRecord& record, std::uint32_t& read) noexcept;

// The library's index: a file on the card with a record of 512 bytes for each
// book that has been opened, so that the library can show a book's title, its
// author and how much of it has been read without opening the book's own files.
//
// Only the open book's progress can change between two visits to the library.
// So the viewer writes nothing here as pages turn: the shell passes the open
// book to SetOpen() as the library enters, and the index writes its record once
// the library has drawn its first page.
//
// One pass over the file finds the records of the rows on a page and the place
// of the open book's record. ReadStep() makes one read of at most
// kRecordsPerStep records. Save() writes one record and syncs.
//
// Each record is a slot (core/slot_file.h) in a sector of its own, so a power
// loss while one is being written loses that record and no other. A record that
// is not whole is a free place, which the next new book takes. A book removed
// from the card keeps its record until the file is full, and then a new book
// takes the place of the one read longest ago.
//
// Everything it keeps of the books, and the memory for a read, are one object of
// about 8 KB, borrowed from the reader workspace, or from the heap where there
// is none. It holds the object from SetOpen() or BeginRead() to Release().
// Without it, there are no rows and nothing is saved.
//
// Used by one task at a time.
class LibraryIndex final {
 public:
  static constexpr std::string_view kPath = kLibraryIndexPath;
  static constexpr std::size_t kRecordsPerStep = 8;
  // The most rows it reads at once, and the most records in the file.
  static constexpr std::size_t kMostRows = 16;
  static constexpr std::size_t kMostRecords = 4096;

  // The memory that it borrows, with room to align it.
  static std::size_t MemoryBytes() noexcept;

  explicit LibraryIndex(core::Storage& storage, ReaderWorkspace* workspace = nullptr) noexcept;
  LibraryIndex(const LibraryIndex&) = delete;
  LibraryIndex& operator=(const LibraryIndex&) = delete;
  ~LibraryIndex();

  // Copies what is known of the open book, which its own row then shows, and
  // which Save() writes. Where the viewer did not know how much had been read,
  // the row and the record keep what the file has.
  void SetOpen(const LibraryRecord& record) noexcept;
  // Forgets the open book, saved or not: the card has changed.
  void ForgetOpen() noexcept;

  // Begins reading the records of the books named, the first kMostRows at most.
  // `names` must stay as they are until ReadStep() returns false.
  void BeginRead(std::span<const std::string> names) noexcept;
  // Does one step. Returns false once the rows are as known as they will be.
  bool ReadStep() noexcept;
  // What is known of each book among the names last read, in their order. They
  // are there until the next BeginRead() or Release().
  std::span<const BookRow> Rows() const noexcept;

  // Whether what is known of the open book may differ from its record.
  bool OpenUnsaved() const noexcept { return unsaved_; }
  // Whether the open book has a record to write, and its place is known.
  bool SaveDue() const noexcept { return saveDue_; }
  // Writes it. A failure loses the record until the next visit.
  [[nodiscard]] core::StorageStatus Save() noexcept;

  // Returns the memory, and forgets the rows and the open book.
  void Release() noexcept;

 private:
  // The texts of a row, and the rest of what is known of its book.
  struct Texts {
    std::array<char, kLibraryTitleBytes> title;
    std::array<char, kLibraryAuthorBytes> author;
    std::uint8_t titleBytes;
    std::uint8_t authorBytes;
    std::uint8_t percent;
    bool hasShare;
    bool exact;
    bool known;
  };
  struct Memory;
  static void Copy(const BookRow& row, Texts& texts) noexcept;
  static BookRow RowOf(const Texts& texts) noexcept;

  bool TakeMemory() noexcept;
  // Uses what the record at `at` in the file holds.
  void Look(std::size_t at, core::ConstSlot slot) noexcept;
  // Ends the pass. The open book's record has a place only where the pass read
  // the whole file.
  void EndRead(bool whole) noexcept;

  core::Storage& storage_;
  ReaderWorkspace* workspace_;
  WorkspacePtr<Memory> memory_;
  std::span<const std::string> names_;
  // A read of whole records goes straight to the memory above, so the file's
  // own buffer can be small.
  std::array<std::uint8_t, 64> buffer_{};
  core::BlockFile file_{buffer_};
  bool reading_ = false;
  std::size_t at_ = 0;
  std::size_t records_ = 0;

  // Whether what is known of the open book has yet to be written.
  bool unsaved_ = false;
  bool saveDue_ = false;
  // What the pass has found: the place of the open book's record, whether the
  // record already holds what Save() would write, the first free place, the
  // record read longest ago, and the latest number.
  std::optional<std::size_t> openAt_;
  bool openSame_ = false;
  std::uint32_t openRead_ = 0;
  std::optional<std::size_t> freeAt_;
  std::size_t oldestAt_ = 0;
  std::uint32_t oldestRead_ = 0;
  std::uint32_t latestRead_ = 0;
};

}  // namespace bn::reader
