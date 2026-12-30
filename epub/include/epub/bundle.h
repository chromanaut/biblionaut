#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "epub/zip.h"

// A bundle: the file that a book is imported into, one for each book.
//
// This header defines the file as a container: what the bundle writes once
// when it is created, the record it keeps of each chapter, and how it adds
// a chapter so that a power loss at any moment loses no chapter added
// earlier. It does not define a chapter's own bytes. The container treats
// them as a plain run of bytes, a segment, and the chapter's record holds
// the segment's position.
//
//   0          the header page                4,096 bytes
//   4,096      the book's five tables         one after another: strings,
//                                             spine, pictures, contents, paths
//   A          slot 0                         a whole number of pages
//   A + S      slot 1                         the same size
//   A + 2S     the chapters' segments         each begins on a multiple of 512
//
// Numbers are little-endian. A checksum is a CRC-32, the one a ZIP file
// uses (core/checksum.h).
//
// BundleMaker writes the header page and the tables when it creates the
// bundle, and nothing writes them again. The header page records which
// book the bundle holds, where everything else is, and each table's
// checksum. Its last four bytes are the checksum of the rest of the page.
//
// A slot holds a record of kBundleChapterBytes for each document of the
// book's spine, in the spine's order, with a sequence number, the offset
// where the segments end, and a checksum of the slot. There are two slots,
// so that one is always whole. To add a chapter, the caller writes its
// segment where the segments end, and the commit syncs it. The commit then
// writes the slot that is not the newer one, as a copy of the newer slot
// with that chapter's record changed and the next sequence number, and
// syncs again. Opening chooses the slot with the higher sequence number
// that passes its checksum. A power loss before the new slot is whole
// leaves the other slot, which does not record the segment: the segment's
// bytes lie past the end that slot records, and the next segment
// overwrites them.
//
// The first commit after the bundle is opened copies every page of the
// slot, since the older slot may hold anything, such as what a commit cut
// short left there. After a commit, the older slot is the newer one as it
// was before that commit. So a later commit writes only the pages in which
// the two will differ. These are the first page, with the sequence number
// and the segments' end, and the pages that hold the chapter's record and
// the record that the last commit changed. They also include the last
// page, with the checksum, which the commit computes from the changes alone
// (core::Crc32Change). Either way, the slot ends up with the same bytes.
//
// Between pieces of work, the page of memory holds the page of the slot in
// force that the bundle read or wrote last: the slot's last page after
// opening, and the page that a commit wrote last. A commit takes the
// chapter's current record from it where it holds all of the record, and
// copies it to the other slot without reading it. A commit that writes only
// the pages that change writes that page first, where it is one of them,
// and the others in the slot's order: the slot passes its checksum only once
// every page that changes is written, in whichever order. So a commit to a
// slot of one page reads nothing.
//
// A card can return wrong bytes from a read without reporting an error, and
// a commit must not make them a slot that passes its checksum. A commit
// that copies every page computes the new slot's checksum from the bytes it
// reads, so it also computes the checksum of the slot in force as it reads
// it. Before it writes the last page, it compares that with the checksum
// that opening found or the last commit wrote, and fails if they differ. A
// commit that copies only the pages that change computes the checksum from
// the changes, so wrong bytes in a page it copies leave a slot that fails
// its checksum, and opening the bundle again uses the other slot.
//
// Nothing that has been committed shares a sector of 512 bytes with
// anything written after it: a card rewrites whole sectors, and a write
// that is cut short may leave any part of them. So the slots begin on page
// boundaries, and each segment ends on a sector boundary: the commit pads
// the segment with zeros to the end of its last sector before it commits
// the segment.
//
// Whatever bytes a file holds, opening it ends in a status, and so does
// every later request. A checksum shows when a bundle has to be rebuilt,
// but reading a bundle does not rely on its checksums to be safe.
//
// The bundle does long work a piece at a time: the caller begins opening,
// committing or checking a table, and then calls Step() until it reports
// that there is no more to do. A step reads at most one page of the file,
// writes at most one, and syncs at most once, however many documents the
// book has.

