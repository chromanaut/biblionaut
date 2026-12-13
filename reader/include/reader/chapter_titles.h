#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>

#include "core/block_file.h"
#include "epub/bundle.h"
#include "layout/chapter_pager.h"

namespace bn::reader {

// Finds the title of the part of a book that a page is in, from the entries
// of the book's table of contents that its bundle keeps
// (epub/book_bundle.h), for the line below the page.
//
// For a chapter, it reads the contents once. It keeps the entries that point
// into the chapter's document, at most kMostEntries of them, the first in the
// contents' order. It also keeps one entry for a page before all of those:
// among the entries that point into an earlier document, the last in the
// contents' order of those that point into the latest such document.
//
// It then finds where in the chapter the id that each kept entry points to
// is, with a segment reader of its own. It allocates the reader and its page
// for that, about 5.6 KB on the device, and frees them afterward. An entry with no id, an id
// that the chapter does not have, or a search that fails, places the entry
// at the chapter's start; where the memory is not free, every entry is
// there.
//
// A page's title is the label of the chapter's entry that is placed latest
// at or before the page's first line. Among entries placed at the same line,
// it is the last in the contents' order, because a nested entry that begins
// where its parent does is the more specific. Where none of the chapter's
// entries is placed at or before the page, the title is the label of the
// entry for a page before them all, and otherwise there is none.
//
// The work goes a step at a time. A step reads at most kEntriesPerStep
// entries of the contents, or takes one step of the segment reader.
//
// Used by one task.
class ChapterTitles {
 public:
  // The most entries of a chapter that it keeps.
  static constexpr std::size_t kMostEntries = 32;
  // The most entries of the contents that a step reads.
  static constexpr std::size_t kEntriesPerStep = 16;
  // The most bytes of a title that it reads.
  static constexpr std::size_t kMostTitleBytes = 160;

  ChapterTitles() noexcept;
  ~ChapterTitles();
  ChapterTitles(const ChapterTitles&) = delete;
  ChapterTitles& operator=(const ChapterTitles&) = delete;

  // Begins finding the titles of `chapter`, whose record is `record`, in
  // the open `bundle`, whose file is `file`; then Step(). The bundle must
  // stay open, with nothing else in progress in it, until the work is over
  // or Forget(). Forgets the titles found before.
  void Begin(epub::Bundle& bundle, core::BlockFile& file, std::size_t chapter,
             const epub::BundleChapter& record) noexcept;
  // Does one step of the work. Returns false once the work is over.
  bool Step() noexcept;
  // Stops the work, frees the segment reader and forgets the titles.
  void Forget() noexcept;

  // Whether the titles of `chapter` are being found, or have been.
  bool Begun(std::size_t chapter) const noexcept { return state_ != State::kNone && chapter_ == chapter; }
  // Whether the titles of `chapter` have been found.
  bool Found(std::size_t chapter) const noexcept { return state_ == State::kFound && chapter_ == chapter; }
  // The title of the page that begins at `place` in the chapter whose titles
  // were found, as much of it as kMostTitleBytes holds. Empty where there is
  // none, or it cannot be read. The text stays valid until the next call,
  // and it reads the bundle only when the title is another entry's.
  std::string_view TitleAt(layout::ChapterPlace place) noexcept;

 private:
  enum class State : std::uint8_t { kNone, kReading, kPlacing, kFound };

  // A kept entry of the contents: where its label and its id are in the
  // contents, and where it is placed in the chapter.
  struct Entry {
    std::uint32_t labelAt = 0;
    std::uint16_t labelBytes = 0;
    std::uint8_t idBytes = 0;
    layout::ChapterPlace place;
  };
  struct Placer;

  void ReadStep() noexcept;
  void PlaceStep() noexcept;
  // Starts placing the next entry that has an id, or ends the work.
  void NextPlace() noexcept;
  void Finish() noexcept;
  std::string_view Label(std::size_t index) noexcept;

  epub::Bundle* bundle_ = nullptr;
  core::BlockFile* file_ = nullptr;
  epub::BundleChapter record_{};
  std::size_t chapter_ = 0;
  State state_ = State::kNone;

  // Reading the contents: the next entry, and where it is.
  std::size_t entry_ = 0;
  std::uint32_t at_ = 0;
  std::array<Entry, kMostEntries> entries_{};
  std::size_t count_ = 0;
  // The entry for a page before all of the chapter's, and its document.
  bool hasBefore_ = false;
  Entry before_;
  std::uint16_t beforeDocument_ = 0;

  // Placing: the entry being placed, its id, and the reader.
  std::size_t placing_ = 0;
  std::array<char, 255> id_{};
  std::unique_ptr<Placer> placer_;

  // The title last read, and which entry it is: kMostEntries for the entry
  // before them all, and kNoLabel for none.
  static constexpr std::size_t kNoLabel = kMostEntries + 1;
  std::size_t labelOf_ = kNoLabel;
  std::array<char, kMostTitleBytes> label_{};
  std::size_t labelBytes_ = 0;
};

}  // namespace bn::reader
