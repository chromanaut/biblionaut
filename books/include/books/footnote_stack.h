#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "books/book_notes.h"
#include "books/footnote.h"
#include "books/footnote_range.h"
#include "books/page_finder.h"
#include "layout/chapter_lines.h"

namespace bn::reader {

// The footnotes that are open over a page of the book, and the references on
// the page or the note that the panel shows (docs/footnotes.md).
//
// The stack decides which page of a note to find, where the note ends, and
// where a press leads. It draws nothing. To show a note:
//
// 1. Call Open(), and pass its result to PageFinder::Go().
// 2. When the finder has found a page, call PageFound(), and do what it
//    returns. After kDraw, draw NoteLines().
// 3. When the note is on the panel, call NoteRefersTo().
//
// "The note on top" is the last one opened. Call the functions that use it only
// while IsOpen() is true.
class FootnoteStack final {
 public:
  using Goal = PageFinder::Goal;

  // The most notes that can be open. The last of them has no references
  // (NoteRefersTo()).
  static constexpr std::size_t kMostOpen = 8;

  // The arguments of PageFinder::Go() for a note. The stack owns `id`, so use
  // it before the next call.
  struct Search {
    Goal goal;
    std::string_view id;
  };

  // What the viewer must do with the page that the finder found.
  enum class Next : std::uint8_t {
    kMissing,    // The book does not have the note. Show Missing() instead.
    kFindStart,  // The page begins before the note. Find the page at Start().
    kFindEnd,    // The stack does not know where the note ends. Call EndStep().
    kDraw,       // Draw the lines that NoteLines() returns.
  };

  // The result of a step of the search for the note's end.
  enum class Ending : std::uint8_t {
    kMore,        // Call EndStep() again.
    kFound,       // Call PageFound() again.
    kNeedsWhole,  // Call PageFinder::NeedsWhole(), because the rest of the chapter may move the end.
    kNotRead,     // The card failed to read the chapter.
  };

  // Returns whether a note covers the page of the book.
  bool IsOpen() const noexcept { return !open_.empty(); }

  // The references on the page or the note that the panel shows, in reading
  // order.
  std::span<const Footnote> References() const noexcept { return references_; }
  // Sets the references on a page of the book.
  void PageRefersTo(std::vector<Footnote> references) noexcept { references_ = std::move(references); }
  // Sets the references in the note on top. `pageChapter` is the chapter of the
  // page under the notes. Removes a reference that leads back to where the
  // reader opened the note, and one to a note that is already open. Removes all
  // of them if kMostOpen notes are open.
  void NoteRefersTo(std::vector<Footnote> references, std::size_t pageChapter) noexcept;
  void ForgetReferences() noexcept { references_.clear(); }

  // Opens the note of References()[index], and clears the references.
  Search Open(std::size_t index) noexcept;
  // Closes the note on top.
  void CloseTop() noexcept { open_.pop_back(); }
  void CloseAll() noexcept { open_.clear(); }

  // Call this when the finder has found a page for the note on top.
  Next PageFound(PageFinder& finder) noexcept;
  // Does one step of the search for the note's end, in the chapter that the
  // finder has open.
  Ending EndStep(PageFinder& finder) noexcept;
  // Returns the part of a page's `lines` that is before the end of the note on
  // top.
  std::span<const layout::ChapterLine> NoteLines(std::span<const layout::ChapterLine> lines) const noexcept;
  // Returns the words to show if the note on top cannot be shown. The next
  // press then closes the note.
  NoteWords Missing() noexcept;

  std::size_t Chapter() const noexcept { return open_.back().note.chapter; }
  // The first page of the note on top.
  Goal Start() const noexcept;
  // The page of the note on top that the viewer drew last. The finder lays it
  // out again in the same way.
  Goal Shown() const noexcept { return open_.back().shown; }
  // Returns the page of the note after `page` (1) or before it (-1). Returns
  // nothing if the note has no such page, and the press must close the note.
  std::optional<Goal> Turn(int direction, const layout::ChapterPage& page) const noexcept;

  // The line above the page of the note on top, and the line below it, which
  // tells the reader what a press does.
  std::string Title() const { return open_.back().note.Title(); }
  std::string Hint() const;

 private:
  using Entry = PageFinder::Entry;

  struct Level {
    Footnote note;
    // The start of the note, once the finder has found it.
    std::optional<layout::ChapterPlace> start;
    Goal shown;
    // The block after the note's last, and how many blocks the chapter had when
    // the stack found it.
    std::uint32_t end = 0;
    std::uint32_t blocks = 0;
    bool more = false;  // Whether the note continues after the page drawn last.
  };

  std::vector<Level> open_;
  std::vector<Footnote> references_;
  FootnoteRange range_;
};

}  // namespace bn::reader
