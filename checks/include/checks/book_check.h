#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/clock.h"
#include "core/inflate.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "epub/document_sheets.h"
#include "epub/package.h"
#include "epub/toc.h"
#include "epub/toc_digest.h"
#include "epub/xml.h"
#include "epub/xml_digest.h"
#include "epub/zip.h"
#include "reader/device_check.h"
#include "reader/storage_meter.h"

namespace bn::checks {

// Reads every book on the card from end to end, to find out on a device
// whether the ZIP reader, the inflater, the XML parser and the package
// reader work there, and how fast they are. It writes nothing to the card.
//
//   1. times the checksum alone, over 256 KB held in memory;
//   2. lists /books and each folder in it, one level down and no
//      further, or the top directory and its folders if there is no
//      /books or no book in it;
//   3. treats each file it finds whose name ends in ".epub" as a book, and
//      first opens it as an EPUB reader would. It finds the book's directory
//      and reads its package (epub/package.h), which states the book's title
//      and where its documents are, and then reads its table of contents
//      (epub/toc.h). Next it finds the style sheets that each document of the
//      spine requests (epub/document_sheets.h), in reading order. It opens each
//      document at the position the package records for it and reads the
//      document's head: the sheets it links, the sheets those import, and its
//      own `<style>` rules, all into one table of the book's rules. Last,
//      before it closes the book, it reads a little at sixteen places far apart
//      in the file, jumping back and forth, to measure what seeking to a place
//      in a file costs on this card;
//   4. opens the book again, reads every entry to its end, which checks
//      the entry's size and checksum, and looks up each entry by name;
//   5. parses each entry with an XML file's name as it reads the entry,
//      counts what the parser finds, and computes a checksum of it;
//   6. logs the figures for each book, and for all of them together, as
//      lines of text on the diagnostic stream.
//
// Step 3 does what `bn-epub info`, `bn-epub toc` and `bn-css sheets --spine`
// do to a file on the desktop, step 4 does what `bn-zip check` does, read
// for read, and step 5 does what `bn-xml book` does, so that the results
// can be compared. A book should produce the same package and the same table
// of contents (compared by their checksums, epub/package_digest.h and
// epub/toc_digest.h) in the same number of reads. Its documents should
// receive the same sheets (compared by their checksum,
// epub/sheets_digest.h) in the same number of reads. It should produce the
// same entries, the same bytes and the same number of reads again, and its
// XML should produce the same events.
//
// The check measures time four ways: the time inside storage, which on a
// device is the card; the time reading out compressed entries, less
// storage's share, which is the processor inflating and checksumming; the
// time parsing XML, less the time reading and inflating it; and the total.
// It counts reading the package and reading the table of contents
// separately, in time and in reads, and includes them in none of those
// four. Nor does it include finding the sheets, or seeking from place to
// place.
//
// A brief check stops at step 3 for each book. It reads no book through,
// and finds no document's sheets, since that means reading every
// document's head. A brief run takes seconds where a full run takes
// minutes, and still reports for each book whether it opens, what its
// package and table of contents are, and what opening it and seeking
// within it cost.
//
// The check works for about 20 ms each Tick() and then returns to the
// application, so a run takes longer in wall-clock time than the times it
// reports, which count only its own work. It does all its work in steps,
// and each step is one call into the code under test: reading from an
// entry, parsing a piece of a document, reading a piece of a package or of
// a table of contents, opening a document, or doing a step of finding its
// sheets. A Tick() overruns its 20 ms by as long as its last step takes,
// so the last line the check logs reports which step took longest and how
// long it took. On a device, that line shows whether each of those calls
// is as short as the application needs it to be.
//
// Used by one task. It is about 109 KB, most of that the inflater's
// window, the XML parser's memory and the package reader's memory: too big
// for a stack. Finding the sheets needs a second block of about 42 KB,
// which a check that is not brief allocates for itself when it is
// constructed. That block holds the table of a book's rules (kTableBytes),
// the names of its sheets, a document's `<style>` text, and the CSS
// reader. If the check cannot allocate the block, it logs that and finds
// no document's sheets.
class BookCheck final : public reader::DeviceCheck {
 public:
  enum class State : std::uint8_t {
    kIdle,  // Never run.
    kRunning,
    kPassed,  // Every book was read and every entry of it was sound, and there was at least one book.
    kFailed,
  };

