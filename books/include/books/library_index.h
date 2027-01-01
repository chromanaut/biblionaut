#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

#include "books/book_progress.h"
#include "books/card_paths.h"
#include "books/epub_cover.h"
#include "books/listed_book.h"
#include "books/reading_order.h"
#include "books/workspace.h"
#include "core/block_file.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "epub/package.h"

namespace bn::reader {

// The contents of a book's row in the library (library/library_screen.h).
struct BookRow {
  // Whether the index has a record of the book. The title is empty if the EPUB
  // names none or is damaged, or if the record is for an EPUB of another size.
  bool known = false;
  // Whether the book has never been opened. If this and `known` are false, the
  // index could not read the file, and the row shows only the EPUB's file name.
  bool isNew = false;
  // Whether the record holds the location of the book's cover (ReadCover()).
  bool cover = false;
  std::string_view title = "";
  std::string_view author = "";
  // How much of the book the reader had read when they last left it, if the
  // viewer knew.
  std::optional<BookProgress::Share> share = std::nullopt;
  // Whether the library must read the EPUB again to replace the record. Either
  // the EPUB's size or time differs from the record's, or the record has no
  // cover and comes from different cover rules (LibraryRecord::coverRules).
  bool changed = false;

  // Returns whether the library must read the title from the EPUB.
  bool NeedsTitle() const noexcept { return changed || (isNew && !known); }
};

// A record of the library's index. After LoadLibraryRecord(), the texts point
// into the slot.
struct LibraryRecord {
  std::string_view name = "";  // The EPUB's file name in the books folder.
  EpubStamp epub = {};         // The file that the record was written from.
  BookRow row = {};
  // The location of the cover. Its Shown() is false if the record has none. A
  // record stores the EPUB's size only once, so a loaded cover has the size
  // from `epub`.
  EpubCover cover = {};
  // The version of the rules by which the package reader looked for the cover.
  std::uint8_t coverRules = epub::kCoverRules;
};

// The version of the file's format.
inline constexpr std::uint16_t kLibraryFormat = 3;
// The most bytes of each text in a record. The index cuts a longer title or
// author at the end of a character, and keeps no record for a longer file name.
inline constexpr std::size_t kLibraryNameBytes = 248;
inline constexpr std::size_t kLibraryTitleBytes = 120;
inline constexpr std::size_t kLibraryAuthorBytes = 64;
// The most bytes that the index keeps of the title of a part of the open book
// (OpenPart()). No record holds that title.
inline constexpr std::size_t kLibraryPartBytes = 120;

// Converts a record to a slot of the file, and back. `read` is how recently the
// book was read: a later number is more recent, and 0 is a book that has never
// been opened. LoadLibraryRecord() returns false if the slot's checksum is
// wrong, or if a length or the percentage is out of range.
void StoreLibraryRecord(const LibraryRecord& record, std::uint32_t read, core::Slot out) noexcept;
[[nodiscard]] bool LoadLibraryRecord(core::ConstSlot in, LibraryRecord& record, std::uint32_t& read) noexcept;

// A file on the card with a record of each book's title, author, and progress,
// so that the library can list the books without opening their own files.
// docs/library-index.md explains the design and the file.
//
// When the library opens, call SetOpen() for the open book, and then
// BeginOrder() and ReadStep() until it returns false. For each page, call
// BeginRead(), and ReadStep() until RowsKnown(). Call Save() once SaveDue(),
// and Add() for each row that NeedsTitle(). Call Release() when the library
// closes.
//
// A step makes at most one read, of at most kRecordsPerStep records. Save() and
// Add() open the file, write one record, sync, and close the file in one call.
//
// The index borrows memory from the workspace's Check() region, or allocates it
// on the heap if there is no workspace. If that fails, the index has no rows
// and saves nothing. It also allocates a tag of two bytes on the heap for each
// record. If that fails, each page costs a pass over the file, and Add() stores
// no new books.
//
// Used by one task at a time.
class LibraryIndex final {
 public:
  static constexpr std::string_view kPath = kLibraryIndexPath;
  static constexpr std::size_t kRecordsPerStep = 8;
  // The most name tags that a step compares with the page.
  static constexpr std::size_t kTagsPerStep = 128;
  static constexpr std::size_t kMostRows = 16;       // On a page.
  static constexpr std::size_t kMostRecords = 4096;  // In the file.

