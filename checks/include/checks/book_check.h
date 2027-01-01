#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "app/device_check.h"
#include "books/storage_meter.h"
#include "checks/book_walk.h"
#include "core/block_file.h"
#include "core/clock.h"
#include "core/inflate.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "epub/document_sheets.h"
#include "epub/package.h"
#include "epub/package_digest.h"
#include "epub/toc.h"
#include "epub/toc_digest.h"
#include "epub/xml.h"
#include "epub/xml_digest.h"
#include "epub/zip.h"

namespace bn::checks {

// Reads every book on the card from end to end, to show whether a device reads
// books correctly, and how fast. It writes nothing to the card.
// docs/book-check.md describes the check, its output, and the desktop tools
// whose results it must match.
//
// The check logs its figures as lines of text on the diagnostic stream. It
// counts the cost of reading the entries separately from the cost of the
// package, the table of contents, the style sheets, and the places (kPlaces).
//
// A brief check opens each book and reads its package, its table of contents,
// and a byte at each of kPlaces places in the file. It reads no entries and
// finds no style sheets.
//
// Each Tick() runs steps for about kSliceUs. A step is one call into the code
// under test, and a Tick() can overrun by the length of its last step.
//
// Used by one task. The object is over 100 KB, so allocate it on the heap. Its
// constructor allocates a second block, for finding style sheets, unless the
// check is brief. If that allocation fails, the check logs the failure and
// finds no style sheets.
class BookCheck final : public reader::DeviceCheck {
 public:
  enum class State : std::uint8_t {
    kIdle,  // Never run.
    kRunning,
    kPassed,  // The check found at least one book, and no book failed.
    kFailed,
  };

  // The figures of one book, or the sum for all books.
  struct Figures {
    std::uint32_t entries = 0;
    std::uint32_t failedEntries =
        0;  // Entries that the check could not read or find, or that differ from the directory's record.
    std::uint64_t bytesOut = 0;     // The uncompressed size of the entries.
    std::uint64_t bytesIn = 0;      // The size of the entries in the file.
    std::uint64_t inflatedOut = 0;  // The bytes that the inflater produced, from the compressed entries.
    std::uint64_t inflatedIn = 0;   // The bytes that the inflater consumed.
    std::uint32_t reads = 0;        // Reads of storage.
    std::uint64_t readBytes = 0;    // The bytes of those reads.
    std::uint64_t storageUs = 0;    // Time inside storage.
    std::uint64_t inflateUs = 0;    // Time reading compressed entries, without storage's share.
    std::uint64_t workUs = 0;       // All the time spent on reading the entries.

    // The entries that the check parses as XML while it reads them.
    std::uint32_t xmlDocuments = 0;
    std::uint32_t xmlNotXml = 0;      // Documents in which the parser stopped: not XML, or in an unknown encoding.
    std::uint32_t xmlRefused = 0;     // Documents that needed more memory than the parser has.
    std::uint32_t xmlShortened = 0;   // Tokens that the parser shortened to fit its memory (epub/xml.h).
    std::uint64_t xmlBytes = 0;       // The bytes that the check gave the parser.
    std::uint32_t xmlEvents = 0;      // The parser's events (epub/xml_digest.h).
    std::uint64_t xmlEventBytes = 0;  // The bytes of those events that the check checksummed.
    // Time parsing, without the time spent reading and inflating the entry. It
    // includes the check's own counting and checksumming of the events.
    std::uint64_t xmlUs = 0;
    // The most memory that the parser used for one document, and the number of
    // documents that used more than 8, 12, and 16 KB.
    std::uint32_t xmlMostMemory = 0;
    std::uint32_t xmlOver8K = 0;
    std::uint32_t xmlOver12K = 0;
    std::uint32_t xmlOver16K = 0;

    // The cost of opening the book and reading its package. The figures above
    // do not include it.
    std::uint32_t packagesRead = 0;
    std::uint32_t packagesNotRead = 0;    // Books that the check opened, but whose package it could not read.
    std::uint32_t packageReads = 0;       // Reads of storage, including those that find the ZIP directory.
    std::uint64_t packageReadBytes = 0;   // The bytes of those reads.
    std::uint64_t packageStorageUs = 0;   // Time inside storage.
    std::uint64_t packageUs = 0;          // All the time spent.
    std::uint64_t packageLongestUs = 0;   // The longest time for one book.
    std::uint32_t packageMostMemory = 0;  // The most of the package reader's memory that one book used.