  // The figures for reading one book, or for all of them together.
  struct Figures {
    std::uint32_t entries = 0;
    std::uint32_t failedEntries = 0;  // Could not be read, or differed from what the directory records.
    std::uint64_t bytesOut = 0;       // The bytes the entries hold,
    std::uint64_t bytesIn = 0;        // and the bytes they occupy in the file.
    std::uint64_t inflatedOut = 0;    // The same two for the compressed entries alone:
    std::uint64_t inflatedIn = 0;     // what the inflater produced, and what it consumed.
    std::uint32_t reads = 0;          // Reads of storage,
    std::uint64_t readBytes = 0;      // and the bytes they read.
    std::uint64_t storageUs = 0;      // Time spent inside storage.
    std::uint64_t inflateUs = 0;      // Time reading out compressed entries, less storage's share.
    std::uint64_t workUs = 0;         // All the time spent.

    // The entries with an XML file's name, which the check parses as it
    // reads them.
    std::uint32_t xmlDocuments = 0;
    std::uint32_t xmlNotXml = 0;      // Of them, those the parser stopped in: not XML, or not in an encoding it knows.
    std::uint32_t xmlRefused = 0;     // And those that needed more memory than the parser has.
    std::uint64_t xmlBytes = 0;       // The bytes the check gave the parser.
    std::uint32_t xmlEvents = 0;      // The events the parser found there (epub/xml_digest.h),
    std::uint64_t xmlEventBytes = 0;  // and how many bytes of them the check checksummed.
    // Time parsing, less the time reading and inflating. It includes the
    // time the check spends counting and checksumming what the parser found.
    std::uint64_t xmlUs = 0;
    // The most memory the parser used for one document, and how many
    // documents used more than 8, 12 and 16 KB of it.
    std::uint32_t xmlMostMemory = 0;
    std::uint32_t xmlOver8K = 0;
    std::uint32_t xmlOver12K = 0;
    std::uint32_t xmlOver16K = 0;

    // Opening the book and reading its package. The figures above include
    // none of this.
    std::uint32_t packagesRead = 0;
    std::uint32_t packagesNotRead = 0;    // The check opened the file but could not read its package.
    std::uint32_t packageReads = 0;       // Reads of storage, including those that find the directory,
    std::uint64_t packageReadBytes = 0;   // and the bytes they read.
    std::uint64_t packageStorageUs = 0;   // Time spent inside storage,
    std::uint64_t packageUs = 0;          // and all the time it took.
    std::uint64_t packageLongestUs = 0;   // The longest one book took,
    std::uint32_t packageMostMemory = 0;  // and the most of the package reader's memory one book used.

    // Reading the book's table of contents, which the check does next, with
    // the book still open. The figures above include none of this either.
    std::uint32_t tocsRead = 0;
    std::uint32_t tocsNav = 0;       // Of those read, how many were a nav and not an NCX.
    std::uint32_t tocsNone = 0;      // The book has none.
    std::uint32_t tocsNotRead = 0;   // The book has one, which the check could not read.
    std::uint32_t tocEntries = 0;    // The entries of those read.
    std::uint32_t tocReads = 0;      // Reads of storage,
    std::uint64_t tocReadBytes = 0;  // and the bytes they read.
    std::uint64_t tocStorageUs = 0;  // Time spent inside storage,
    std::uint64_t tocUs = 0;         // and all the time it took.
    std::uint64_t tocLongestUs = 0;  // The longest one book took.

