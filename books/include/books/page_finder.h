#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "books/pagination_key.h"
#include "books/wanted_start.h"
#include "books/workspace.h"
#include "core/block_file.h"
#include "core/clock.h"
#include "core/trace_stream.h"
#include "core/work_slice.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/place_file.h"
#include "epub/segment.h"
#include "layout/chapter_hyphenators.h"
#include "layout/chapter_pager.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "layout/page_chooser.h"
#include "layout/paragraph_setter.h"

namespace bn::reader {

// Finds the page that the book viewer (reader/book_viewer.h) requests, and lays
// it out. While the viewer shows a page, the finder lays out the next and the
// previous page ahead, and the pages that the viewer counts. See
// docs/page-finder.md.
//
// To find a page, call Go(), and then SeekStep() or PageStep(), as the last
// Found requires. Each call does one bounded step. The finder skips a document
// that has nothing to show, or whose bytes are damaged. It stops at a chapter
// that is not imported, and if a read fails. In both cases, Again() continues
// the same search.
//
// The finder has one chapter open and one pager. A search abandons everything
// that the finder laid out ahead. To use that work, call TakeAhead() instead of
// Go().
//
// Call Start() and Book() before the first search. Stop() frees the memory for
// layout, so that an import can use it.
//
// Used by one task.
class PageFinder final {
 public:
  // The most lines on a page. The pager ends a page early at this number.
  static constexpr std::size_t kMostLines = 128;
  // The finder releases all faces if more than this number are held when it
  // begins a page.
  static constexpr std::size_t kKeptFaces = 8;
  // The number of characters to import for a page that the reader waits for
  // (StartWanted()). More than a page holds at the smallest text size.
  static constexpr std::uint32_t kStartCharacters = 2000;

  // How a goal enters a chapter.
  enum class Entry : std::uint8_t {
    kStart,  // The first page.
    kEnd,    // The last page.
    kDown,   // The page that begins with the line that holds a place.
    kUp,     // The page that ends above a place.
    kAbout,  // The page to show on entering the chapter at a place (ChapterPager::BeginAbout()).
  };

  // A request for a page. `direction` is where to look if the chapter has
  // nothing to show: in the next chapter (1), in the previous chapter (-1), or
  // nowhere (0).
  struct Goal {
    std::size_t chapter = 0;
    Entry entry = Entry::kStart;
    layout::ChapterPlace place;
    int direction = 0;
  };

  // The state of the search.
  enum class Found : std::uint8_t {
    kSeeking,      // The finder is looking for a chapter or opening it: call SeekStep().
    kPaging,       // The pager is laying out the page: call PageStep() until it returns false, then PagingDone().
    kPage,         // The page is laid out: Chapter(), Page(), and Lines() return it.
    kRefused,      // The importer refused the chapter: show its note (Record()).
    kCutShort,     // The page is the note after a chapter that was cut short (OpenRecord()).
    kNotImported,  // The chapter in Wanted() is not imported, or not as far as the page. Import as much as
                   // StartWanted() returns, and call Again().
    kNoChapter,    // No chapter in the direction of the search has anything to show.
    kNotAgain,     // The finder could not lay out the page of a goal with no direction.
    kCardFailed,   // Storage failed to read the bundle: call Again() to retry.
  };

  // Whether a search stops at a chapter, and the reason.
  enum class Holds : std::uint8_t {
    kSomething,    // Stops: the chapter has a page or a note to show.
    kNotImported,  // Stops: the chapter is not imported, or only its start is and the page is not in it.
    kNothing,      // Skips the chapter: it is empty, or the document is not a chapter.
  };
  // Returns what a search does at the chapter with this record.
  static Holds HoldsOf(const epub::BundleChapter& record) noexcept;