    // The cost of reading the table of contents. The figures above do not
    // include it.
    std::uint32_t tocsRead = 0;
    std::uint32_t tocsNav = 0;       // Tables of contents that are a nav and not an NCX.
    std::uint32_t tocsNone = 0;      // Books without a table of contents.
    std::uint32_t tocsNotRead = 0;   // Books whose table of contents the check could not read.
    std::uint32_t tocEntries = 0;    // The entries of the tables of contents that the check read.
    std::uint32_t tocReads = 0;      // Reads of storage.
    std::uint64_t tocReadBytes = 0;  // The bytes of those reads.
    std::uint64_t tocStorageUs = 0;  // Time inside storage.
    std::uint64_t tocUs = 0;         // All the time spent.
    std::uint64_t tocLongestUs = 0;  // The longest time for one book.

    // The cost of finding the style sheets of each document of the spine. The
    // figures above do not include it.
    std::uint32_t stylesBooks = 0;      // Books in which the check looked for the documents' sheets.
    std::uint32_t stylesDocuments = 0;  // Documents of the spine that the book contains.
    std::uint32_t stylesUnopened = 0;   // Documents that the check could not open.
    std::uint32_t stylesAbsent = 0;     // Documents that the spine names and the book does not contain.
    std::uint64_t stylesGiven = 0;      // The sheets that the documents use, counted once for each document.
    std::uint32_t stylesRead = 0;       // The sheets that the check read, counted once for each book.
    std::uint32_t stylesOwn = 0;        // Documents that have their own `<style>` rules.
    // The counts of what the check left out while it found the sheets, by kind.
    std::array<std::uint32_t, epub::kSheetLeftOutKinds> stylesLeftOut{};
    std::uint32_t stylesRules = 0;         // Rules from the books' sheets that the table holds.
    std::uint32_t stylesRulesLeftOut = 0;  // Rules that did not fit in the table.
    std::uint32_t stylesTableBytes = 0;    // The most memory that one book's table of rules used.
    std::uint32_t stylesNamesBytes = 0;    // The most memory that the names of one book's sheets used.
    std::uint32_t stylesReads = 0;         // Reads of storage.
    std::uint64_t stylesReadBytes = 0;     // The bytes of those reads.
    std::uint64_t stylesStorageUs = 0;     // Time inside storage.
    std::uint64_t stylesUs = 0;            // All the time spent.
    std::uint64_t stylesLongestUs = 0;     // The longest time for one book.

    // The cost of opening the book's file. The check opens it twice to read the
    // package, and twice more to read the entries. The storage times above
    // already include these times.
    std::uint32_t opens = 0;
    std::uint64_t openUs = 0;
    std::uint64_t openLongestUs = 0;  // The longest time for one opening.

    // The cost of reading a byte at each of kPlaces places in the file. The
    // figures above do not include it.
    std::uint32_t placeReads = 0;      // Reads of storage. A small file needs fewer reads than places.
    std::uint64_t placeReadBytes = 0;  // The bytes of those reads.
    std::uint64_t placeUs = 0;         // All the time spent.
    std::uint64_t placeLongestUs = 0;  // The longest time for one place.
  };

  // The most bytes of an entry that the check reads in one step.
  static constexpr std::size_t kChunkBytes = 4096;
  // The time that one Tick() works before it returns.
  static constexpr std::uint64_t kSliceUs = 20'000;
  // The bytes that the check checksums to time the checksum.
  static constexpr std::size_t kChecksumBytes = 64 * kChunkBytes;
  // The memory for the XML parser. It is more than any document should need, so
  // that the log shows what a document needs.
  static constexpr std::size_t kXmlMemoryBytes = 32768;
  // The memory for the package reader, which uses 16 bytes for each file and 8
  // for each document.
  static constexpr std::size_t kPackageMemoryBytes = 24576;
  // The memory for the table of a book's rules.
  static constexpr std::size_t kTableBytes = 32768;
  // The number of places in the file at which the check reads a byte: the
  // start, the end, and points between them.
  static constexpr std::size_t kPlaces = 16;