namespace bn::epub {

// How a request to a bundle ended.
enum class BundleStatus : std::uint8_t {
  kOk = 0,
  kNotBundle,     // The file is too short to be a bundle, or does not begin as one does.
  kOtherVersion,  // It is a bundle of another version of the format.
  kDamaged,       // It fails a checksum, or holds values that cannot be valid: it must be rebuilt.
  kStoreFailed,   // A storage operation failed.
  kTooBig,        // The book has more than the format has room for.
  // The request was invalid: a record that does not exist, a read while a
  // piece of work is in progress, a chapter whose segment does not begin
  // where the segments end, or tables written out of order.
  kMisused,
};

// The name of a status, for diagnostics: "ok", "not a bundle", ...
const char* BundleStatusName(BundleStatus status) noexcept;

inline constexpr std::size_t kBundlePageBytes = 4096;
inline constexpr std::size_t kBundleSectorBytes = 512;
// The version of the format that this code reads and writes.
inline constexpr std::uint16_t kBundleFormat = 12;
// The sizes of a file's record in the spine and pictures tables, of a
// chapter's record in a slot, and of what a slot holds besides its records.
inline constexpr std::size_t kBundleFileBytes = 24;
inline constexpr std::size_t kBundleChapterBytes = 88;
inline constexpr std::size_t kBundleSlotOtherBytes = 24;
// The classes of font family by which the bundle counts a chapter's text.
inline constexpr std::size_t kBundleClasses = 6;
inline constexpr std::size_t kBundleMadeByBytes = 32;
// The most documents a spine, pictures a book, and entries a table of
// contents can have.
inline constexpr std::size_t kBundleMostOfEach = 65535;

// The tables, in the order they are in the file.
enum class BundleTable : std::uint8_t {
  kStrings = 0,  // The book's title, author, language and identifier.
  kSpine,        // A record of kBundleFileBytes for each document of the spine.
  kPictures,     // The same for each picture.
  kContents,     // The entries of the table of contents.
  kPaths,        // The path of each document and picture, as a hash (BundlePathsBytes()).
};
inline constexpr std::size_t kBundleTables = 5;
// The name of a table, for diagnostics: "strings", "spine", "pictures",
// "contents", "paths".
const char* BundleTableName(BundleTable table) noexcept;

// The size of the hash of a path in the paths table.
inline constexpr std::size_t kBundlePathBytes = 6;
// The size of the paths table: a hash for each document of the spine and then
// for each picture, and a bit for each document.
constexpr std::size_t BundlePathsBytes(std::size_t documents, std::size_t pictures) noexcept {
  return ((documents + pictures) * kBundlePathBytes) + ((documents + 7) / 8);
}

// The strings of the table of strings, in their order.
enum class BundleString : std::uint8_t {
  kTitle = 0,
  kAuthor,
  kLanguage,
  kIdentifier,
};
inline constexpr std::size_t kBundleStrings = 4;

// What the header page records about the book and about how the bundle was
// built.
struct BundleBook {
  // The first is raised by a change to importing that can move text within
  // a paragraph or change which paragraphs there are, and the second by a
  // change that improves importing without moving any text.
  std::uint16_t textRules = 0;
  std::uint16_t importer = 0;
  // The EPUB that the bundle was built from: its size, when it was last
  // written (core::FileInfo::modified), and the checksum of its ZIP
  // directory, computed over the bytes as they are in the file. A bundle
  // belongs to a file for as long as all three values match that file's.
  std::uint32_t epubBytes = 0;
  std::uint32_t epubModified = 0;
  std::uint32_t epubDirectoryChecksum = 0;
  // The checksum of what the package reader read of the book
  // (epub/package_digest.h).
  std::uint32_t packageChecksum = 0;
  // How many documents the spine has, pictures the book has, and entries
  // its table of contents has.
  std::uint16_t documents = 0;
  std::uint16_t pictures = 0;
  std::uint16_t contents = 0;
  // What was wrong with the book when the bundle was built: bits whose
  // meaning the code that builds the bundle defines.
  std::uint16_t amiss = 0;
  // The program that built the bundle: a version, as text, padded with
  // zeros.
  std::array<char, kBundleMadeByBytes> madeBy{};