  // The finder lays out pages with `setting`, which uses `fonts` and `measure`.
  // `choices` are the choices that the caller passes to the setting: the finder
  // reads the page's height from them. `defaultLanguage` is the tag of the
  // application's default language. All of them must outlast the finder.
  PageFinder(core::Clock& clock, core::TraceStream& stream, draw::FontImage& fonts, layout::FaceMeasure& measure,
             layout::FaceSetting& setting, const layout::ReadingChoices& choices,
             std::string_view defaultLanguage) noexcept;
  // Sets the source that can supply the measure for a whole paragraph. Call
  // this only while the pager has no work. The finder passes the source to each
  // pager that Start() creates, so the source must outlast the finder.
  void UseParagraphSource(layout::ParagraphSource& source) noexcept {
    source_ = &source;
    if (pager_) {
      pager_->UseParagraphSource(source_);
    }
  }
  ~PageFinder();
  PageFinder(const PageFinder&) = delete;
  PageFinder& operator=(const PageFinder&) = delete;

  // Allocates the memory for layout, in `region` or on the heap. `hyphenators`
  // has one for each built-in table, and must outlast the finder. Returns false
  // if the memory does not fit: then call Stop(), and do not search.
  bool Start(std::span<layout::Hyphenator> hyphenators, WorkspaceRegion* region = nullptr) noexcept;
  // Frees that memory, closes the open chapter, and forgets every page. After
  // the next Start(), call Book() before a search.
  void Stop() noexcept;

  // Sets the book: `bundle`, which is open and reads through `file`, and
  // `language`, the book's own language tag, or empty. All three must stay
  // unchanged until Close().
  //
  // Call this again after an import into the same bundle. The finder then
  // closes a chapter of which it opened only the start, and looks again for the
  // first page of a next chapter that was not imported.
  void Book(epub::Bundle& bundle, core::BlockFile& file, std::string_view language) noexcept;
  // Closes the open chapter, and forgets the book and every page.
  void Close() noexcept;
  // Forgets the pages laid out ahead and what the pager remembers of blocks.
  // Call this when the setting or the page's size has changed.
  void Forget() noexcept;
  // Releases all faces if more than kKeptFaces are held. Call this before
  // drawing a screen in the page's place, such as the menu, whose faces may not
  // fit in the image beside the page's. If it releases them, the finder also
  // forgets the pages laid out ahead.
  void MakeRoomForScreen() noexcept;
  // Returns the paragraph setter, for text on a screen, or null after Stop().
  // Forgets the pages laid out ahead, because the setter may hold part of one.
  // Finish with the setter before you call the finder again.
  layout::ParagraphSetter* LendSetter() noexcept;

  // Begins the search for the page of `goal`. With `id`, the finder first finds
  // that id in the goal's chapter, and replaces the goal's place with the id's.
  // If the chapter does not have the id, the goal keeps its place. The finder
  // copies `id`.
  void Go(const Goal& goal, std::string_view id = {}) noexcept;
  // Returns whether the last search found its id, and text at or after the id
  // in the chapter. If not, the page found is the page at the goal's own place
  // or the chapter's last page, so it does not show the footnote with that id.
  bool FoundId() const noexcept { return foundId_; }
  // Begins the search for the page where the reader left the book: the page
  // that begins with the line at `place`. If the bundle was made under other
  // text rules than `place`, the finder uses the place's position in the source
  // document.
  void GoWhereLeft(const epub::SavedPlace& place) noexcept;
  // Repeats the last search, and reads the chapter's record again. Call this
  // after kNotImported, once the chapter is imported, or after kCardFailed,
  // once you have opened the bundle's file again (core/storage.h).
  void Again() noexcept;
  // Ends the search with kCardFailed. Call this if the card fails a read while
  // you draw the page found or a page laid out ahead. Again() then repeats the
  // last search.
  Found DrawingFailed() noexcept { return CardFailed(); }
  // The goal of the search. The finder changes the goal when it skips a
  // chapter, finds an id, or finds the place where the reader left the book.
  const Goal& Wanted() const noexcept { return goal_; }
  // Returns how much of the goal's chapter to import after kNotImported: the
  // start, for the chapter's first page or a page at an id, unless the start was
  // too short, and otherwise the whole chapter.
  WantedStart StartWanted() const noexcept;
  // Does one step of finding or opening the chapter. Call it after kSeeking.
  Found SeekStep() noexcept;
  // Does one step of laying out the page. Call it after kPaging. Returns false
  // once the pager has finished. Then call PagingDone() for the result.
  bool PageStep() noexcept;
  Found PagingDone() noexcept;
  // Begins the search again in the whole chapter. Call this if the imported
  // start is too short for the caller, for example to find the end of a
  // footnote.
  Found NeedsWhole() noexcept;

