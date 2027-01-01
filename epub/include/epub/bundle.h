#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "epub/zip.h"

// A bundle is the file on the card that holds an imported book. Each book has
// its own bundle. BundleMaker creates the file, and Bundle opens it, reads it,
// and adds chapters to it. docs/bundle.md describes the format, how a chapter
// that was added survives a power loss, and how much a commit writes.
//
// The file is a header page, five tables about the book, two slots that each
// hold a record of every chapter, and the chapters' segments. A segment is a
// run of bytes that this header does not interpret (epub/segment.h does).
//
// Both classes work in steps: a call begins the work, and the caller then calls
// Step() until it returns false. A step reads at most one page of the file,
// writes at most one, and syncs at most once. Each request ends in a
// BundleStatus, whatever bytes the file holds.

namespace bn::epub {

// How a request to a bundle ended.
enum class BundleStatus : std::uint8_t {
  kOk = 0,
  kNotBundle,     // The file is too short to be a bundle, or does not begin as one does.
  kOtherVersion,  // It is a bundle of another version of the format.
  // A checksum does not match, or a value cannot be valid. If opening or the
  // check of a table ends in this, make the bundle again. A read of a record
  // can also end in this if the card returned wrong bytes once.
  kDamaged,
  kStoreFailed,  // Storage failed, or returned wrong bytes to a commit.
  kTooBig,       // The book has more than the format has room for.
  // The caller made an invalid request. For example, it requested a record that
  // does not exist, read while work was in progress, committed a segment that
  // does not begin at DataEnd(), or wrote the tables out of order.
  kMisused,
};

// Returns the name of a status, for diagnostics: "ok", "not a bundle", ...
const char* BundleStatusName(BundleStatus status) noexcept;

inline constexpr std::size_t kBundlePageBytes = 4096;
inline constexpr std::size_t kBundleSectorBytes = 512;
// The only version of the format that this code reads. Raise it when you change
// the bytes that a bundle or a segment holds.
inline constexpr std::uint16_t kBundleFormat = 12;
// The sizes of a file's record in the spine and pictures tables, of a
// chapter's record in a slot, and of what a slot holds besides its records.
inline constexpr std::size_t kBundleFileBytes = 24;
inline constexpr std::size_t kBundleChapterBytes = 88;
inline constexpr std::size_t kBundleSlotOtherBytes = 24;
// The classes of font family by which the bundle counts a chapter's text.
inline constexpr std::size_t kBundleClasses = 6;
inline constexpr std::size_t kBundleMadeByBytes = 32;
// The most documents, pictures, and entries of the table of contents that a
// bundle can hold.
inline constexpr std::size_t kBundleMostOfEach = 65535;

// The tables, in the order they are in the file.
enum class BundleTable : std::uint8_t {
  kStrings = 0,  // The book's title, author, language, and identifier.
  kSpine,        // A record of kBundleFileBytes for each document of the spine.
  kPictures,     // The same for each picture.
  kContents,     // The entries of the table of contents.
  kPaths,        // The path of each document and picture, as a hash (BundlePathsBytes()).
};
inline constexpr std::size_t kBundleTables = 5;
// Returns the name of a table, for diagnostics: "strings", "spine", ...
const char* BundleTableName(BundleTable table) noexcept;

// The size of the hash of a path in the paths table.
inline constexpr std::size_t kBundlePathBytes = 6;
// Returns the size of the paths table: a hash for each document of the spine, a
// hash for each picture, and a bit for each document.
constexpr std::size_t BundlePathsBytes(std::size_t documents, std::size_t pictures) noexcept {
  return ((documents + pictures) * kBundlePathBytes) + ((documents + 7) / 8);
}

// The strings of the strings table, in their order.
enum class BundleString : std::uint8_t {
  kTitle = 0,
  kAuthor,
  kLanguage,
  kIdentifier,
};
inline constexpr std::size_t kBundleStrings = 4;

// The book and the making of its bundle, as the header page records them.
struct BundleBook {
  // The rules that the importer followed: kImportTextRules and kImportVersion
  // (epub/chapter_import.h).
  std::uint16_t textRules = 0;
  std::uint16_t importer = 0;
  // The EPUB that the bundle was built from: its size, when it was last
  // written (core::FileInfo::modified), and the checksum of the bytes of its
  // ZIP directory (ZipDirectorySum).
  std::uint32_t epubBytes = 0;
  std::uint32_t epubModified = 0;
  std::uint32_t epubDirectoryChecksum = 0;
  // The checksum of the data that the package reader read from the book
  // (epub/package_digest.h).
  std::uint32_t packageChecksum = 0;
  // How many records the spine, pictures, and contents tables hold.
  std::uint16_t documents = 0;
  std::uint16_t pictures = 0;
  std::uint16_t contents = 0;
  // The faults that BookBundler found in the book, as bits that
  // epub/book_bundle.h defines.
  std::uint16_t amiss = 0;
  // The program that built the bundle: a version, as text, padded with
  // zeros.
  std::array<char, kBundleMadeByBytes> madeBy{};