  // `brief` makes the check brief (see above). `storage`, `clock`, and `stream`
  // must outlast the check.
  BookCheck(core::Storage& storage, core::Clock& clock, core::TraceStream& stream, bool brief = false) noexcept;

  BookCheck(const BookCheck&) = delete;
  BookCheck& operator=(const BookCheck&) = delete;
  ~BookCheck() override;

  // Starts a run, unless one is active.
  void Begin() noexcept override;

  // Does the next steps of the run, if one is active.
  void Tick() noexcept override;

  bool Working() const noexcept override { return state_ == State::kRunning; }
  bool WorkWaiting() const noexcept override { return Working(); }

  State CurrentState() const noexcept { return state_; }

  // Return the number of books, the number of books that failed, and the sum of
  // all the books' figures, for the current run or the last run.
  std::uint32_t Books() const noexcept { return books_; }
  std::uint32_t FailedBooks() const noexcept { return failedBooks_; }
  const Figures& Totals() const noexcept { return totals_; }
  // Returns how long the checksum of kChecksumBytes took.
  std::uint64_t ChecksumUs() const noexcept { return checksumUs_; }
  // Return how long the longest step took, and what it did, such as "reading a
  // package".
  std::uint64_t LongestStepUs() const noexcept { return longestStepUs_; }
  const char* LongestStepName() const noexcept;
  // Returns the checksum of everything that the parser found in the last book
  // that the check finished.
  std::uint32_t XmlChecksum() const noexcept { return xmlChecksum_; }
  // Returns the checksum of the package of the last book that the check began
  // (epub/package_digest.h), or 0 if the check could not read the package.
  std::uint32_t PackageChecksum() const noexcept { return packageChecksum_; }
  // Returns the checksum of that book's table of contents (epub/toc_digest.h),
  // or 0 if the check read none.
  std::uint32_t TocChecksum() const noexcept { return tocChecksum_; }
  // Returns the checksum of the sheets that the book's documents use
  // (epub/sheets_digest.h), or 0 if the check did not look for them.
  std::uint32_t StylesChecksum() const noexcept { return stylesChecksum_; }
  // Returns whether the check finds style sheets. It does not if it is brief,
  // or if it could not allocate the memory.
  bool FindsStyles() const noexcept { return styles_ != nullptr; }

 private:
  using Meter = reader::StorageMeter;

  // Feeds the XML parser the current entry. It reads the entry one chunk at a
  // time, exactly as ReadEntry() does, and passes the parser as much of the
  // chunk as the parser requests.
  class Feeder final : public core::ByteSource {
   public:
    explicit Feeder(BookCheck& owner) noexcept : owner_(owner) {}

    // Prepares for another entry.
    void Start() noexcept;
    [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override;

    // Returns whether the check has read the entry to its end, or has failed to
    // read it.
    bool Ended() const noexcept { return ended_; }
    // The time spent reading and inflating, for all entries.
    std::uint64_t SourceUs() const noexcept { return sourceUs_; }
    // The bytes passed to the parser since Start().
    std::uint64_t Given() const noexcept { return given_; }

   private:
    BookCheck& owner_;
    std::span<const std::uint8_t> pending_;  // The part of the chunk that the parser has not received yet.
    bool ended_ = false;
    bool failed_ = false;
    std::uint64_t sourceUs_ = 0;
    std::uint64_t given_ = 0;
  };

  enum class Step : std::uint8_t {
    kNone,
    kChecksum,
    kOpenDirectory,
    kOpenFolder,
    kNextBook,
    kReadPackage,
    kSumPackage,
    kReadToc,
    kReadStyles,
    kReadPlaces,
    kOpenBook,
    kNextEntry,
    kParseEntry,
    kReadEntry,
    kFindEntry,
    kEndBook,
  };

  void DoStep() noexcept;
  void TimeChecksum() noexcept;
  void NextBook() noexcept;
  void ReadPackage() noexcept;
  // Reads the directory entry of one document of the spine in each step, for
  // the checksum of the package. Then logs what the package holds.
  void SumPackage() noexcept;
  // Logs that the check could not read the book's package, and continues
  // without it.
  void PackageNotRead(std::string_view why) noexcept;
  void ReadToc() noexcept;
  void ReadStyles() noexcept;
  // Logs the figures for the style sheets of the current book.
  void SayStyles() noexcept;
  void ReadPlaces() noexcept;
  void OpenBook() noexcept;
  void NextEntry() noexcept;
  void ParseEntry() noexcept;
  void ReadEntry() noexcept;
  void FindEntry() noexcept;
  void EndBook() noexcept;
  // Records how often the check opened the current book's file, and how long
  // that took.
  void CountOpens() noexcept;