  // The page found: its chapter, where it begins and ends, and its lines. The
  // next search replaces them, and CopyAhead() and NextChapterStep() replace
  // the lines with those of the next page.
  std::size_t Chapter() const noexcept { return goal_.chapter; }
  const layout::ChapterPage& Page() const noexcept { return page_; }
  std::span<const layout::ChapterLine> Lines() const noexcept { return {lines_.get(), lineCount_}; }
  // Forgets the page found. Also forgets the next page if its lines are in
  // Lines(), or if the finder is looking for it in the next chapter.
  void ForgetPage() noexcept {
    lineCount_ = 0;
    if (ahead_ == Ahead::kCopied || ahead_ == Ahead::kFinding) {
      DropAhead();
    }
  }
  // The segment reader of the open chapter, from which the viewer draws a page.
  epub::SegmentReader& Reader() noexcept { return reader_; }
  // The record that the finder read last, the open chapter's record, and the
  // place after the open chapter's last line.
  const epub::BundleChapter& Record() const noexcept { return record_; }
  const epub::BundleChapter& OpenRecord() const noexcept { return openRecord_; }
  layout::ChapterPlace End() const noexcept { return pager_->End(); }
  // Returns whether `chapter` is the open chapter, to which OpenRecord() and
  // End() then apply. The chapter shown may not be open: the finder closes it
  // when it opens the next chapter, and in Stop().
  bool HasOpen(std::size_t chapter) const noexcept { return chapterOpen_ && openChapter_ == chapter && pager_; }
  // Returns whether `chapter` is open and only its start is imported.
  bool HasStart(std::size_t chapter) const noexcept { return HasOpen(chapter) && OpenIsStart(); }

  // Returns the key for the open chapter's page count, without reading a file.
  // Returns nothing if `chapter` is not open, if only its start is, or if the
  // fonts in use have no layout checksum (docs/pagination-key.md).
  std::optional<PaginationKey> CountKey(std::size_t chapter) const noexcept;