  bool operator==(const BundleBook& other) const noexcept = default;
};

// A file of the book, as the spine and pictures tables record it: where it
// is in the EPUB, and two bytes whose meaning the code that fills the table
// defines.
struct BundleFile {
  ZipEntry entry;
  std::uint8_t kind = 0;
  std::uint8_t flags = 0;
};

// The import state of a document of the spine.
enum class ChapterState : std::uint8_t {
  kNotImported = 0,
  kWhole,        // Imported to its end.
  kCutShort,     // Imported as far as it could be read; the bundle keeps what came before.
  kNotDocument,  // Not a document: nothing was imported from it, and nothing will be.
  kRefused,      // It could not be read at all.
  kStarted,      // Its first blocks are imported, for its first page: the whole chapter is still to be imported.
};
inline constexpr std::size_t kChapterStates = 6;

// Whether a document is dealt with, so that nothing is left to import of it.
// False for a chapter of which only the start is imported.
constexpr bool IsImported(ChapterState state) noexcept {
  return state != ChapterState::kNotImported && state != ChapterState::kStarted;
}

// Whether a chapter in this state has a segment that can be read: all of its
// text, or the text up to where the importer stopped.
constexpr bool HoldsText(ChapterState state) noexcept {
  return state == ChapterState::kWhole || state == ChapterState::kCutShort || state == ChapterState::kStarted;
}

// The import state of a document, in words, for diagnostics: "not
// imported", "whole", "cut short", "no document", "refused", "started". The
// import check and the tools print these words, and a tool that needs a single
// word joins them with hyphens.
const char* ChapterStateName(ChapterState state) noexcept;

// A chapter's record.
struct BundleChapter {
  ChapterState state = ChapterState::kNotImported;
  // For a chapter cut short or refused, the reason: an ImportReason as a
  // number (epub/import_reason.h).
  std::uint8_t reason = 0;
  // How many things the importer left out of it, because of a limit or
  // because they were in a drawing, which nothing draws, up to 65,535.
  std::uint16_t leftOut = 0;
  // The offset and length of its segment in the file, and the offset within
  // the segment, the length and the checksum of the segment's directory.
  // All are zero for a chapter that has no segment.
  std::uint32_t segmentOffset = 0;
  std::uint32_t segmentBytes = 0;
  std::uint32_t directoryOffset = 0;
  std::uint32_t directoryBytes = 0;
  std::uint32_t directoryChecksum = 0;
  std::uint32_t blocks = 0;
  std::uint32_t characters = 0;
  // Its running text by class of font family.
  std::array<std::uint32_t, kBundleClasses> classCharacters{};
  // Which characters it uses: a bit for each row of 256, the lowest bit of
  // the first byte for the first row.
  std::array<std::uint8_t, 32> characterRows{};

  bool operator==(const BundleChapter& other) const noexcept = default;
};

// These convert the records to and from their bytes in the file.
// LoadBundleChapter() returns false if the bytes are not a valid record:
// a state that does not exist.
void StoreBundleFile(const BundleFile& file, std::span<std::uint8_t, kBundleFileBytes> out) noexcept;
BundleFile LoadBundleFile(std::span<const std::uint8_t, kBundleFileBytes> in) noexcept;
void StoreBundleChapter(const BundleChapter& chapter, std::span<std::uint8_t, kBundleChapterBytes> out) noexcept;
[[nodiscard]] bool LoadBundleChapter(std::span<const std::uint8_t, kBundleChapterBytes> in,
                                     BundleChapter& chapter) noexcept;

// The length of each slot for a book of `documents` documents: its records
// and the rest of the slot, padded to whole pages.
std::uint32_t BundleSlotBytes(std::size_t documents) noexcept;

// The totals of a slot's records. The text of a chapter that is only started
// counts by class of font family, which decides how the book's body is set, but
// not among the characters, which measure how far the reader is in the book.
struct BundleTotals {
  std::uint32_t notImported = 0;  // Chapters of which something is left to import (IsImported()).
  std::uint64_t characters = 0;   // Of the chapters that are imported.
  std::array<std::uint64_t, kBundleClasses> classCharacters{};

  bool operator==(const BundleTotals& other) const noexcept = default;
};

// Creates a bundle: writes the tables as the caller passes them, then the
// two slots with every chapter not imported, then the header page, and
// then syncs.
//
//   Begin(file)
//   for each table, in the order of BundleTable:
//     BeginTable(table), then Write() or WriteFile() as often as wanted
//   Finish(book), then Step() until it returns false
//
// The caller passes the book's description at the end, not at the start,
// because some of it, such as how many entries its table of contents has,
// is known only once the tables have been written.
//
// The file is a new, empty file that the caller has opened
// (OpenMode::kCreate), and nothing else uses it until the bundle is
// created. The maker writes the header page after everything else, and then
// syncs. Until it writes the header page, and if creation is cut short before
// then, the file is not a bundle: opening it reports that, and the bundle is
// rebuilt.
//
// Its memory is a page that the caller provides, which holds the part of a
// table that the caller has passed and BundleMaker has not yet written. A
// call to Write() writes as many pages as it fills. A Step() writes one
// page, and the last step syncs.
//
// Used by one task.
class BundleMaker {
 public:
  // `page` is kBundlePageBytes that begin at a multiple of four. The caller
  // owns it, and must keep it alive and unchanged for as long as this
  // object is in use.
  explicit BundleMaker(std::span<std::uint8_t> page) noexcept;

