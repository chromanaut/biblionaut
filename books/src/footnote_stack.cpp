#include "books/footnote_stack.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "epub/segment.h"

namespace bn::reader {

void FootnoteStack::NoteRefersTo(std::vector<Footnote> references, std::size_t pageChapter) noexcept {
  references_ = std::move(references);
  if (open_.size() >= kMostOpen) {
    references_.clear();
    return;
  }
  const std::size_t source = open_.size() == 1 ? pageChapter : open_[open_.size() - 2].note.chapter;
  std::erase_if(references_, [this, source](const Footnote& target) {
    if (target.ReturnsTo(source, open_.back().note)) {
      return true;
    }
    return std::ranges::any_of(open_, [&target](const Level& level) {
      return level.note.chapter == target.chapter && level.note.id == target.id;
    });
  });
}

FootnoteStack::Search FootnoteStack::Open(std::size_t index) noexcept {
  Level& level = open_.emplace_back();
  level.note = std::move(references_[index]);
  references_.clear();
  return {.goal = {.chapter = level.note.chapter, .entry = Entry::kDown, .place = {}}, .id = level.note.id};
}

FootnoteStack::Next FootnoteStack::PageFound(PageFinder& finder) noexcept {
  Level& level = open_.back();
  const layout::ChapterPage& page = finder.Page();
  if (!level.start) {
    if ((!level.note.id.empty() && !finder.FoundId()) || page.first.block != finder.Wanted().place.block) {
      return Next::kMissing;
    }
    level.start = page.first;
  }
  // A page that the finder filled upward can begin before the note.
  if (page.first < *level.start) {
    return Next::kFindStart;
  }
  // An import of the rest of the chapter can add paragraphs to the note.
  if (level.blocks != finder.Reader().Blocks()) {
    range_.Begin(level.start->block, level.note.id, finder.Reader());
    return Next::kFindEnd;
  }
  if (page.first.block >= level.end) {
    return Next::kMissing;
  }
  level.more = page.next.block < level.end && page.next > page.first;
  // Stores the direction too. If the finder filled this page upward, a page
  // filled down from the same first line may end at another line.
  level.shown = {.chapter = level.note.chapter,
                 .entry = page.filledDown ? Entry::kDown : Entry::kUp,
                 .place = page.filledDown ? page.first : page.next};
  return Next::kDraw;
}

FootnoteStack::Ending FootnoteStack::EndStep(PageFinder& finder) noexcept {
  const epub::SegmentStatus status = range_.Step(finder.Reader());
  if (status != epub::SegmentStatus::kOk) {
    return status == epub::SegmentStatus::kMore ? Ending::kMore : Ending::kNotRead;
  }
  Level& level = open_.back();
  if (range_.Unresolved() && finder.HasStart(level.note.chapter)) {
    return Ending::kNeedsWhole;
  }
  level.end = range_.End();
  level.blocks = finder.Reader().Blocks();
  return Ending::kFound;
}

std::span<const layout::ChapterLine> FootnoteStack::NoteLines(
    std::span<const layout::ChapterLine> lines) const noexcept {
  const std::uint32_t limit = open_.back().end;
  return {lines.begin(),
          std::ranges::find_if(lines, [limit](const layout::ChapterLine& line) { return line.block >= limit; })};
}

NoteWords FootnoteStack::Missing() noexcept {
  Level& level = open_.back();
  level.start.reset();
  level.more = false;
  references_.clear();
  return {.title = "Footnote unavailable",
          .text = open_.size() > 1 ? "Press Back or tap to return to the note."
                                   : "Press Back or tap to return to the book."};
}

FootnoteStack::Goal FootnoteStack::Start() const noexcept {
  const Level& level = open_.back();
  return {.chapter = level.note.chapter, .entry = Entry::kDown, .place = level.start.value_or(layout::ChapterPlace{})};
}

std::optional<FootnoteStack::Goal> FootnoteStack::Turn(int direction, const layout::ChapterPage& page) const noexcept {
  const Level& level = open_.back();
  if (direction > 0 && level.more) {
    return Goal{.chapter = level.note.chapter, .entry = Entry::kDown, .place = page.next};
  }
  if (direction < 0 && level.start && page.first > *level.start) {
    return Goal{.chapter = level.note.chapter, .entry = Entry::kUp, .place = page.first};
  }
  return std::nullopt;
}

std::string FootnoteStack::Hint() const {
  if (references_.size() == 1) {
    return references_.front().Title();
  }
  if (!references_.empty()) {
    return "Footnotes";
  }
  if (open_.back().more) {
    return "Next for more";
  }
  return open_.size() > 1 ? "Back to note" : "Back to book";
}

}  // namespace bn::reader
