#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "books/page_finder.h"
#include "books/shelf_importer.h"

namespace bn::reader {

// Chooses the chapter that the book viewer imports next while the reader reads
// a page. docs/import-ahead-chooser.md explains the order.
//
// It reads nothing itself. ImportAhead calls Begin() with the page shown, and
// then repeats:
//
//   Next()     returns the chapter whose record to read, or nothing if there is
//              no other chapter to check: then call Finish()
//   Add()      decides from that record: import the chapter, read the next
//              record, or call Finish()
//
// Also call Finish() if a record cannot be read. After an import, continue with
// Next(), which returns the same chapter again. NeedsRest() returns whether the
// import has to wait. Used by one task.
class ImportAheadChooser final {
 public:
  // The chapters that it may choose: none, the chapter shown and the chapter
  // that Down reaches from it, or every chapter of the book.
  enum class Reach : std::uint8_t {
    kNothing,
    kNextChapter,
    kRestOfBook,
  };
  // The most failed chapters that it records. After one more failure, it
  // chooses nothing more in the book.
  static constexpr std::size_t kMostFailed = 8;

  // The caller's next step after Add().
  enum class Finding : std::uint8_t {
    kGoOn,     // Read the record of the chapter that Next() returns.
    kImport,   // Import this chapter.
    kNothing,  // Call Finish(): there is nothing to import within reach.
  };

  // The page shown, and what decides how soon an import may begin there.
  struct Shown {
    std::size_t chapter = 0;
    // Only the start of the chapter is imported.
    bool startOnly = false;
    // The page is the last of its chapter, and the chapter is whole.
    bool endsChapter = false;
    // The chapter that Down reaches from the page, if the page finder found
    // that it is not imported (PageFinder::NextNotImported()).
    std::optional<std::size_t> missing = std::nullopt;
    // The reader has stayed on the page for a while.
    bool rested = false;
    // The viewer keeps the memory of its pages during an import, so a press
    // pauses the import instead of ending it.
    bool keepsPages = false;
  };

  explicit ImportAheadChooser(Reach reach) noexcept : reach_(reach) {}

  // Changes the reach. Call this before Begin().
  void SetReach(Reach reach) noexcept { reach_ = reach; }

  // Forgets the failed chapters and the last Finish(), because the viewer
  // opened a book.
  void BookOpened() noexcept;
  // Returns whether the chooser may choose anything in this book. False if the
  // reach is kNothing, or if the failures stopped imports ahead.
  bool MayImport() const noexcept { return reach_ != Reach::kNothing && !stopped_; }

  // Returns whether the import of the next chapter must wait until the reader
  // has stayed on the page shown, because the next press could end that import.
  // If the answer depends on a record, returns false until Add() has received
  // that record. So also call this after Add() returns kImport.
  bool NeedsRest(const Shown& shown) const noexcept;

  // Begins a search at the chapter shown, of a book of `chapters` chapters.
  void Begin(const Shown& shown, std::size_t chapters) noexcept;
  std::optional<std::size_t> Next() noexcept;
  Finding Add(PageFinder::Holds holds) noexcept;
  void Finish() noexcept { finishedFrom_ = from_; }

  // Returns whether the last finished search in this book began at chapter
  // `chapter`.
  bool FinishedFrom(std::size_t chapter) const noexcept { return finishedFrom_ == chapter; }
  // The chapter at which the last search began.
  std::size_t From() const noexcept { return from_; }
  // The chapter that Down reaches from From(): the first after it that has
  // something to show or has not been imported. Empty until Add() has received
  // that chapter's record, and if there is no such chapter.
  std::optional<std::size_t> DownTo() const noexcept { return downTo_; }

  // Records that the import of chapter `chapter` failed for the reason `why`,
  // whether the import was ahead or the reader waited for it. The chooser does
  // not choose the chapter again in this book. If `why` applies to every
  // chapter, or if kMostFailed other chapters have failed, it chooses nothing
  // more in the book.
  void Failed(std::size_t chapter, ShelfImporter::NotImported why) noexcept;

 private:
  bool HasFailed(std::size_t chapter) const noexcept;

  Reach reach_;
  // The chapter at which the search began, and the number of chapters in the
  // book.
  std::size_t from_ = 0;
  std::size_t chapters_ = 0;
  // The position of the chapter that Next() returns: how many chapters it is
  // from from_, and whether it is before from_.
  std::size_t away_ = 0;
  bool before_ = false;
  // Whether downTo_ is not imported because its import failed.
  bool downFailed_ = false;
  // Whether Next() is looking for up_, and whether up_ is not imported.
  bool findUp_ = false;
  bool upMissing_ = false;
  std::size_t up_ = 0;  // The chapter that Up reaches from from_.
  std::optional<std::size_t> downTo_;
  std::optional<std::size_t> finishedFrom_;
  // The failed chapters, and whether the chooser chooses nothing more in the
  // book.
  std::array<std::size_t, kMostFailed> failed_{};
  std::size_t failedCount_ = 0;
  bool stopped_ = false;
};

}  // namespace bn::reader
