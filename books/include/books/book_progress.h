#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "epub/bundle.h"

namespace bn::reader {

// Calculates how much of the book comes before the end of a page, as a
// percentage and in characters (docs/book-progress.md).
//
// Call Begin() for the chapter shown, and then Step() until it returns false.
// After that, ShareAt() returns the share for any place in the chapter without
// a read. Call Imported() after each import, so that the next Begin() does not
// have to read the records again.
//
// Each step reads at most kRecordsPerStep records from the bundle. A failed
// read ends the work, and ShareAt() then returns nothing.
class BookProgress final {
 public:
  // The most records that a step reads.
  static constexpr std::size_t kRecordsPerStep = 32;
  // How many chapter records BookProgress reads before it reads the spine
  // records of the same chapters.
  static constexpr std::size_t kRunChapters = 128;

  // `exact` is false for an estimate, while chapters remain to import.
  struct Share {
    std::uint8_t percent = 0;
    bool exact = false;

    bool operator==(const Share& other) const noexcept = default;
  };

  // The progress at the end of a page. `bookLeft` and `chapterLeft` are the
  // characters after the page. `bookLeft` is valid only if there is a share.
  struct Page {
    std::uint64_t bookLeft = 0;
    std::optional<std::uint32_t> chapterLeft;
    std::optional<Share> share;
  };

  // Returns `part` as a percentage of `whole`, rounded down and at most 100, or
  // nothing if `whole` is 0.
  static std::optional<std::uint8_t> PercentOf(std::uint64_t part, std::uint64_t whole) noexcept;

  // Begins to count what comes before `chapter` in `bundle`. Does nothing if
  // Serves() is already true. The bundle must stay open until Step() returns
  // false, with no other work in progress in it. ShareAt() also uses it, so
  // call Forget() before it is destroyed.
  void Begin(epub::Bundle& bundle, std::size_t chapter) noexcept;
  // Does one step of the work. Returns false once the work has ended.
  bool Step() noexcept;
  // Stops the work and discards the results. Call this when the shelf opens a
  // bundle, even the same one again.
  void Forget() noexcept;
  // Replaces the estimate for `chapter` after the importer has committed it.
  // `record` is the chapter's new record, and `bytes` the size of its document.
  // If only the start of the chapter is imported, the estimate stays.
  void Imported(const epub::Bundle& bundle, std::size_t chapter, const epub::BundleChapter& record,
                std::uint32_t bytes) noexcept;

  // Returns whether the results, or the work in progress, are for `chapter` and
  // for the current contents of `bundle`.
  bool Serves(const epub::Bundle& bundle, std::size_t chapter) const noexcept;
  // Returns the share of the book before the place that is `through` characters
  // into the chapter passed to Begin(). Returns nothing if the work has not
  // finished, if it failed, or if the book has no characters. If it returns a
  // share, it also sets `left` to the number of characters after that place.
  std::optional<Share> ShareAt(std::uint32_t through, std::uint64_t* left = nullptr) const noexcept;
  // How many chapter and spine records BookProgress has read, for tests.
  std::uint64_t RecordsRead() const noexcept { return recordsRead_; }

 private:
  enum class State : std::uint8_t {
    kNone,
    kChapters,  // Reading the chapter records of a run.
    kSpine,     // Reading the spine records of the same run.
    kDone,      // The sums are complete.
    kFailed,    // A read of the bundle failed.
  };

  // Begins to read the chapters from from_ up to to_, in runs.
  void BeginRuns() noexcept;
  void ChaptersStep() noexcept;
  void SpineStep() noexcept;
  // Returns whether the sums need the document size of chapter `index` of the
  // run.
  bool NeedsBytes(std::size_t index) const noexcept;
  // Begins the next run, or ends the work.
  void NextRun() noexcept;
  // Adds `amount` to `sum`, or subtracts it if the reader moved back to an
  // earlier chapter.
  void Count(std::uint64_t& sum, std::uint64_t amount) const noexcept;

  epub::Bundle* bundle_ = nullptr;
  State state_ = State::kNone;
  // The bundle's state when the work began, or after the last Imported(): its
  // sequence number, its package checksum, whether every chapter was imported,
  // and its characters.
  std::uint32_t sequence_ = 0;
  std::uint32_t package_ = 0;
  bool exact_ = false;
  std::uint64_t characters_ = 0;
  // The chapter that Begin() received.
  std::size_t chapter_ = 0;
  // The chapters to read, from from_ up to to_. wholeBook_ is false if they are
  // only the chapters between the previous chapter and the new one. back_ is
  // true if the new chapter is the earlier of the two, so that Count()
  // subtracts.
  std::size_t from_ = 0;
  std::size_t to_ = 0;
  bool wholeBook_ = false;
  bool back_ = false;
  // The current run: its first chapter, its length, the next chapter in it to
  // read, whether any chapter needs its spine record, and the state of each.
  std::size_t runFrom_ = 0;
  std::size_t runCount_ = 0;
  std::size_t runAt_ = 0;
  bool bytesNeeded_ = false;
  std::array<epub::ChapterState, kRunChapters> states_{};
  // The sums for the whole book: the characters of the imported chapters that
  // have text, the bytes of their documents, and the bytes of the documents
  // that are not imported. An exact share does not need these three.
  std::uint64_t textCharacters_ = 0;
  std::uint64_t textBytes_ = 0;
  std::uint64_t restBytes_ = 0;
  // The sums for the chapters before chapter_: the characters that are
  // imported, and the bytes of the documents that are not.
  std::uint64_t beforeCharacters_ = 0;
  std::uint64_t beforeBytes_ = 0;
  std::uint64_t recordsRead_ = 0;
};

}  // namespace bn::reader