  BundleMaker(const BundleMaker&) = delete;
  BundleMaker& operator=(const BundleMaker&) = delete;
  ~BundleMaker() = default;

  [[nodiscard]] BundleStatus Begin(core::BlockFile& file) noexcept;

  // Begins `table`, which must be the table after the last one begun.
  [[nodiscard]] BundleStatus BeginTable(BundleTable table) noexcept;
  // These add bytes, or a file's record, to the current table. The caller
  // fills the spine and pictures tables with file records.
  [[nodiscard]] BundleStatus Write(std::span<const std::uint8_t> bytes) noexcept;
  [[nodiscard]] BundleStatus WriteFile(const BundleFile& file) noexcept;

  // Ends the tables, and records which book the bundle holds. Returns
  // kMisused, and does nothing more, unless all five tables were begun, the
  // spine and pictures tables have a record for each document and picture
  // that `book` counts, and the paths table has the size for them.
  [[nodiscard]] BundleStatus Finish(const BundleBook& book) noexcept;
  // Does the next piece of the remaining work. Returns true if there is
  // more to do, false once it is over: Status() reports how it ended.
  [[nodiscard]] bool Step() noexcept;

  // kOk until something goes wrong, and at the end if nothing did.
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

  // The tables: how many have been begun, where each begins and how long
  // it is so far, and its checksum.
  std::size_t tablesBegun_ = 0;
  std::array<std::uint32_t, kBundleTables> tableOffset_{};
  std::array<std::uint32_t, kBundleTables> tableBytes_{};
  std::array<std::uint32_t, kBundleTables> tableChecksum_{};
  // How much of the page is filled, and where in the file the page goes.
  std::size_t filled_ = 0;
  std::uint32_t pageOffset_ = 0;

  // The slots: where the first is, how long each is and how much of that
  // is used, which is being written, how far through it, and its checksum
  // so far.
  std::uint32_t slotOffset_ = 0;
  std::uint32_t slotBytes_ = 0;
  std::uint32_t slotUsed_ = 0;
  std::size_t slot_ = 0;
  std::uint32_t slotDone_ = 0;
  std::uint32_t slotChecksum_ = 0;
};

// An open bundle.
//
// The file is one that the caller has opened, for reading
// (OpenMode::kRead) or for adding chapters (OpenMode::kUpdate). This object
// and the code that writes a segment use the file in turn. The file must
// stay open, and alive, for as long as this object is.
//
// Opening reads the header page and the slots and checks them. It does
// not read the tables: Check() compares a table with its checksum when the
// caller asks, and a read from a table that has not been checked returns
// whatever the file holds.
//
// Its memory is a page that the caller provides. Between pieces of work the
// page holds a page of the slot in force (above), so the caller must not
// change it while the bundle is open. The bundle keeps nothing else of the
// book in memory: it reads any other record from the file, with one read of
// storage, or two where the record lies across two blocks of the file.
//
// Nothing else may write the file while the bundle has it open: a commit
// takes the older slot to be as this object's last commit left it, and
// a slot that anything else has changed fails its checksum.
//
// Used by one task.
class Bundle {
 public:
  // `page` is kBundlePageBytes that begin at a multiple of four. The caller
  // owns it, and must keep it alive for as long as this object is in use,
  // and unchanged from BeginOpen() until Close(): other code may use the
  // page only while no bundle is open.
  explicit Bundle(std::span<std::uint8_t> page) noexcept;

  Bundle(const Bundle&) = delete;
  Bundle& operator=(const Bundle&) = delete;
  ~Bundle() = default;