  // Laying out the next page ahead. `chapter` is the chapter shown, and `from`
  // is the place where the page shown ends.
  //
  // CanSetAhead() returns whether AheadStep() has work: the chapter is open,
  // and the finder has neither finished the next page nor found that it is not
  // in this chapter. SettingAhead() returns whether the pager is laying out the
  // page.
  bool CanSetAhead(std::size_t chapter) const noexcept;
  bool SettingAhead() const noexcept { return ahead_ == Ahead::kSetting; }
  // Lays out the next page until input arrives or time runs out. If the chapter ends
  // at `from`, this only records it. CanFindNext() then returns true, unless the
  // chapter was cut short or only its start is imported.
  void AheadStep(std::size_t chapter, layout::ChapterPlace from, const core::Deadline& deadline) noexcept;
  // Returns whether the page shown is the last of `chapter` and
  // NextChapterStep() has work.
  bool CanFindNext(std::size_t chapter) const noexcept {
    return aheadChapter_ == chapter && (ahead_ == Ahead::kFinding || (ahead_ == Ahead::kInNext && HasOpen(chapter)));
  }
  // Returns the chapter that holds the next page, if the page shown is the last
  // of `chapter` and NextChapterStep() found that chapter not imported.
  std::optional<std::size_t> NextNotImported(std::size_t chapter) const noexcept {
    return aheadChapter_ == chapter && ahead_ == Ahead::kWaiting ? std::optional(goal_.chapter) : std::nullopt;
  }
  // Looks for the first page of the next chapter until input arrives or time runs out.
  // Once the finder has the page, its lines are in Lines(), as after
  // CopyAhead(). The search closes the chapter shown when it opens the next
  // chapter. If that chapter is not imported, the finder waits for Book(). If
  // the next page is a note, or there is none, the finder leaves the search to
  // the press.
  void NextChapterStep(const core::Deadline& deadline) noexcept;
  // Returns whether the page of `goal` is laid out ahead, or the finder is
  // laying it out or looking for it in the next chapter. TakeAhead() then uses
  // that work.
  bool CanTakeAhead(const Goal& goal) const noexcept;
  // Returns whether the next page is laid out ahead and has lines.
  bool AheadSet(std::size_t chapter, layout::ChapterPlace from) const noexcept;
  // Copies the lines of the next page into Lines(), so that the viewer can draw
  // it ahead, and the pager is free for other work. TakeAhead() can still
  // return the page.
  void CopyAhead() noexcept;
  // The chapter of the next page.
  std::size_t AheadChapter() const noexcept { return aheadPageChapter_; }
  // Returns the start and the end of the next page. Call this only while
  // AheadSet() is true.
  const layout::ChapterPage& AheadPage() const noexcept {
    return ahead_ == Ahead::kCopied ? aheadPage_ : pager_->Page();
  }
  // Continues as a search for `goal` would, from the page laid out ahead. Call
  // this only while CanTakeAhead(goal) is true. Returns kPage, or the state of
  // a search that is not finished.
  Found TakeAhead(const Goal& goal) noexcept;
  // Records whether the viewer has drawn any part of the next page ahead. While
  // it has, AheadStep() and BeforeStep() begin no page that would first require
  // a release of the faces, because the viewer still needs them for the drawing.
  void DrawnAhead(bool drawn) noexcept { drawnAhead_ = drawn; }
  // Whether the page found was laid out ahead, in part or in full, and how long
  // the finder worked on it before the viewer requested it. Both are valid
  // until ForgetCameAhead().
  bool CameAhead() const noexcept { return cameAhead_; }
  std::uint64_t CameAheadUs() const noexcept { return cameAheadUs_; }
  void ForgetCameAhead() noexcept { cameAhead_ = false; }

  // Returns whether BeforeStep() can lay out the previous page, which is the
  // page of `goal`. The goal must be kDown or kUp in the open chapter. The
  // pager must be free: the finder has copied the next page (CopyAhead()), or
  // will not lay it out in this chapter.
  bool CanSetBefore(const Goal& goal) const noexcept;
  // Lays out the previous page until input arrives or time runs out.
  void BeforeStep(const Goal& goal, const core::Deadline& deadline) noexcept;

