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

// What the library shows of a book (library/library_screen.h).
struct BookRow {
  // The index has a record of the book. Its title is empty where the EPUB names
  // none, or could not be read. Of a book without a record, only its file's name
  // is known.
  bool known = false;
  // The book has never been opened. Where neither this nor `known` is set, the
  // index could not be read.
  bool isNew = false;
  // The record says where the book's cover is in the EPUB (ReadCover()).
  bool cover = false;
  std::string_view title = "";
  std::string_view author = "";
  // How much of the book had been read when it was last left, if the viewer
  // knew.
  std::optional<BookProgress::Share> share = std::nullopt;
  // The record was written from another file of that name, or from an earlier
  // version of this one, or it has no cover and other rules looked for one
  // (LibraryRecord::coverRules).
  bool changed = false;

  // Whether the title is to be read from the EPUB.
  bool NeedsTitle() const noexcept { return changed || (isNew && !known); }
};

// A record of the library's index. The texts view the slot that the record was
// loaded from.
struct LibraryRecord {
  std::string_view name = "";  // The EPUB's file name in the books folder.
  EpubStamp epub = {};         // The file that the record was written from.
  BookRow row = {};
  // The cover that the library found in the EPUB, or one that is not Shown(). Its
  // size of the EPUB is that of `epub`.
  EpubCover cover = {};
  // The version of the rules that looked for the cover.
  std::uint8_t coverRules = epub::kCoverRules;
};

// The version of the format that this reads and writes.
inline constexpr std::uint16_t kLibraryFormat = 3;
// The most bytes of each text that a record holds. A longer title or author is
// cut at a character. A book with a longer file name has no record.
inline constexpr std::size_t kLibraryNameBytes = 248;
inline constexpr std::size_t kLibraryTitleBytes = 120;
inline constexpr std::size_t kLibraryAuthorBytes = 64;
// The most bytes of the title of a part of the open book, which no record holds.
inline constexpr std::size_t kLibraryPartBytes = 120;

// Converts a record to a slot as the file holds it, and back. `read` says how
// recently the book was read: a later number is more recent, and 0 is a book
// that has never been opened.
// LoadLibraryRecord() returns false if the slot is not whole, or if a length or
// the percentage in it is out of range. `record.row.cover` says whether the slot
// has a cover.
void StoreLibraryRecord(const LibraryRecord& record, std::uint32_t read, core::Slot out) noexcept;
[[nodiscard]] bool LoadLibraryRecord(core::ConstSlot in, LibraryRecord& record, std::uint32_t& read) noexcept;

// The library's index: a file on the card with a record of 512 bytes for each
// book that the library has shown, so that it can show the book's title, its
// author and how much of it has been read without opening the book's own files.
//
// Only the open book's progress can change between two visits to the library.
// So the viewer writes nothing here as pages turn: the screen switcher passes
// the open book to SetOpen() as the library enters, and the index writes its
// record once the library has drawn its first page. The library passes each
// book that has never been opened to Add(), once, after it has read the title
// from the EPUB and found the cover there.
//
// Each record keeps the size and the time of the EPUB that it was written from,
// and the index compares them with the listing's as it reads a page's rows. An
// EPUB of another size is another book: its row is new, without a title. One of
// the same size and another time is most likely the same file copied again: its
// row keeps what the record has. Both rows are `changed` until Add() has their
// title, which then replaces the record.
//
// Each record also keeps the version of the rules that looked for the book's cover
// (epub::kCoverRules). Where a record has no cover and other rules looked for it,
// the row is `changed` too, and keeps what the record has, so the library reads
// that EPUB once more after an update that can find covers it did not find before.
//
// One pass over the file finds the place of the open book's record, and when each
// book was read, by which the library lists the books (BeginOrder()). It keeps a
// number of 16 bits for the name in each record. The rows of each page then cost
// a read of one sector for each book, however many records the file has.
// ReadStep() checks up to kTagsPerStep numbers and makes at most one read of
// up to kRecordsPerStep records. Save() and Add() write one record and sync.
//
// Each record is a slot (core/slot_file.h) in a sector of its own, so a power
// loss while one is being written loses that record and no other. A record that
// is not whole is a free place, which the next new book takes. A book removed
// from the card keeps its record until the file is full. Then a book that is
// opened takes the place of one that never was, or of the one read longest ago,
// and Add() adds no more.
//
// Everything it keeps of the books, and the memory for a read, are one object of
// about 8 KB, borrowed from the reader workspace, or from the heap where there
// is none. The names' numbers are on the heap, two bytes for each record. It
// holds both from SetOpen() or BeginRead() to Release(). Without the first,
// there are no rows and nothing is saved. Without the second, the rows of each
// page cost a pass over the file, and Add() adds nothing. It does not hold where the
// covers are: ReadCover() reads a record again.
//
// Used by one task at a time.
class LibraryIndex final {
 public:
  static constexpr std::string_view kPath = kLibraryIndexPath;
  static constexpr std::size_t kRecordsPerStep = 8;
  // Compare at most this many cached name tags with the page in one step.
  static constexpr std::size_t kTagsPerStep = 128;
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
  // the row and the record keep what the file has, if that is of an EPUB of the
  // same size. `record.epub` is what the book's bundle was built from. Its time
  // can be a computer's, so the index uses the listing's where the size is the
  // same. `part` is the title of the part of the book that the reader is in, such
  // as a chapter, for OpenPart(). The file does not have it.
  void SetOpen(const LibraryRecord& record, std::string_view part = "") noexcept;
  // Forgets the open book, saved or not: the card has changed.
  void ForgetOpen() noexcept;
  // The part of the open book that SetOpen() was given, or nothing without an open
  // book. It is there until the next SetOpen(), ForgetOpen() or Release().
  std::string_view OpenPart() const noexcept;