    // Finding the sheets that each document of the spine requests, which
    // the check does next, with the book still open. The figures above
    // include none of this either.
    std::uint32_t stylesBooks = 0;      // Books whose documents had their sheets found.
    std::uint32_t stylesDocuments = 0;  // The documents of their spines that are in the book,
    std::uint32_t stylesUnopened = 0;   // those of them that could not be opened,
    std::uint32_t stylesAbsent = 0;     // and the documents a spine names that the book does not contain.
    std::uint64_t stylesGiven = 0;      // The sheets the documents received, counted once per document that has it.
    std::uint32_t stylesRead = 0;       // The sheets read, each once for its book.
    std::uint32_t stylesOwn = 0;        // The documents with `<style>` rules of their own.
    // What finding the sheets left out, by kind.
    std::array<std::uint32_t, epub::kSheetLeftOutKinds> stylesLeftOut{};
    std::uint32_t stylesRules = 0;         // The rules kept from the books' sheets,
    std::uint32_t stylesRulesLeftOut = 0;  // and those the table had no room for.
    std::uint32_t stylesTableBytes = 0;    // The most memory one book's table of rules used,
    std::uint32_t stylesNamesBytes = 0;    // and the most that the names of one book's sheets used.
    std::uint32_t stylesReads = 0;         // Reads of storage,
    std::uint64_t stylesReadBytes = 0;     // and the bytes they read.
    std::uint64_t stylesStorageUs = 0;     // Time spent inside storage,
    std::uint64_t stylesUs = 0;            // and all the time it took.
    std::uint64_t stylesLongestUs = 0;     // The longest one book took.

    // Opening the book's file, which the check does four times for each
    // book: twice to read its package and twice to read it through. The
    // figures above include this time as storage time; here it is counted
    // separately.
    std::uint32_t opens = 0;
    std::uint64_t openUs = 0;
    std::uint64_t openLongestUs = 0;  // The longest time one opening took.

    // Seeking to kPlaces places far apart in the file and reading a block
    // at each. The figures above include none of this.
    std::uint32_t placeReads = 0;      // Reads of storage, which in a small file are fewer than the places,
    std::uint64_t placeReadBytes = 0;  // and the bytes they read.
    std::uint64_t placeUs = 0;         // The total time the seeks took,
    std::uint64_t placeLongestUs = 0;  // and the time the longest one took.
  };

  // How much of an entry is read out at a time.
  static constexpr std::size_t kChunkBytes = 4096;
  // How long one Tick() works before it returns.
  static constexpr std::uint64_t kSliceUs = 20'000;
  // How much is checksummed to time the checksum.
  static constexpr std::size_t kChecksumBytes = 64 * kChunkBytes;
  // The memory that the check passes to the XML parser: more than any document
  // should need, so that the memory a document uses is the memory it needs.
  static constexpr std::size_t kXmlMemoryBytes = 32768;
  // The memory that the check passes to the package reader for a book's files
  // and documents: 16 bytes per file and 24 per document.
  static constexpr std::size_t kPackageMemoryBytes = 24576;
  // The memory that the check passes to the table of a book's rules: more than
  // any book of the library needs (the most is 24 KB).
  static constexpr std::size_t kTableBytes = 32768;
  // How many places in a book's file the check seeks to: its start, its
  // end, and fourteen between, in an order that puts each far from the one
  // before.
  static constexpr std::size_t kPlaces = 16;

  // With `brief`, the check reads no book through (see above).
  BookCheck(core::Storage& storage, core::Clock& clock, core::TraceStream& stream, bool brief = false) noexcept;

  BookCheck(const BookCheck&) = delete;
  BookCheck& operator=(const BookCheck&) = delete;
  ~BookCheck() override;

  // Starts a run from the beginning, unless one is under way.
  void Begin() noexcept override;

  // Does the next pieces of a run, if one is under way.
  void Tick() noexcept override;

  bool Working() const noexcept override { return state_ == State::kRunning; }

  State CurrentState() const noexcept { return state_; }

