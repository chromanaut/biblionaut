#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "epub/bundle.h"

namespace bn::reader {

// The share of the book through the end of a page. Cache the totals and
// the sums before the current chapter. Move those sums across intervening
// records when the reader changes chapters. See docs/book-progress.md.
//
// Read chapter records and spine entries in separate runs to keep adjacent
// reads together on the card. Each step reads at most kRecordsPerStep records.
class BookProgress final {
 public:
  // The most records that a step reads, and how many chapters a run has.
  static constexpr std::size_t kRecordsPerStep = 32;
  static constexpr std::size_t kRunChapters = 128;

  // A share of the book: a whole percentage, and whether it is exact.
  struct Share {
    std::uint8_t percent = 0;
    bool exact = false;

    bool operator==(const Share& other) const noexcept = default;
  };

  // Progress through the end of the displayed page. The book's remaining
  // characters are known only when there is a share.
  struct Page {
    std::uint64_t bookLeft = 0;
    std::optional<std::uint32_t> chapterLeft;
    std::optional<Share> share;
  };

  // The whole percentage that `part` is of `whole`, rounded down and at most
  // 100; nothing where `whole` is 0.
  static std::optional<std::uint8_t> PercentOf(std::uint64_t part, std::uint64_t whole) noexcept;

  // Begins working out what comes before `chapter` in the open `bundle`, unless
  // what it worked out, or is working out, serves that chapter (Serves()); then
  // Step(). The bundle must stay open, with nothing else in progress in it,
  // during the scan and outlive the cached result. Call Forget() on close.
  void Begin(epub::Bundle& bundle, std::size_t chapter) noexcept;
  // Does one step of the work. Returns false once the work is over.
  bool Step() noexcept;
  // Stops the work, and forgets what it worked out: for another bundle, or
  // the same bundle opened again.
  void Forget() noexcept;
  // Replace one unimported document in a completed estimate. The importer
  // already has both inputs when the commit succeeds. The start of a chapter
  // (epub::ChapterState::kStarted) leaves the estimate as it is.
  void Imported(const epub::Bundle& bundle, std::size_t chapter, const epub::BundleChapter& record,
                std::uint32_t bytes) noexcept;

  // Whether what it worked out, or is working out, is for `chapter` of
  // `bundle` as the bundle is now.
  bool Serves(const epub::Bundle& bundle, std::size_t chapter) const noexcept;
  // The share of the book that comes before the place `through` characters
  // into the chapter that it worked out for. Nothing while the work is under
  // way, where it failed, or where the book has no characters.
  // With a share, also supply the characters left before rounding to a percent.
  std::optional<Share> ShareAt(std::uint32_t through, std::uint64_t* left = nullptr) const noexcept;
  // How many records it has read, of chapters and of the spine.
  std::uint64_t RecordsRead() const noexcept { return recordsRead_; }

 private:
  enum class State : std::uint8_t {
    kNone,      // Nothing is worked out.
    kChapters,  // It reads the chapters' records of a run,
    kSpine,     // and then the spine's records of the run's documents.
    kDone,      // It has worked out what it began.
    kFailed,    // A read of the bundle failed.
  };

  // Begins reading the chapters from from_ up to to_, in runs.
  void BeginRuns() noexcept;
  void ChaptersStep() noexcept;
  void SpineStep() noexcept;
  // Whether the spine's record of the run's chapter `index` is needed.
  bool NeedsBytes(std::size_t index) const noexcept;
  // Begins the next run, or ends the work.
  void NextRun() noexcept;
  // Adds `amount` to `sum`, or takes it away where the work moves back to an
  // earlier chapter.
  void Count(std::uint64_t& sum, std::uint64_t amount) const noexcept;

  epub::Bundle* bundle_ = nullptr;
  State state_ = State::kNone;
  // The bundle as it was: its sequence number and the checksum of its
  // package; whether every chapter was imported; and its characters.
  std::uint32_t sequence_ = 0;
  std::uint32_t package_ = 0;
  bool exact_ = false;
  std::uint64_t characters_ = 0;
  // The chapter that it works out for.
  std::size_t chapter_ = 0;
  // The chapters to read, from from_ up to to_; whether it reads them for the
  // whole book, and not only to move from one chapter to another; and whether
  // a move goes back, so that it takes away what it reads.
  std::size_t from_ = 0;
  std::size_t to_ = 0;
  bool wholeBook_ = false;
  bool back_ = false;
  // The run being read: its first chapter, how many chapters, the next of
  // them to read, whether any needs the spine's record of its document, and
  // the state of each.
  std::size_t runFrom_ = 0;
  std::size_t runCount_ = 0;
  std::size_t runAt_ = 0;
  bool bytesNeeded_ = false;
  std::array<epub::ChapterState, kRunChapters> states_{};
  // What it worked out. For the whole book: the characters of the chapters
  // imported with text, and the bytes of their documents; and the bytes of the
  // documents of the chapters not imported. For the chapters before chapter_:
  // their characters, and the bytes of the documents not imported.
  std::uint64_t textCharacters_ = 0;
  std::uint64_t textBytes_ = 0;
  std::uint64_t restBytes_ = 0;
  std::uint64_t beforeCharacters_ = 0;
  std::uint64_t beforeBytes_ = 0;
  std::uint64_t recordsRead_ = 0;
};

}  // namespace bn::reader