  // Reads the next chunk of the entry and counts it. Returns what
  // ZipEntryReader::Read() returned.
  std::ptrdiff_t PullChunk() noexcept;
  // Records how the read of the entry ended, and moves to the next step.
  void EndEntryRead() noexcept;

  // Moves to the step that the walk does next.
  void LookForBook() noexcept;
  // Logs the figures of all the books, and ends the run.
  void EndRun() noexcept;
  // Records that an entry is not sound. `number` is counted from 1.
  void EntryFailed(std::uint32_t number, epub::ZipStatus status) noexcept;
  // Ends a book whose file the check could not open as a ZIP file.
  void BookFailed(std::string_view why) noexcept;
  void CloseBook() noexcept;
  void MoveTo(Step step) noexcept;
  void Finish(bool passed) noexcept;
  std::string_view Path() const noexcept { return walk_.Path(); }

  core::Clock& clock_;
  core::TraceStream& stream_;
  Meter meter_;
  bool brief_ = false;

  State state_ = State::kIdle;
  Step step_ = Step::kNone;
  std::size_t count_ = 0;            // The pieces done within the step.
  std::uint64_t longestStepUs_ = 0;  // The time of the longest step.
  Step longestStep_ = Step::kNone;   // The longest step.
  std::uint32_t beganTrace_ = 0;
  std::uint32_t bookBeganTrace_ = 0;
  std::uint32_t checksum_ = 0;
  std::uint64_t checksumUs_ = 0;

  // Finds the books. It reads storage through the meter.
  BookWalk walk_{meter_, stream_, "book check"};

  std::uint32_t books_ = 0;
  std::uint32_t failedBooks_ = 0;
  Figures totals_;
  Figures book_;
  // The cost of finding the book's ZIP directory. `book_` includes it.
  std::uint32_t openReads_ = 0;
  std::uint64_t openUs_ = 0;
  Meter::Counts bookBegan_;  // The meter's counts when the check began the current book.
  // The first entry of the book that failed, counted from 1, and its status.
  std::uint32_t firstFailedEntry_ = 0;
  epub::ZipStatus firstFailure_ = epub::ZipStatus::kOk;

  epub::ZipArchive archive_;
  epub::ZipArchive::Cursor cursor_;
  epub::ZipEntry entry_;

  std::array<char, 256> entryName_{};
  // Aligned to four bytes, and a multiple of four bytes long, so that a
  // device's card driver can read into them directly.
  alignas(4) std::array<std::uint8_t, 4096> directoryBuffer_{};
  alignas(4) std::array<std::uint8_t, 4096> entriesBuffer_{};
  alignas(4) std::array<std::uint8_t, kChunkBytes> chunk_{};
  alignas(4) std::array<std::uint8_t, core::Inflater::kWindowBytes> window_{};
  // The check opens the book twice, as epub/zip.h advises: once for the ZIP
  // directory, and once for the entries.
  core::BlockFile directoryFile_;
  core::BlockFile entriesFile_;
  epub::ZipEntryReader entryReader_;

  // For parsing XML.
  alignas(8) std::array<std::uint8_t, kXmlMemoryBytes> xmlMemory_{};
  epub::XmlParser xml_;
  Feeder feeder_;
  epub::XmlEventDigest digest_;
  std::uint32_t xmlChecksum_ = 0;

  // For reading the package.
  alignas(8) std::array<std::uint8_t, kPackageMemoryBytes> packageMemory_{};
  epub::Package package_;
  epub::PackageDigest packageDigest_;
  std::uint32_t packageChecksum_ = 0;

  // For reading the table of contents.
  epub::TocReader toc_;
  epub::TocDigest tocDigest_;
  std::uint32_t tocChecksum_ = 0;

  // Everything else that finding the style sheets needs. Null if the check is
  // brief, or if it could not allocate the block.
  struct Styles;
  Styles* styles_ = nullptr;
  std::uint32_t stylesChecksum_ = 0;
};

}  // namespace bn::checks