  // Begins a pass over the file from its start, for no rows, which gives `order`
  // room and adds to it each book that has been read. The library lists the
  // books in that order, so it does this first. `order` must outlast the reading.
  // Where the card fails, or there is no memory, `order` has only the books read
  // until then.
  void BeginOrder(ReadingOrder& order) noexcept;

  // Begins reading the records of `books`, the first kMostRows at most.
  // `books` must stay as they are while Add() or, until RowsKnown(),
  // ReadStep() is called. A pass over the file that is under way goes on.
  void BeginRead(std::span<const ListedBook> books) noexcept;
  // Does one step. Returns false once there is nothing left to read, for the
  // rows or of the file.
  bool ReadStep() noexcept;
  bool Reading() const noexcept { return reading_; }
  // Whether the rows are as known as reading will make them, which can be long
  // before the pass over the file ends.
  bool RowsKnown() const noexcept { return rowsKnown_; }
  // What is known of each of the books last read, in their order, once
  // RowsKnown(). They are there until the next BeginRead() or Release(), and
  // Add() changes them.
  std::span<const BookRow> Rows() const noexcept;

  // Whether what is known of the open book may differ from its record.
  bool OpenUnsaved() const noexcept { return unsaved_; }
  // Whether the open book has a record to write, and its place is known.
  bool SaveDue() const noexcept { return saveDue_; }
  // Writes it. A failure loses the record until the next visit.
  [[nodiscard]] core::StorageStatus Save() noexcept;

  // Whether Add() has room for a book, and knows which books have a record.
  bool CanAdd() const noexcept;
  // Whether a book of that name may have a record. It is wrong about one name in
  // 65,535 for each record, and never where the book has one.
  bool MayHold(std::string_view name) const noexcept;
  // Shows `record` in the row of its book, if the book has one that needs its
  // title, and writes it. The book has never been opened, and has no record
  // yet, which takes CanAdd(); or its row is `changed`, and then the new record
  // replaces the old one, and keeps what the row shows besides the title and
  // the author. The row shows it even where the card fails to store it, but then
  // has no cover.
  [[nodiscard]] core::StorageStatus Add(const LibraryRecord& record) noexcept;

  // Where the cover of the book at `row` is, whose row says that it has one.
  // Reads the book's record again: one read. Not while Reading(). Returns nothing
  // if the card fails, or the record is no longer the book's.
  [[nodiscard]] std::optional<EpubCover> ReadCover(std::size_t row) noexcept;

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
    bool isNew;
    bool cover;
    bool changed;
    // The place of the row's record, if it has one, and its number: a changed row
    // is to replace it.
    std::uint16_t at;
    std::uint32_t read;
  };
  struct Memory;
  static void Copy(const BookRow& row, Texts& texts) noexcept;
  static BookRow RowOf(const Texts& texts) noexcept;

  bool TakeMemory() noexcept;
  // Has the next BeginRead() begin the pass again.
  void ForgetPass() noexcept;
  // Opens the file and allocates the numbers. Returns false if the card failed.
  bool BeginPass() noexcept;
  bool PassDone() const noexcept { return passBegun_ && at_ == records_; }
  // The next record that the pass had read before BeginRead() whose number is
  // that of a name not known yet, or nothing if this step found none.
  std::optional<std::size_t> NextLookup() noexcept;
  // Reads `count` records from the place `at`, in one read.
  bool ReadRecords(std::size_t at, std::size_t count) noexcept;
  // Uses what the record at `at` in the file holds: for the open book, and for
  // the row of `book`.
  void Look(std::size_t at, core::ConstSlot slot) noexcept;
  void LookAtOpen(std::size_t at, const LibraryRecord& record, std::uint32_t read) noexcept;
  static void LookForRow(const ListedBook& book, std::size_t at, const LibraryRecord& record, std::uint32_t read,
                         Texts& texts) noexcept;
  // Whether the rows need nothing more from the file.
  bool RowsFound() const noexcept;
  void SettleRows(bool whole) noexcept;
  // Ends the reading, because there is nothing left to read, or the card failed.
  void EndRead(bool whole) noexcept;
  // Writes a record at `at`.
  core::StorageStatus Write(std::size_t at, const LibraryRecord& record, std::uint32_t read) noexcept;

  core::Storage& storage_;
  ReaderWorkspace* workspace_;
  WorkspacePtr<Memory> memory_;
  std::span<const ListedBook> books_;
  std::array<std::uint16_t, kMostRows> nameTags_{};
  bool openShown_ = false;  // The open book is one of them.
  // A read of whole records goes straight to the memory above, so the file's
  // own buffer can be small.
  std::array<std::uint8_t, 64> buffer_{};
  core::BlockFile file_{buffer_};
  bool reading_ = false;
  bool rowsKnown_ = false;
  // The pass over the file: whether it has begun, how many records it has read,
  // how many there are, and the number of the name in each that it has read.
  bool passBegun_ = false;
  std::size_t at_ = 0;
  std::size_t records_ = 0;
  std::unique_ptr<std::uint16_t[]> tags_;
  std::size_t tagRoom_ = 0;
  // Where the pass adds the books that have been read, if it does.
  ReadingOrder* order_ = nullptr;
  // Which of the records read before BeginRead() come next, up to which.
  std::size_t lookAt_ = 0;
  std::size_t lookEnd_ = 0;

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