  // Begins opening the bundle in `file`; then call Step() until it returns
  // false. It first forgets any bundle that was open.
  [[nodiscard]] BundleStatus BeginOpen(core::BlockFile& file) noexcept;
  // The same, to its end, in one call: for a tool or a test.
  [[nodiscard]] BundleStatus Open(core::BlockFile& file) noexcept;
  // Forgets the file. The caller closes it.
  void Close() noexcept;
  // Whether a bundle is open: opening ran to its end, and no request since
  // has failed in a way that leaves the file's contents unknown.
  bool IsOpen() const noexcept { return open_; }

  // Does the next piece of whatever was begun. Returns true if there is
  // more to do, false once it is over: Status() reports how it ended.
  [[nodiscard]] bool Step() noexcept;
  // How the last piece of work ended, or kOk while one is in progress and
  // nothing has gone wrong.
  BundleStatus Status() const noexcept { return status_; }

  // The functions below need an open bundle, and must not be called while
  // a piece of work is in progress (kMisused).

  const BundleBook& Book() const noexcept { return book_; }
  // Whether the bundle was built from the EPUB that has this size, was last
  // written at this time, and has this checksum of its ZIP directory.
  bool IsOf(std::uint32_t epubBytes, std::uint32_t epubModified, std::uint32_t epubDirectoryChecksum) const noexcept;

  // Where a table is in the file, how long it is, and its checksum.
  struct Place {
    std::uint32_t offset = 0;
    std::uint32_t bytes = 0;
    std::uint32_t checksum = 0;
  };
  Place Table(BundleTable table) const noexcept;

  // Where the segments begin, and where they end. The end is where the
  // next segment is to be written, and is a multiple of kBundleSectorBytes.
  std::uint32_t DataBegin() const noexcept { return dataBegin_; }
  std::uint32_t DataEnd() const noexcept { return dataEnd_; }
  // The sequence number of the slot in force, which increases by one with
  // every chapter committed.
  std::uint32_t Sequence() const noexcept { return sequence_; }
  // The totals of the chapters' records.
  const BundleTotals& Totals() const noexcept { return totals_; }

  // These read the record of a document of the spine, of a picture, or of
  // a chapter.
  [[nodiscard]] std::expected<BundleFile, BundleStatus> ReadSpine(std::size_t index) noexcept;
  [[nodiscard]] std::expected<BundleFile, BundleStatus> ReadPicture(std::size_t index) noexcept;
  [[nodiscard]] std::expected<BundleChapter, BundleStatus> ReadChapter(std::size_t index) noexcept;
  // Reads dst.size() bytes of a table, starting `at` bytes into it.
  [[nodiscard]] BundleStatus ReadTable(BundleTable table, std::uint32_t at, std::span<std::uint8_t> dst) noexcept;
  // Reads a string of the strings table into `room`, from the string's
  // start, as much of it as `room` holds, and returns a view of those bytes
  // in `room`. It reads the length of each string up to the requested one,
  // and then its bytes: at most five records. Returns kDamaged where a
  // length runs past the table's end.
  [[nodiscard]] std::expected<std::string_view, BundleStatus> ReadString(BundleString which,
                                                                         std::span<std::uint8_t> room) noexcept;

  // Begins checking a table against its checksum; then Step(). It ends in
  // kOk, or in kDamaged if the table does not hold what was written.
  [[nodiscard]] BundleStatus BeginCheck(BundleTable table) noexcept;
  [[nodiscard]] BundleStatus Check(BundleTable table) noexcept;

  // Begins committing a chapter; then Step(). The caller must have opened
  // the file for update.
  //
  // A record that has a segment (segmentBytes is not 0) must place the
  // segment at DataEnd(), where the caller has already written all of it,
  // and must place its directory inside the segment. The commit pads the
  // segment with zeros to the end of its last sector. A record with no
  // segment (a chapter that is not a document, or was refused) leaves the
  // segments unchanged.
  //
  // A chapter may be committed again: the commit replaces its record, and
  // leaves its old segment in place, unused. So the whole chapter replaces its
  // start (ChapterState::kStarted), and a reader that has the start open can
  // read it until it closes it.
  //
  // The first commit after opening writes every page of a slot. Each later
  // one writes at most six: the slot's first and last pages, and the page
  // or two that hold each of this record and the record that the commit
  // before it changed.
  //
  // If the commit ends in anything but kOk, the bundle is no longer open.
  // The file then holds whatever opening it again finds: every chapter
  // committed earlier, and perhaps this one. A commit that copies every page
  // ends in kStoreFailed, without writing the page with the new slot's
  // checksum, if what it reads of the slot in force does not match that
  // slot's checksum.
  [[nodiscard]] BundleStatus BeginCommit(std::size_t chapter, const BundleChapter& record) noexcept;
  [[nodiscard]] BundleStatus Commit(std::size_t chapter, const BundleChapter& record) noexcept;