  // Returns the size of the memory that the index borrows, with space to align
  // it.
  static std::size_t MemoryBytes() noexcept;

  explicit LibraryIndex(core::Storage& storage, ReaderWorkspace* workspace = nullptr) noexcept;
  LibraryIndex(const LibraryIndex&) = delete;
  LibraryIndex& operator=(const LibraryIndex&) = delete;
  ~LibraryIndex();

  // Copies the data of the open book, which its row then shows and Save()
  // writes. If `record.row.share` is empty, the index keeps the progress from
  // the book's record in the file, if that record is for an EPUB of the same
  // size. `record.epub` comes from the book's bundle. If the listing has an
  // EPUB of the same size, the index uses the time from the listing. `part` is
  // the title of the part of the book that the reader is in, such as a chapter,
  // for OpenPart().
  void SetOpen(const LibraryRecord& record, std::string_view part = "") noexcept;
  // Discards the open book, even if Save() has not written it, and everything
  // that the index has read from the file.
  void ForgetOpen() noexcept;
  // Returns the `part` from SetOpen(), or nothing if there is no open book. The
  // text is valid until the next SetOpen(), ForgetOpen(), or Release().
  std::string_view OpenPart() const noexcept;

  // Begins a pass over the file. The pass adds each book that has been read to
  // `order`, which must outlast the pass. If the card fails or the index has no
  // memory, `order` has only the books that the pass reached.
  void BeginOrder(ReadingOrder& order) noexcept;

  // Begins reading the records of `books`, or of the first kMostRows of them.
  // `books` must stay unchanged until RowsKnown(), and during every later call
  // to Add() or ReadCover(). If a pass over the file has not ended, it
  // continues.
  void BeginRead(std::span<const ListedBook> books) noexcept;
  // Does one step. Returns false once the rows are known and the pass has
  // ended, or if the card fails.
  bool ReadStep() noexcept;
  bool Reading() const noexcept { return reading_; }
  // Returns whether Rows() is complete. This can be long before the pass over
  // the file ends.
  bool RowsKnown() const noexcept { return rowsKnown_; }
  // Returns a row for each book from BeginRead(), in the same order, once
  // RowsKnown(). The rows are valid until the next BeginRead() or Release(),
  // and Add() changes them.
  std::span<const BookRow> Rows() const noexcept;

  // Returns whether the data of the open book may differ from its record.
  bool OpenUnsaved() const noexcept { return unsaved_; }
  // Returns whether Save() has a record to write. This is false until the pass
  // over the file has ended.
  bool SaveDue() const noexcept { return saveDue_; }
  // Writes the open book's record. If this fails, SaveDue() is false until
  // another pass over the file has ended.
  [[nodiscard]] core::StorageStatus Save() noexcept;

  // Returns whether the pass has ended and the file has space for a new book.
  bool CanAdd() const noexcept;
  // Returns whether the records read so far may include a book of that name. If
  // the name has no record, each record read can still make this true, with a
  // chance of 1 in 65,535.
  bool MayHold(std::string_view name) const noexcept;
  // Writes `record` for a new book without a record, which requires CanAdd(),
  // or for a book whose row is `changed`. For a changed row, the new record
  // replaces the old record, but keeps the book's progress. If the book is on
  // the page, its row shows the new title and author even if the write fails,
  // but has a cover only if the write succeeds.
  [[nodiscard]] core::StorageStatus Add(const LibraryRecord& record) noexcept;

  // Reads the location of a cover from the record of the book at `row`, in one
  // read. Call this only while Reading() is false, for a row whose `cover` is
  // true. Returns nothing if the card fails, or if the record belongs to
  // another book.
  [[nodiscard]] std::optional<EpubCover> ReadCover(std::size_t row) noexcept;

  // Returns the memory, and discards the rows and the open book.
  void Release() noexcept;