  bool operator==(const BundleBook& other) const noexcept = default;
};

// A file of the book, as the spine and pictures tables record it: where it is
// in the EPUB, and two bytes whose values epub/book_bundle.h defines.
struct BundleFile {
  ZipEntry entry;
  std::uint8_t kind = 0;
  std::uint8_t flags = 0;
};

// The import state of a file that the spine lists.
enum class ChapterState : std::uint8_t {
  kNotImported = 0,
  kWhole,        // Imported to its end.
  kCutShort,     // Imported as far as the importer could read it.
  kNotDocument,  // The file is not XHTML, but a picture, for example. There is nothing to import.
  kRefused,      // The importer could not read any of it, for example because the EPUB lacks the file.
  kStarted,      // Only its start is imported, for a page that a reader waited for.
};
inline constexpr std::size_t kChapterStates = 6;

// Returns whether the importer has nothing left to import of a document in this
// state.
constexpr bool IsImported(ChapterState state) noexcept {
  return state != ChapterState::kNotImported && state != ChapterState::kStarted;
}

// Returns whether a chapter in this state has a segment to read: all of its
// text, or its text up to where the importer stopped.
constexpr bool HoldsText(ChapterState state) noexcept {
  return state == ChapterState::kWhole || state == ChapterState::kCutShort || state == ChapterState::kStarted;
}

// Returns the name of a state, for diagnostics: "not imported", "whole", ...
const char* ChapterStateName(ChapterState state) noexcept;

// A chapter's record.
struct BundleChapter {
  ChapterState state = ChapterState::kNotImported;
  // The reason that the chapter was cut short or refused: an ImportReason as a
  // number (epub/import_reason.h).
  std::uint8_t reason = 0;
  // How many things the importer left out of the chapter, such as content past
  // a limit, the text in a drawing, or a named character that HTML does not
  // define. The count stops at 65,535.
  std::uint16_t leftOut = 0;
  // The offset and the length of its segment in the file, and the offset, the
  // length, and the checksum of the directory in the segment. All of these are
  // zero for a chapter that has no segment.
  std::uint32_t segmentOffset = 0;
  std::uint32_t segmentBytes = 0;
  std::uint32_t directoryOffset = 0;
  std::uint32_t directoryBytes = 0;
  std::uint32_t directoryChecksum = 0;
  // Its length in blocks, and in characters, of which each byte of UTF-8 text
  // counts as one (epub/segment.h).
  std::uint32_t blocks = 0;
  std::uint32_t characters = 0;
  // The length of its running text by class of font family.
  std::array<std::uint32_t, kBundleClasses> classCharacters{};
  // The characters that it uses: a bit for each 256 consecutive code points up
  // to U+FFFF, from the lowest bit of the first byte. The last bit also
  // represents every character above U+FFFF.
  std::array<std::uint8_t, 32> characterRows{};

