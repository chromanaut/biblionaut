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

// The footnotes that are open over a page of the book, and the references of
// the page or the note on the panel (docs/footnotes.md).
//
// A note covers the page as the menu does, and a reference in a note opens
// another note over it. The page of the book, and its saved place, stay
// underneath. The stack decides which page of a note to find, where the note
// ends, and where a press leads. It draws nothing: the viewer passes each Goal
// to the finder, and tells the stack what the finder found.
class FootnoteStack final {
 public:
  using Goal = PageFinder::Goal;

  // The most notes that are open at once. The references of the last one lead
  // nowhere (NoteRefersTo()).
  static constexpr std::size_t kMostOpen = 8;

  // A page of a note, at `id` in the goal's chapter (PageFinder::Go()). The
  // stack owns the id: use it before the next call.
  struct Search {
    Goal goal;
    std::string_view id;
  };

  // What to do with the page that the finder found for the note on top.
  enum class Next : std::uint8_t {
    kMissing,    // The book has no such note: show Missing() in its place.
    kFindStart,  // The page begins before the note: find the page at Start().
    kFindEnd,    // The end of the note is not known yet: call EndStep().
    kDraw,       // Draw the lines that NoteLines() returns.
  };

  // The state of finding where the note ends.
  enum class Ending : std::uint8_t {
    kMore,        // Call EndStep() again.
    kFound,       // Call PageFound() again.
    kNeedsWhole,  // The rest of the chapter can move the end (PageFinder::NeedsWhole()).
    kNotRead,     // The card failed to read the chapter.
  };

  // Whether a note covers the page of the book. Every function below that
  // concerns the note on top needs one.
  bool IsOpen() const noexcept { return !open_.empty(); }

  // The references of the page or the note on the panel, in reading order.
  std::span<const Footnote> References() const noexcept { return references_; }
  // Sets those of a page of the book.
  void PageRefersTo(std::vector<Footnote> references) noexcept { references_ = std::move(references); }
  // Sets those of the note on top, over a page in `pageChapter`. Leaves out a
  // reference that leads back to where the note was opened from, and one to a
  // note that is already open. Keeps none where kMostOpen notes are open.
  void NoteRefersTo(std::vector<Footnote> references, std::size_t pageChapter) noexcept;
  void ForgetReferences() noexcept { references_.clear(); }

  // Opens the note of References()[index], and forgets the references.
  Search Open(std::size_t index) noexcept;
  // Closes the note on top.
  void CloseTop() noexcept { open_.pop_back(); }
  void CloseAll() noexcept { open_.clear(); }

  // The finder found a page for the note on top.
  Next PageFound(PageFinder& finder) noexcept;
  // One step of finding where the note ends, in the chapter that the finder has
  // open.
  Ending EndStep(PageFinder& finder) noexcept;
  // The lines of a page that belong to the note on top.
  std::span<const layout::ChapterLine> NoteLines(std::span<const layout::ChapterLine> lines) const noexcept;
  // The note on top cannot be shown: the words that take its place. A press then
  // closes it.
  NoteWords Missing() noexcept;

  std::size_t Chapter() const noexcept { return open_.back().note.chapter; }
  // The first page of the note on top.
  Goal Start() const noexcept;
  // The page of it drawn last, laid out the same way.
  Goal Shown() const noexcept { return open_.back().shown; }
  // The page of it after `page` (1) or before it (-1), or nothing where the note
  // has none there and the press closes it.
  std::optional<Goal> Turn(int direction, const layout::ChapterPage& page) const noexcept;

  // The texts above and below the page of the note on top: its title, and what
  // a press does next.
  std::string Title() const { return open_.back().note.Title(); }
  std::string Hint() const;

 private:
  using Entry = PageFinder::Entry;

  struct Level {
    Footnote note;
    // Where the note begins, once the finder has found it.
    std::optional<layout::ChapterPlace> start;
    Goal shown;
    // The block after its last, and how many blocks the chapter had when the
    // stack found that.
    std::uint32_t end = 0;
    std::uint32_t blocks = 0;
    bool more = false;  // The note goes on after the page drawn last.
  };

  std::vector<Level> open_;
  std::vector<Footnote> references_;
  FootnoteRange range_;
};

}  // namespace bn::reader
