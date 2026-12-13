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
// A page's title is the label of the entry of the chapter's document that is
// placed latest at or before the page's first line. Among entries placed at
// the same line, it is the last in the contents' order, because a nested
// entry that begins where its parent does is the more specific. Where none of
// the chapter's entries is placed at or before the page, the title is the
// label of the last entry, in the contents' order, of those that point into
// the latest earlier document; and otherwise there is none.
//
// To find the titles around a page, it reads the contents once, and finds
// where in the chapter the id that each entry of the chapter's document
// points to is, with a segment reader of its own. It allocates the reader
// and its page for that, about 5.6 KB on the device, and frees them
// afterward. An entry with no id, an id that the chapter does not have, or a
// search that fails, places the entry at the chapter's start; where the
// memory is not free, every entry is there.
//
// A document can have any number of entries, so it keeps a window of them
// around the page: of the entries placed at or before the page, the
// kEntriesBefore placed latest, and of those placed after it, the
// kEntriesAfter placed earliest. The titles found serve each page whose title
// the window decides (Serves()): a page before the earliest entry after the
// page that the window left out, and, where it left out entries at or before
// the page, at or after the earliest entry that it kept there. For any other
// page, the caller begins again, around that page. Each time, it reads the
// contents and searches for the id of every entry of the chapter's document,
// so reading a document of more entries than the window holds from its start
// to its end costs those searches about once more for each kEntriesAfter
// entries.
//
// The work goes a step at a time. A step reads at most kEntriesPerStep
// entries of the contents, or takes one step of the segment reader.
//
// Used by one task.
class ChapterTitles {
 public:
  // The most entries of a chapter that it keeps: placed at or before the
  // page, and placed after it.
  static constexpr std::size_t kEntriesBefore = 8;
  static constexpr std::size_t kEntriesAfter = 24;
  // The most entries of the contents that a step reads.
  static constexpr std::size_t kEntriesPerStep = 16;
  // The most bytes of a title that it reads.
  static constexpr std::size_t kMostTitleBytes = 160;

  ChapterTitles() noexcept;
  ~ChapterTitles();
  ChapterTitles(const ChapterTitles&) = delete;
  ChapterTitles& operator=(const ChapterTitles&) = delete;

  // Begins finding the titles around the page that begins at `place` in
  // `chapter`, whose record is `record`, in the open `bundle`, whose file is
  // `file`; then Step(). The bundle must stay open, with nothing else in
  // progress in it, until the work is over or Forget(). Forgets the titles
  // found before.
  void Begin(epub::Bundle& bundle, core::BlockFile& file, std::size_t chapter, const epub::BundleChapter& record,
             layout::ChapterPlace place) noexcept;
  // Does one step of the work. Returns false once the work is over.
  bool Step() noexcept;
  // Stops the work, frees the segment reader and forgets the titles.
  void Forget() noexcept;

  // Whether the titles found serve the page that begins at `place` in
  // `chapter`, or the titles being found are those around that page.
  bool Serves(std::size_t chapter, layout::ChapterPlace place) const noexcept;
  // The title of the page that begins at `place` in the chapter whose titles
  // were found, as much of it as kMostTitleBytes holds. Empty where there is
  // none, or it cannot be read. For a page that the titles found do not
  // serve, it may be another part's title. The text stays valid until the
  // next call, and it reads the bundle only when the title is another
  // entry's.
  std::string_view TitleAt(layout::ChapterPlace place) noexcept;

 private:
  enum class State : std::uint8_t { kNone, kReading, kOpening, kPlacing, kFound };

  // An entry of the contents: where its label and its id are in the
  // contents, which it is in the contents' order, and where it is placed in
  // the chapter.
  struct Entry {
    std::uint32_t labelAt = 0;
    std::uint16_t labelBytes = 0;
    std::uint16_t index = 0;
    std::uint8_t idBytes = 0;
    layout::ChapterPlace place;
  };
  struct Placer;

  void ReadStep() noexcept;
  void OpenStep() noexcept;
  void PlaceStep() noexcept;
  // Begins the search for the id of `pending_`. Returns false if it cannot.
  bool Search() noexcept;
  // Adds `entry`, placed, to the window, or leaves it out.
  void Keep(const Entry& entry) noexcept;
  // Whether the window serves the page that begins at `place`.
  bool Covers(layout::ChapterPlace place) const noexcept;
  void Finish() noexcept;
  // The label of `entry`, or none for null.
  std::string_view Label(const Entry* entry) noexcept;

  epub::Bundle* bundle_ = nullptr;
  core::BlockFile* file_ = nullptr;
  epub::BundleChapter record_{};
  std::size_t chapter_ = 0;
  layout::ChapterPlace target_;
  State state_ = State::kNone;

  // Reading the contents: the next entry, and where it is.
  std::size_t entry_ = 0;
  std::uint32_t at_ = 0;
  // The entry for a page before all of the chapter's, and its document.
  bool hasPrevious_ = false;
  Entry previous_;
  std::uint16_t previousDocument_ = 0;

  // Placing: the entry whose id is being searched for, the id, and the
  // reader; and whether the reader could not be allocated or opened.
  Entry pending_;
  std::array<char, 255> id_{};
  std::unique_ptr<Placer> placer_;
  bool cannotPlace_ = false;

  // The window: the entries kept at or before the page, and after it;
  // whether it left out entries at or before the page; and whether it left
  // out entries after the page, and the earliest place of those.
  std::array<Entry, kEntriesBefore> atOrBefore_{};
  std::size_t atOrBeforeCount_ = 0;
  std::array<Entry, kEntriesAfter> after_{};
  std::size_t afterCount_ = 0;
  bool leftOutBefore_ = false;
  bool leftOutAfter_ = false;
  layout::ChapterPlace firstLeftOut_;

  // The title last read, and the entry it is the label of.
  const Entry* labelOf_ = nullptr;
  std::array<char, kMostTitleBytes> label_{};
  std::size_t labelBytes_ = 0;
};

}  // namespace bn::reader