  bool operator==(const BundleChapter& other) const noexcept = default;
};

// These convert the records to and from their bytes in the file.
// LoadBundleChapter() returns false for a state that does not exist.
void StoreBundleFile(const BundleFile& file, std::span<std::uint8_t, kBundleFileBytes> out) noexcept;
BundleFile LoadBundleFile(std::span<const std::uint8_t, kBundleFileBytes> in) noexcept;
void StoreBundleChapter(const BundleChapter& chapter, std::span<std::uint8_t, kBundleChapterBytes> out) noexcept;
[[nodiscard]] bool LoadBundleChapter(std::span<const std::uint8_t, kBundleChapterBytes> in,
                                     BundleChapter& chapter) noexcept;

// Returns the length of each slot for a book of `documents` documents, in
// bytes. It is a whole number of pages.
std::uint32_t BundleSlotBytes(std::size_t documents) noexcept;

// The totals of the chapters' records.
struct BundleTotals {
  // The chapters that the importer has not finished (IsImported() is false).
  // They include each chapter of which only the start is imported (kStarted).
  std::uint32_t notImported = 0;
  // The length of all the other chapters, from which the viewer computes how
  // far the reader is in the book.
  std::uint64_t characters = 0;
  // The running text of every chapter, including those only started. The
  // choice of the body text's face depends on it (layout/reading_choices.h).
  std::array<std::uint64_t, kBundleClasses> classCharacters{};

  bool operator==(const BundleTotals& other) const noexcept = default;
};

// Creates a bundle in a new, empty file that the caller has opened for creation
// (OpenMode::kCreate):
//
//   Begin(file)
//   for each table, in the order of BundleTable:
//     BeginTable(table), then Write() or WriteFile() as often as needed
//   Finish(book), then Step() until it returns false
//
// Nothing else may use the file until then. BundleMaker writes the header page
// last, so if the creation is cut short before that, the file is not a bundle
// (kNotBundle). If the power fails after that, but before the sync, the file
// can fail a checksum (kDamaged).
//
// Used by one task.
class BundleMaker {
 public:
  // `page` must be kBundlePageBytes long, and aligned to four bytes. The caller
  // owns it, and must keep it alive and unchanged while this object is in use.
  explicit BundleMaker(std::span<std::uint8_t> page) noexcept;

  BundleMaker(const BundleMaker&) = delete;
  BundleMaker& operator=(const BundleMaker&) = delete;
  ~BundleMaker() = default;

  // Starts the bundle without writing to the file.
  [[nodiscard]] BundleStatus Begin(core::BlockFile& file) noexcept;

  // Start tables in BundleTable order. The first call writes a page of
  // zeros to reserve space for the header.
  [[nodiscard]] BundleStatus BeginTable(BundleTable table) noexcept;
  // Returns true if Write() would fill the page and send it to storage.
  bool FillsPage(std::size_t bytes) const noexcept { return bytes >= page_.size() - filled_; }

  // These add bytes, or a file's record, to the current table, and write each
  // page when it is full.
  [[nodiscard]] BundleStatus Write(std::span<const std::uint8_t> bytes) noexcept;
  [[nodiscard]] BundleStatus WriteFile(const BundleFile& file) noexcept;

  // Ends the tables. `book` describes the book, and the caller knows some of it
  // only after it has written the tables. Returns kMisused, and changes
  // nothing, if the caller has not begun every table, or if the size of the
  // spine, pictures, or paths table does not match the numbers of documents and
  // pictures in `book`.
  [[nodiscard]] BundleStatus Finish(const BundleBook& book) noexcept;
  // Writes the next page of the slots, or the header page, or syncs. Returns
  // true if there is more to do. Once it returns false, Status() returns the
  // result.
  [[nodiscard]] bool Step() noexcept;

  // After Begin() succeeds, returns kOk until a write or a sync fails, or the
  // tables become too large. A later call that returns kMisused does not change
  // this status.
  BundleStatus Status() const noexcept { return status_; }

 private:
  enum class Stage : std::uint8_t { kIdle, kTables, kSlots, kHeader, kSync, kDone };