 private:
  enum class Job : std::uint8_t { kNone, kOpening, kChecking, kCommitting };
  enum class Stage : std::uint8_t {
    kHeader,       // Opening: the header page,
    kHeads,        // the start of each slot,
    kSlot,         // and a slot from end to end.
    kFill,         // Committing: the segment padded to the end of its sector,
    kSyncSegment,  // and synced;
    kCopy,         // the slot, or the pages that change, copied with the changes;
    kSyncSlot,     // and synced.
    kTable,        // Checking: a table from end to end.
  };

  // What the start of a slot records.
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
  // Reads a chapter's record from the slot in force: from the page in
  // memory where that page holds all of the record, and from the file
  // otherwise.
  BundleStatus ReadSlotRecord(std::size_t chapter, std::span<std::uint8_t, kBundleChapterBytes> record) noexcept;
  bool Idle() const noexcept { return open_ && job_ == Job::kNone; }

  // The pieces of opening.
  void OpenHeader() noexcept;
  void OpenHead() noexcept;
  void OpenSlot() noexcept;
  // Starts checking whichever slot appears newer among those not yet
  // rejected. False if none is left.
  bool ChooseSlot() noexcept;
  // Processes part of a slot's records as opening reads them, to total
  // them and to check that each is a valid record. False if one is not.
  bool Count(std::span<const std::uint8_t> bytes) noexcept;
  bool CountRecord() noexcept;
  // The pieces of committing.
  void Fill() noexcept;
  void Copy() noexcept;
  // Where a chapter's record is in a slot.
  static std::uint32_t RecordAt(std::size_t chapter) noexcept;
  // The first page of the slot, from `from` on, that the commit writes: at
  // or past the slot's end where it writes none from there on.
  std::uint32_t NextPage(std::uint32_t from) const noexcept;
  // The piece of checking a table.
  void CheckSome() noexcept;

  std::span<std::uint8_t> page_;
  core::BlockFile* file_ = nullptr;
  bool open_ = false;
  BundleStatus status_ = BundleStatus::kMisused;
  Job job_ = Job::kNone;
  Stage stage_ = Stage::kHeader;

  // What the header page records.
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
  // The checksum of the slot in force: opening computes it, and each commit
  // changes it.
  std::uint32_t inForceChecksum_ = 0;
  // Whether the other slot is known to be the slot in force as it was
  // before the last commit, which changed the record of `lastChapter_`: so
  // after a commit that this object made since it opened the bundle.
  bool otherIsBefore_ = false;
  std::size_t lastChapter_ = 0;
  // Which page of which slot the page in memory holds, whole and as the file
  // has it, or as the commit in progress has just written it: the last page
  // that opening read of the slot it chose, or the page that a commit wrote
  // last. `heldAt_` is the page's offset in the slot, or kNoPage while the
  // page holds anything else.
  static constexpr std::uint32_t kNoPage = 0xFFFFFFFF;
  std::size_t heldSlot_ = 0;
  std::uint32_t heldAt_ = kNoPage;

  // The current piece of work: how far through a slot or a table it is,
  // and the checksum of the bytes it has processed so far.
  std::uint32_t done_ = 0;
  std::uint32_t checksum_ = 0;
  // Opening: what the start of each slot records, which slots have been
  // rejected, which slot is being checked, and the totals of its records
  // so far, with the bytes of a record that lies across two pages.
  std::array<Head, 2> heads_{};
  std::array<bool, 2> wanting_{};
  std::size_t slot_ = 0;
  BundleTotals counted_;
  std::array<std::uint8_t, kBundleChapterBytes> record_{};
  std::size_t recordFilled_ = 0;
  std::array<std::uint8_t, 4> stored_{};  // The checksum stored in the slot.
  // Checking: which table.
  std::size_t table_ = 0;
  // Committing: which chapter, its old and new records, and where the
  // segments will end. And whether the commit writes only the pages in
  // which the two slots differ, with the checksum of the slot it writes,
  // computed from the changes, in `checksum_`. A commit that copies every
  // page adds the bytes it writes to `checksum_`, and the bytes it reads
  // from the slot in force to `readChecksum_`.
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