  // Returns whether CountStep() can lay out a page for the viewer to count
  // (books/page_count.h): all of `chapter` is open, and the pager is free.
  // Counting discards the previous page if it is laid out ahead, so count
  // first.
  bool CanCount(std::size_t chapter) const noexcept;
  // The result of CountStep() and OtherStep().
  enum class Counted : std::uint8_t {
    kMore,    // The pager is laying out the page: call CountStep() again.
    kPage,    // The page is laid out: CountedPage() returns it.
    kFailed,  // The pager could not lay out the page.
  };
  // Lays out the page at `from` until input arrives or time runs out.
  // Keeps all faces for drawing the next page and returns kFailed if
  // another face cannot fit. If the finder starts other work before
  // kPage, the next call restarts layout.
  Counted CountStep(layout::ChapterPlace from, const core::Deadline& deadline) noexcept;
  // Counting another document of the same section (books/section_pages.h),
  // which `reader` has open. Call OtherStep() only while CanCount() is true for
  // the open chapter.
  //
  // TablesFor() returns the hyphenation tables for the document. CountKey()
  // returns its key, or nothing if the fonts have no layout checksum.
  layout::ChapterHyphenators TablesFor(const epub::SegmentReader& reader) const noexcept;
  std::optional<PaginationKey> CountKey(std::size_t chapter, const epub::BundleChapter& record,
                                        const layout::ChapterHyphenators& tables) const noexcept;
  // Lays out a page of the document, as CountStep() does. `begin` is whether to
  // begin the page at `from` or to continue it. OtherStep() creates `pager` if
  // it is empty. That pager uses the finder's setter and arrays, so destroy it
  // before you give the finder other work, unless the page is finished.
  Counted OtherStep(epub::SegmentReader& reader, const layout::ChapterHyphenators& tables,
                    std::optional<layout::ChapterPager>& pager, layout::ChapterPlace from, bool begin,
                    const core::Deadline& deadline) noexcept;

  // The page that CountStep() laid out, after kPage and until the finder begins
  // other work.
  const layout::ChapterPage& CountedPage() const noexcept { return pager_->Page(); }

 private:
  // The next step of a search for a chapter.
  enum class Seek : std::uint8_t {
    kRecord,  // Read the chapter's record.
    kOpen,    // Continue opening its segment.
    kLeft,    // Continue finding, by its source position, where the reader left the book.
    kId,      // Continue finding the id.
    kBegin,   // Begin the pager.
  };

  // The state of the next page.
  enum class Ahead : std::uint8_t {
    kNone,     // Not begun.
    kSetting,  // The pager is laying it out.
    kSet,      // The pager has finished. It has the page, or found no page at that place.
    kCopied,   // Its lines are in lines_, and its page in aheadPage_. The pager is free.
    kInNext,   // It is in the next chapter, where the finder has not looked yet.
    kFinding,  // The finder is looking for it in the next chapter. goal_ is that search's goal.
    kWaiting,  // The next chapter is not imported.
    kDone,     // It is a note, does not exist, or could not be laid out ahead. The finder does not try again.
  };
  // The state of the previous page.
  enum class Before : std::uint8_t {
    kNone,     // Not begun.
    kSetting,  // The pager is laying it out.
    kSet,      // The pager has finished it.
    kDone,     // It could not be laid out ahead. The finder does not try again.
  };
  static bool SameGoal(const Goal& a, const Goal& b) noexcept;
  // Returns whether the pager is free of the next page: the finder has copied
  // the page, or will not lay it out in this chapter.
  bool PagerFree() const noexcept {
    return ahead_ == Ahead::kCopied || ahead_ == Ahead::kInNext || ahead_ == Ahead::kWaiting || ahead_ == Ahead::kDone;
  }

  // The target that the finder must still find in the chapter to know the goal's
  // place.
  enum class InChapter : std::uint8_t {
    kNothing,
    kLeft,  // The place where the reader left the book (left_).
    kId,    // The id (id_).
  };

  // Returns whether only the start of the open chapter is imported.
  bool OpenIsStart() const noexcept { return openRecord_.state == epub::ChapterState::kStarted; }
  // Begin finding where the reader left the book, and the id.
  void FindLeft() noexcept;
  void FindId() noexcept;
  // Logs that the finder did not find the id, and why.
  void NoId(std::string_view why) noexcept;
  // Moves the goal to the next chapter in its direction, or returns kNotAgain
  // if the goal has no direction.
  Found Advance() noexcept;
  // Ends the search and keeps its goal. Closes the open chapter, so that
  // Again() opens it again.
  Found CardFailed() noexcept;
  Found BeginPaging() noexcept;
  // Ends the search at a note, which has no lines. Returns `note`.
  Found NoteFound(Found note) noexcept;
  void DropAhead() noexcept {
    ahead_ = Ahead::kNone;
    before_ = Before::kNone;
    counting_ = false;
  }
  // Abandons the pager's work, and forgets the pages laid out ahead. The pager
  // rejects new work while it has an unfinished page.
  void GiveUpWork() noexcept;
  Counted LayOutCount(layout::ChapterPager& pager, layout::ChapterPlace from, bool begin,
                      const core::Deadline& deadline) noexcept;
  // Releases all faces if more than kKeptFaces are held.
  void KeepFewFaces() noexcept;
  // Calls KeepFewFaces() for a page to lay out ahead. If the viewer has drawn
  // the next page from faces that this would release, releases nothing and
  // returns false.
  bool KeepFewFacesAhead() noexcept;