  // For the last run, or for the run under way so far: how many books
  // there were, how many of them failed, and the figures for all of them.
  std::uint32_t Books() const noexcept { return books_; }
  std::uint32_t FailedBooks() const noexcept { return failedBooks_; }
  const Figures& Totals() const noexcept { return totals_; }
  // How long checksumming kChecksumBytes took.
  std::uint64_t ChecksumUs() const noexcept { return checksumUs_; }
  // How long the longest step took, and what it was doing: "reading a
  // package", "parsing an entry", ...
  std::uint64_t LongestStepUs() const noexcept { return longestStepUs_; }
  const char* LongestStepName() const noexcept;
  // The checksum of everything the parser found in the XML of the last
  // book the check finished, over its documents one after another.
  std::uint32_t XmlChecksum() const noexcept { return xmlChecksum_; }
  // The checksum of what the package of the last book the check began
  // holds (epub/package_digest.h); 0 if the check could not read it.
  std::uint32_t PackageChecksum() const noexcept { return packageChecksum_; }
  // The same for the entries of its table of contents (epub/toc_digest.h);
  // 0 if it has none, or none that the check could read.
  std::uint32_t TocChecksum() const noexcept { return tocChecksum_; }
  // The same for the sheets its documents received (epub/sheets_digest.h);
  // 0 if the check did not look for them.
  std::uint32_t StylesChecksum() const noexcept { return stylesChecksum_; }
  // Whether this check finds the sheets of documents at all: not if it is
  // brief, and not if there was no memory for it.
  bool FindsStyles() const noexcept { return styles_ != nullptr; }

 private:
  using Meter = reader::StorageMeter;

  // Feeds the XML parser the entry that the check is reading. It reads the
  // entry a chunk at a time, exactly as reading the entry out does, and
  // passes the parser as much of the chunk as the parser requests.
  class Feeder final : public core::ByteSource {
   public:
    explicit Feeder(BookCheck& owner) noexcept : owner_(owner) {}