 private:
  // The data of a row, with its own copies of the texts.
  struct Texts {
    std::array<char, kLibraryTitleBytes> title;
    std::array<char, kLibraryAuthorBytes> author;
    std::uint8_t titleBytes;
    std::uint8_t authorBytes;
    std::uint8_t percent;
    bool hasShare;
    bool exact;
    bool known;
    bool isNew;
    bool cover;
    bool changed;
    std::uint16_t at;    // The position of the row's record, if it has one.
    std::uint32_t read;  // How recently the book was read, for the record that replaces a changed one.
  };
  struct Memory;
  static void Copy(const BookRow& row, Texts& texts) noexcept;
  static BookRow RowOf(const Texts& texts) noexcept;

  bool TakeMemory() noexcept;
  // Discards the results of the pass, so that the next BeginRead() begins
  // another.
  void ForgetPass() noexcept;
  // Opens the file and allocates the tags. Returns false if the card fails.
  bool BeginPass() noexcept;
  bool PassDone() const noexcept { return passBegun_ && at_ == records_; }
  // Compares at most kTagsPerStep tags with the rows that have no record yet,
  // among the records that the pass had read before BeginRead(). Returns the
  // position of the next match, or nothing if this step finds none.
  std::optional<std::size_t> NextLookup() noexcept;
  // Reads `count` records from position `at`, in one read.
  bool ReadRecords(std::size_t at, std::size_t count) noexcept;
  // Look() processes the record at position `at`. It calls LookAtOpen() if the
  // record is the open book's, and LookForRow() if it belongs to a row.
  void Look(std::size_t at, core::ConstSlot slot) noexcept;
  void LookAtOpen(std::size_t at, const LibraryRecord& record, std::uint32_t read) noexcept;
  static void LookForRow(const ListedBook& book, std::size_t at, const LibraryRecord& record, std::uint32_t read,
                         Texts& texts) noexcept;
  // Returns whether the rows need no more records.
  bool RowsFound() const noexcept;
  // Fills in Rows(). `whole` is whether the pass has read every record, and a
  // book without a record is therefore new.
  void SettleRows(bool whole) noexcept;
  // Ends the work that BeginRead() began. `whole` is false if the card failed.
  void EndRead(bool whole) noexcept;
  core::StorageStatus Write(std::size_t at, const LibraryRecord& record, std::uint32_t read) noexcept;

  core::Storage& storage_;
  ReaderWorkspace* workspace_;
  WorkspacePtr<Memory> memory_;
  std::span<const ListedBook> books_;
  std::array<std::uint16_t, kMostRows> nameTags_{};
  bool openShown_ = false;  // Whether books_ includes the open book.
  // The file's buffer can be small, because BlockFile reads whole records
  // directly into memory_.
  std::array<std::uint8_t, 64> buffer_{};
  core::BlockFile file_{buffer_};
  bool reading_ = false;
  bool rowsKnown_ = false;
  // The pass over the file.
  bool passBegun_ = false;
  std::size_t at_ = 0;                     // How many records the pass has read.
  std::size_t records_ = 0;                // How many records the file has.
  std::unique_ptr<std::uint16_t[]> tags_;  // A 16-bit hash of the name in each record that the pass has read.
  std::size_t tagRoom_ = 0;
  ReadingOrder* order_ = nullptr;  // The order that the pass fills in, or null.
  // The range of tags that NextLookup() has yet to compare.
  std::size_t lookAt_ = 0;
  std::size_t lookEnd_ = 0;

  bool unsaved_ = false;
  bool saveDue_ = false;
  // The results of the pass.
  std::optional<std::size_t> openAt_;  // The position of the open book's record.
  bool openSame_ = false;              // Whether that record already holds what Save() would write.
  std::uint32_t openRead_ = 0;
  std::optional<std::size_t> freeAt_;  // The first free position.
  std::size_t oldestAt_ = 0;           // The record of the book read longest ago.
  std::uint32_t oldestRead_ = 0;
  std::uint32_t latestRead_ = 0;
};

}  // namespace bn::reader
