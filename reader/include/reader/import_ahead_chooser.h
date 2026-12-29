#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "reader/page_finder.h"
#include "reader/shelf_importer.h"

namespace bn::reader {

// Chooses which chapter the book viewer (reader/book_viewer.h) imports next
// while the reader reads the page shown: first the chapter shown, where only
// its start is imported (epub::ChapterState::kStarted), then the nearest that
// has not been imported, after the chapter shown and then, where the reach is
// the rest of the book, before it. It also finds the chapter that Down from the
// chapter shown reaches, and records the chapters that the viewer could not
// import, so that it does not choose them again.
//
// It reads nothing itself. The viewer reads the records of the chapters that
// it names, one at a time, and so can stop between any two of them:
//
//   Begin(the chapter shown, how many the book has)
//   Next()     the chapter whose record the viewer reads next, or none once
//              there is no other in reach, or while MayImport() is false
//   Add()      what that record holds: whether the viewer imports the chapter,
//              reads the next record, or has nothing to import
//   Finish()   once there is nothing to import, or the viewer could not read
//              a record, so that the viewer does not read the records again
//              from the same chapter (FinishedFrom())
//
// After the viewer has imported a chapter, it goes on with Next(), which names
// that chapter again: its record now holds something else.
//
// It decides neither when the viewer imports ahead nor what a press does to
// the import. It is used by one task at a time.
class ImportAheadChooser final {
 public:
  // How far it goes: nowhere; to the chapter that Down from the chapter shown
  // reaches; or to every chapter that has not been imported, those after the
  // chapter shown first, nearest first, then those before it, nearest first.
  // Each reach but the first includes the chapter shown.
  enum class Reach : std::uint8_t {
    kNothing,
    kNextChapter,
    kRestOfBook,
  };
  // How many chapters that the viewer could not import it records. Once more
  // fail, the viewer imports nothing more ahead in the book.
  static constexpr std::size_t kMostFailed = 8;

  // What the record that Add() was given means for the viewer.
  enum class Finding : std::uint8_t {
    kGoOn,     // It reads the record of the chapter that Next() names.
    kImport,   // It imports this chapter.
    kNothing,  // There is nothing to import in reach: it calls Finish().
  };

  explicit ImportAheadChooser(Reach reach) noexcept : reach_(reach) {}

  // Changes how far it goes. Call before Begin().
  void SetReach(Reach reach) noexcept { reach_ = reach; }

  // The viewer opened a book: forgets the chapters that failed, and where it
  // found nothing to import.
  void BookOpened() noexcept;
  // Whether the viewer may import ahead in this book at all: false where the
  // reach is nothing, or after Failed() has ruled out the rest of the book.
  bool MayImport() const noexcept { return reach_ != Reach::kNothing && !stopped_; }

  // Begins at chapter `chapter`, the chapter shown, of a book of `chapters`.
  void Begin(std::size_t chapter, std::size_t chapters) noexcept;
  std::optional<std::size_t> Next() noexcept;
  Finding Add(PageFinder::Holds holds) noexcept;
  void Finish() noexcept { finishedFrom_ = from_; }

  // Whether it found nothing to import from chapter `chapter` since the book
  // was opened.
  bool FinishedFrom(std::size_t chapter) const noexcept { return finishedFrom_ == chapter; }
  // The chapter it last began at.
  std::size_t From() const noexcept { return from_; }
  // The chapter that Down from From() reaches: the first after it that has
  // something to show, or that has not been imported, as the finder skips
  // chapters with nothing to show (PageFinder::HoldsOf()). None until Add()
  // has been given that chapter's record, and none from the last such chapter.
  std::optional<std::size_t> DownTo() const noexcept { return downTo_; }

  // The viewer could not import chapter `chapter`, ahead or at a press, for
  // `why`. The chooser does not choose the chapter again in this book, and
  // chooses no other either where `why` holds for every chapter, or where
  // kMostFailed others failed before it.
  void Failed(std::size_t chapter, ShelfImporter::NotImported why) noexcept;

 private:
  bool HasFailed(std::size_t chapter) const noexcept;

  Reach reach_;
  // The chapter it began at, and how many the book has; how far from that
  // chapter Next() is, and whether before it.
  std::size_t from_ = 0;
  std::size_t chapters_ = 0;
  std::size_t away_ = 0;
  bool before_ = false;
  std::optional<std::size_t> downTo_;
  std::optional<std::size_t> finishedFrom_;
  // The chapters that failed, and whether the rest of the book is ruled out.
  std::array<std::size_t, kMostFailed> failed_{};
  std::size_t failedCount_ = 0;
  bool stopped_ = false;
};

}  // namespace bn::reader