  BundleStatus Fail(BundleStatus status) noexcept;
  // Writes the page at `offset`.
  bool WritePage(std::uint32_t offset) noexcept;
  void FillSlotPage() noexcept;
  void FillHeaderPage() noexcept;

  std::span<std::uint8_t> page_;
  core::BlockFile* file_ = nullptr;
  BundleBook book_;
  BundleStatus status_ = BundleStatus::kMisused;
  Stage stage_ = Stage::kIdle;

  // The tables: how many the caller has begun, and where each begins, how long
  // it is, and its checksum so far.
  std::size_t tablesBegun_ = 0;
  std::array<std::uint32_t, kBundleTables> tableOffset_{};
  std::array<std::uint32_t, kBundleTables> tableBytes_{};
  std::array<std::uint32_t, kBundleTables> tableChecksum_{};
  // How much of the page is filled, and where in the file the page goes.
  std::size_t filled_ = 0;
  std::uint32_t pageOffset_ = 0;

  // The offset of the first slot, the length of a slot, and the length in use.
  // Then the slot that BundleMaker is writing: its number, the number of bytes
  // done, and their checksum.
  std::uint32_t slotOffset_ = 0;
  std::uint32_t slotBytes_ = 0;
  std::uint32_t slotUsed_ = 0;
  std::size_t slot_ = 0;
  std::uint32_t slotDone_ = 0;
  std::uint32_t slotChecksum_ = 0;
};

// An open bundle, in a file that the caller has opened for reading
// (OpenMode::kRead) or for adding chapters (OpenMode::kUpdate). The BlockFile
// must stay alive for as long as this object uses it. While no work is
// in progress, the caller may reopen the same file in that BlockFile, in the
// other mode.
//
// While the bundle is open, only the code that writes a new segment at
// DataEnd() may write to the file, between two calls to this object. A commit
// does not check what the older slot holds, and a slot that other code has
// changed fails its checksum.
//
// Opening checks the header page and the slot in force, but not the tables: a
// read of a table that Check() has not checked returns whatever the file holds.
//
// Used by one task.
class Bundle {
 public:
  // `page` must be kBundlePageBytes long, and aligned to four bytes. The caller
  // owns it, and must keep it alive while this object is in use. The open
  // bundle keeps a page of a slot there between pieces of work, so other code
  // may use the page only while no bundle is open.
  explicit Bundle(std::span<std::uint8_t> page) noexcept;

  Bundle(const Bundle&) = delete;
  Bundle& operator=(const Bundle&) = delete;
  ~Bundle() = default;

  // Closes the open bundle, if any, and begins to open the bundle in `file`.
  // Then call Step().
  [[nodiscard]] BundleStatus BeginOpen(core::BlockFile& file) noexcept;
  // Opens the bundle in one call, for a tool or a test.
  [[nodiscard]] BundleStatus Open(core::BlockFile& file) noexcept;
  // Stops using the file, which the caller closes.
  void Close() noexcept;
  // Returns whether a bundle is open. A bundle closes if a step of a commit
  // fails.
  bool IsOpen() const noexcept { return open_; }

  // Does the next step of the work in progress. Returns true if there is
  // more to do. Once it returns false, Status() returns the result.
  [[nodiscard]] bool Step() noexcept;
  BundleStatus Status() const noexcept { return status_; }

  // The functions below need an open bundle and no work in progress. Those that
  // return a status return kMisused otherwise.

  const BundleBook& Book() const noexcept { return book_; }
  // Returns whether the bundle records an EPUB of this size, last written at
  // this time, whose ZIP directory has this checksum.
  bool IsOf(std::uint32_t epubBytes, std::uint32_t epubModified, std::uint32_t epubDirectoryChecksum) const noexcept;

  // A table's offset in the file, its length, and its checksum.
  struct Place {
    std::uint32_t offset = 0;
    std::uint32_t bytes = 0;
    std::uint32_t checksum = 0;
  };
  Place Table(BundleTable table) const noexcept;