    // Gets ready for another entry.
    void Start() noexcept;
    [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override;

    // The entry has been read to its end, or has failed.
    bool Ended() const noexcept { return ended_; }
    // Time spent reading the entry, inflating included, over all entries.
    std::uint64_t SourceUs() const noexcept { return sourceUs_; }
    // Bytes handed to the parser since Start().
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
  void OpenDirectory() noexcept;
  void OpenFolder() noexcept;
  void NextBook() noexcept;
  void ReadPackage() noexcept;
  void ReadToc() noexcept;
  void ReadStyles() noexcept;
  // Logs the figures for finding the sheets of the current book.
  void SayStyles() noexcept;
  void ReadPlaces() noexcept;
  void OpenBook() noexcept;
  void NextEntry() noexcept;
  void ParseEntry() noexcept;
  void ReadEntry() noexcept;
  void FindEntry() noexcept;
  void EndBook() noexcept;

  // Reads the next chunk of the entry, counting it. Returns what the
  // ZipEntryReader returned: how many bytes, 0 at the end, less on failure.
  std::ptrdiff_t PullChunk() noexcept;
  // After the entry has been read as far as it goes, records how the read
  // ended and moves on.
  void EndEntryRead() noexcept;

  // Looks in the top directory next, if that is not where it has just
  // looked; otherwise ends the run.
  void LookInTopDirectoryOrFinish() noexcept;
  // Records that an entry is not sound: its number, counted from 1, and
  // how it failed.
  void EntryFailed(std::uint32_t number, epub::ZipStatus status) noexcept;
  // Ends a book that could not be read at all.
  void BookFailed(std::string_view why) noexcept;
  void CloseBook() noexcept;
  void CloseListings() noexcept;
  void MoveTo(Step step) noexcept;
  void Finish(bool passed) noexcept;
  std::string_view Path() const noexcept { return {path_.data(), pathLength_}; }

  core::Clock& clock_;
  core::TraceStream& stream_;
  Meter meter_;
  bool brief_ = false;

  State state_ = State::kIdle;
  Step step_ = Step::kNone;
  std::size_t count_ = 0;            // Pieces done within the step.
  std::uint64_t longestStepUs_ = 0;  // The longest any step has taken,
  Step longestStep_ = Step::kNone;   // and which it was.
  std::uint32_t beganTrace_ = 0;
  std::uint32_t bookBeganTrace_ = 0;
  std::uint32_t checksum_ = 0;
  std::uint64_t checksumUs_ = 0;

  // The directories that the check is listing: the one it looks for books
  // in, and one folder in it at a time. With the book open twice, that is
  // as many as storage allows open at once.
  std::array<core::DirectoryHandle, 2> listings_{core::kNoDirectory, core::kNoDirectory};
  std::size_t depth_ = 0;  // Which of the two the check is listing.
  bool inTopDirectory_ = false;
  std::uint32_t foldersPassedOver_ = 0;  // Folders inside a folder, which the check does not look in.
  // The path of the current book is its directory's path, a '/', and its
  // name. These are the lengths of the part before a name found in each of
  // the two directories.
  std::array<std::size_t, 2> prefixLengths_{};
  std::size_t pathLength_ = 0;
  std::uint32_t booksHere_ = 0;
  std::uint32_t bookSize_ = 0;

  std::uint32_t books_ = 0;
  std::uint32_t failedBooks_ = 0;
  Figures totals_;
  Figures book_;
  // What finding the book's directory cost, included in book_.
  std::uint32_t openReads_ = 0;
  std::uint64_t openUs_ = 0;
  // How many entries the listing of each directory has returned so far,
  // and which of them was the current book: opening a file means going
  // past the names listed before it.
  std::array<std::uint32_t, 2> listed_{};
  std::uint32_t bookListedAt_ = 0;
  Meter::Counts bookBegan_;  // The meter's counts when the check began the current book.
  // The first of its entries that failed, counted from 1, and how.
  std::uint32_t firstFailedEntry_ = 0;
  epub::ZipStatus firstFailure_ = epub::ZipStatus::kOk;

  epub::ZipArchive archive_;
  epub::ZipArchive::Cursor cursor_;
  epub::ZipEntry entry_;

  std::array<char, core::Storage::kMaxPath> path_{};
  std::array<char, 256> entryName_{};
  // Aligned, and a multiple of four bytes long, so that a device's card
  // driver uses them as they are.
  alignas(4) std::array<std::uint8_t, 4096> directoryBuffer_{};
  alignas(4) std::array<std::uint8_t, 4096> entriesBuffer_{};
  alignas(4) std::array<std::uint8_t, kChunkBytes> chunk_{};
  alignas(4) std::array<std::uint8_t, core::Inflater::kWindowBytes> window_{};
  // The check opens the book twice, once for its directory and once for
  // its entries, as epub/zip.h advises.
  core::BlockFile directoryFile_;
  core::BlockFile entriesFile_;
  epub::ZipEntryReader entryReader_;

  // For the XML: the parser with its memory, the Feeder, and the digest of
  // everything the parser finds in a book.
  alignas(8) std::array<std::uint8_t, kXmlMemoryBytes> xmlMemory_{};
  epub::XmlParser xml_;
  Feeder feeder_;
  epub::XmlEventDigest digest_;
  std::uint32_t xmlChecksum_ = 0;

  // For the package: the package reader with its memory.
  alignas(8) std::array<std::uint8_t, kPackageMemoryBytes> packageMemory_{};
  epub::Package package_;
  std::uint32_t packageChecksum_ = 0;

  // For the table of contents: the TocReader, and the digest of its
  // entries.
  epub::TocReader toc_;
  epub::TocDigest tocDigest_;
  std::uint32_t tocChecksum_ = 0;

  // For the sheets that the documents request: everything that finding them
  // needs besides the members above, in a separate block. Null in a brief
  // check, and when the check could not allocate it.
  struct Styles;
  Styles* styles_ = nullptr;
  std::uint32_t stylesChecksum_ = 0;
};

}  // namespace bn::checks