  core::Clock& clock_;
  core::TraceStream& stream_;
  draw::FontImage& fonts_;
  layout::FaceMeasure& measure_;
  layout::FaceSetting& setting_;
  const layout::ReadingChoices& choices_;
  std::string_view defaultLanguage_;
  std::span<layout::Hyphenator> hyphenators_;

  // The book, and the open chapter.
  epub::Bundle* bundle_ = nullptr;
  core::BlockFile* file_ = nullptr;
  std::string_view bookLanguage_;
  std::size_t chapters_ = 0;
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> readerPage_{};
  epub::SegmentReader reader_{readerPage_};
  // Whether reader_ has a chapter open, which chapter, and its record.
  bool chapterOpen_ = false;
  std::size_t openChapter_ = 0;
  epub::BundleChapter openRecord_;

  // The search: its goal, what it still has to find for the goal's place, and
  // the place or the id to find.
  Goal goal_;
  InChapter toFind_ = InChapter::kNothing;
  epub::SavedPlace left_;
  std::string id_;
  bool foundId_ = false;
  // Whether the page needs more than the start of the goal's chapter.
  bool needsWhole_ = false;
  Seek seek_ = Seek::kRecord;
  epub::BundleChapter record_;

  // The pages laid out ahead.
  Ahead ahead_ = Ahead::kNone;
  Before before_ = Before::kNone;
  // The next page: the chapter shown and where the page shown ends, the chapter
  // of the next page, whether the pager is laying it out (in kFinding), and how
  // long the finder has worked on it.
  std::size_t aheadChapter_ = 0;
  layout::ChapterPlace aheadFrom_;
  std::size_t aheadPageChapter_ = 0;
  bool findingPages_ = false;
  std::uint64_t aheadUs_ = 0;
  // The previous page: its goal, and how long the finder has worked on it.
  Goal beforeGoal_;
  std::uint64_t beforeUs_ = 0;
  // Whether the viewer has drawn the next page from the faces held.
  bool drawnAhead_ = false;
  // Whether the pager is laying out a page to count, and where that page
  // begins.
  bool counting_ = false;
  layout::ChapterPlace countFrom_;
  // CameAhead() and CameAheadUs().
  bool cameAhead_ = false;
  std::uint64_t cameAheadUs_ = 0;

  // The setter and the pager, the memory that they use, and the lines of the
  // page found.
  WorkspacePtr<layout::LineBreaker::Node[]> nodes_;
  WorkspacePtr<layout::ParagraphSetter::Record[]> records_;
  WorkspacePtr<layout::ParagraphSetter> setter_;
  WorkspacePtr<layout::PageFromBottom::Entry[]> entries_;
  WorkspacePtr<layout::ChapterLine[]> pagerLines_;
  WorkspacePtr<layout::ChapterLine[]> lines_;
  std::size_t lineCount_ = 0;
  layout::ParagraphSource* source_ = nullptr;
  WorkspacePtr<layout::ChapterPager> pager_;
  // The page found, and the next page once its lines are in lines_.
  layout::ChapterPage page_;
  layout::ChapterPage aheadPage_;
};

}  // namespace bn::reader