  // Return where the segments begin, and where they end. The caller writes the
  // next segment where they end. Both are multiples of kBundleSectorBytes.
  std::uint32_t DataBegin() const noexcept { return dataBegin_; }
  std::uint32_t DataEnd() const noexcept { return dataEnd_; }
  // The sequence number of the slot in force. Each commit increases it by one.
  std::uint32_t Sequence() const noexcept { return sequence_; }
  const BundleTotals& Totals() const noexcept { return totals_; }

  // These read one record: of a document of the spine, of a picture, or of a
  // chapter. Each reads at most two blocks of the file.
  [[nodiscard]] std::expected<BundleFile, BundleStatus> ReadSpine(std::size_t index) noexcept;
  [[nodiscard]] std::expected<BundleFile, BundleStatus> ReadPicture(std::size_t index) noexcept;
  [[nodiscard]] std::expected<BundleChapter, BundleStatus> ReadChapter(std::size_t index) noexcept;
  // Reads dst.size() bytes of a table, from `at` bytes into it.
  [[nodiscard]] BundleStatus ReadTable(BundleTable table, std::uint32_t at, std::span<std::uint8_t> dst) noexcept;
  // Reads as much of a string as `room` holds, and returns a view of it there,
  // after at most five reads of the file. Returns kDamaged if a string runs
  // past the end of the strings table.
  [[nodiscard]] std::expected<std::string_view, BundleStatus> ReadString(BundleString which,
                                                                         std::span<std::uint8_t> room) noexcept;

  // Begins checking a table against its checksum. Then call Step(). The check
  // ends in kDamaged if the table does not match.
  [[nodiscard]] BundleStatus BeginCheck(BundleTable table) noexcept;
  [[nodiscard]] BundleStatus Check(BundleTable table) noexcept;

  // Begins committing a chapter. The file must be open for update. Then call
  // Step().
  //
  // A record with a segment must place the segment at DataEnd(), where the
  // caller has already written all of it, and the segment's directory inside
  // it. A chapter that is not a document, or was refused, has no segment
  // (segmentBytes is 0).
  //
  // The caller may commit a chapter again. The new record replaces the old one,
  // and the old segment stays in the file, so code that has it open can
  // continue to read it.
  //
  // If BeginCommit() fails, it has written nothing, and the bundle stays open.
  // If a step of the commit fails, the bundle closes. Once the caller opens it
  // again, it has every chapter committed earlier, and perhaps this one.
  [[nodiscard]] BundleStatus BeginCommit(std::size_t chapter, const BundleChapter& record) noexcept;
  [[nodiscard]] BundleStatus Commit(std::size_t chapter, const BundleChapter& record) noexcept;

 private:
  enum class Job : std::uint8_t { kNone, kOpening, kChecking, kCommitting };
  enum class Stage : std::uint8_t {
    kHeader,       // Opening: read the header page.
    kHeads,        // Opening: read the start of each slot.
    kSlot,         // Opening: read a slot from end to end.
    kFill,         // Committing: pad the segment to the end of its last sector.
    kSyncSegment,  // Committing: sync the segment.
    kCopy,         // Committing: write the new slot, or the pages of it that change.
    kSyncSlot,     // Committing: sync the slot.
    kTable,        // Checking: read a table from end to end.
  };

  // The fields at the start of a slot.
  struct Head {
    bool plausible = false;
    std::uint32_t sequence = 0;
    std::uint32_t dataEnd = 0;
  };

  // Ends the current piece of work with `status`.
  bool End(BundleStatus status) noexcept;
  bool ReadPage(std::uint32_t offset, std::size_t bytes) noexcept;
  std::uint32_t SlotOffset(std::size_t slot) const noexcept;
  BundleStatus ReadRecord(std::uint32_t offset, std::span<std::uint8_t> record) noexcept;
  // Reads a chapter's record from the slot in force: from the page in memory if
  // that page holds all of the record, and from the file otherwise.
  BundleStatus ReadSlotRecord(std::size_t chapter, std::span<std::uint8_t, kBundleChapterBytes> record) noexcept;
  bool Idle() const noexcept { return open_ && job_ == Job::kNone; }

  // The pieces of opening.
  void OpenHeader() noexcept;
  void OpenHead() noexcept;
  void OpenSlot() noexcept;
  // Begins checking the newer of the slots that opening has not rejected.
  // Returns false if it has rejected both.
  bool ChooseSlot() noexcept;
  // Checks and totals the records in a part of a slot. Returns false if one of
  // them is not valid.
  bool Count(std::span<const std::uint8_t> bytes) noexcept;
  bool CountRecord() noexcept;
  // The pieces of committing.
  void Fill() noexcept;
  void Copy() noexcept;
  // Returns where a chapter's record is in a slot.
  static std::uint32_t RecordAt(std::size_t chapter) noexcept;
  // Returns the first page of the slot, from `from` on, that the commit writes,
  // or an offset at or past the slot's end if there is none.
  std::uint32_t NextPage(std::uint32_t from) const noexcept;
  // Reads the next part of the table, at most one page, and adds that part to
  // `checksum_`. Compares the checksums after the last part.
  void CheckSome() noexcept;

  std::span<std::uint8_t> page_;
  core::BlockFile* file_ = nullptr;
  bool open_ = false;
  BundleStatus status_ = BundleStatus::kMisused;
  Job job_ = Job::kNone;
  Stage stage_ = Stage::kHeader;

  // The fields of the header page.
  BundleBook book_;
  std::array<Place, kBundleTables> tables_{};
  std::uint32_t slotOffset_ = 0;
  std::uint32_t slotBytes_ = 0;
  std::uint32_t slotUsed_ = 0;
  std::uint32_t dataBegin_ = 0;

  // The slot in force.
  std::size_t current_ = 0;
  std::uint32_t sequence_ = 0;
  std::uint32_t dataEnd_ = 0;
  BundleTotals totals_;
  std::uint32_t inForceChecksum_ = 0;
  // Whether the two slots differ only in the changes of the last commit, which
  // was for `lastChapter_`. True once this object has committed a chapter since
  // it opened the bundle.
  bool otherIsBefore_ = false;
  std::size_t lastChapter_ = 0;
  // The part of a slot that is in `page_`, so that a commit need not read it
  // again: the page at offset `heldAt_` of slot `heldSlot_`. `heldAt_` is
  // kNoPage while `page_` holds anything else.
  static constexpr std::uint32_t kNoPage = 0xFFFFFFFF;
  std::size_t heldSlot_ = 0;
  std::uint32_t heldAt_ = kNoPage;

  // How far through a slot or a table the current piece of work is, and the
  // checksum of the bytes so far.
  std::uint32_t done_ = 0;
  std::uint32_t checksum_ = 0;
  // Opening: the start of each slot, which slots it has rejected, which slot it
  // is checking, the totals of that slot's records so far, and the bytes so far
  // of a record that lies across two pages.
  std::array<Head, 2> heads_{};
  std::array<bool, 2> wanting_{};
  std::size_t slot_ = 0;
  BundleTotals counted_;
  std::array<std::uint8_t, kBundleChapterBytes> record_{};
  std::size_t recordFilled_ = 0;
  // Checking: which table.
  std::size_t table_ = 0;
  // Committing: which chapter, its old and new records, and where the segments
  // will end. A partial commit writes only the pages of the older slot whose
  // bytes have to change, and computes `checksum_`, the checksum of the slot
  // that it writes, from the changes. A commit that copies every page computes
  // `checksum_` from the bytes that it writes, and `readChecksum_` from those
  // that it reads.
  std::size_t chapter_ = 0;
  BundleChapter before_;
  BundleChapter after_;
  std::array<std::uint8_t, kBundleChapterBytes> changed_{};
  std::uint32_t newDataEnd_ = 0;
  bool partial_ = false;
  std::uint32_t first_ = 0;  // The page that the commit writes first.
  std::uint32_t readChecksum_ = 0;
  std::uint32_t commitBegan_ = 0;  // When BeginCommit() was called, for the trace.
};

}  // namespace bn::epub
