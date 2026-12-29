#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "core/block_file.h"
#include "core/clock.h"
#include "core/trace_stream.h"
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
#include "reader/pagination_key.h"
#include "reader/wanted_start.h"
#include "reader/workspace.h"

namespace bn::reader {

// Finds the page of a book that the book viewer (reader/book_viewer.h)
// requests, and lays it out. The finder looks up the page's chapter in the open
// bundle and opens it, and the chapter pager (layout/chapter_pager.h) chooses
// the page: filled down from a place, filled up to a place, or the page about a
// place.
//
// A chapter is a document of the book's spine that was imported and has
// content. The finder skips the other documents, in whichever direction it is
// moving, except a document that has not been imported yet. There the search
// stops and reports it, so that the viewer can import the document and search
// again. The page after a chapter's last page is the first page of the next
// chapter, and the page before its first page is the last page of the chapter
// before. Where the importer could not import all of a chapter, as the
// chapter's record in the bundle states (epub/import_reason.h), the viewer
// shows a note. The finder returns a refused chapter as its note, whichever way
// the goal enters it. A chapter that was cut short has its note as the page
// after its last page. The finder returns that note when the goal enters the
// chapter at its end, or requests the page down from its last line or about its
// end. A note has no lines, and the finder lays out nothing ahead from a note.
//
// Where the importer has imported only the start of a chapter
// (epub::ChapterState::kStarted), the finder shows a page of the start as long
// as the page ends before the start does. Such a page is the one that the whole
// chapter gives, because the pager reads no further than the line that no
// longer fits. For any other page of the chapter, the chapter counts as not
// imported, and the viewer has all of it imported. The finder neither counts
// the pages of a start nor lays out the page after it ahead.
//
// The finder logs and skips a chapter whose bytes are damaged, so that one
// damaged chapter does not keep the rest of the book from being read. It does
// not skip a chapter because the card failed to read it: the next read may
// succeed, and a page of another chapter would replace the place where the
// book was left. The search then stops and reports the failure (kCardFailed),
// with its goal unchanged, so that Again() searches for the same page.
//
// The pager lays out a chapter with the reading choices that the viewer passed
// to the face setting. It breaks a run's words with the built-in table for the
// run's language, and does not break them at all where there is no table for
// that language (layout/chapter_hyphenators.h). The finder works out which
// table each of a chapter's languages uses when it opens the chapter. A run
// that names no language uses the book's own language, and a book that names
// none uses the application's default language.
//
// The pager returns a page's lines in its own records, and the page found is a
// copy of them (Lines()), so that the pager can lay out the page after it ahead
// (AheadStep()) while the viewer draws and shows the page found. The finder
// returns a page laid out ahead as the requested page if it is that page
// (TakeAhead()). It discards the page when the viewer requests anything else,
// or when anything changes how pages are laid out (Forget()).
//
// The page after a chapter's last page is another chapter's first page. For
// that page the finder does ahead the search that the press would begin
// (NextChapterStep()). The finder has one chapter open at a time, so from then
// on that chapter is open and the chapter of the page shown is not: the finder
// cannot lay out the page before ahead, or count the pages of the chapter
// shown, and a press the other way opens that chapter again.
//
// Once the finder has copied the lines of the page after into the page found
// (CopyAhead()), it keeps that page's ChapterPage beside them, and the pager is
// free. The finder can then lay out ahead, in the pager, the page before the
// one shown (BeforeStep()), from a goal that the viewer passes it: down from a
// place or up to a place, in the chapter that is open. Up then uses that page
// as Down uses the page after, and Down still uses the page after, from the
// copy.
//
// The face setting holds every face that a page requests and releases none.
// When a page begins, whether the finder lays it out ahead or the viewer
// requests it, and more than kKeptFaces faces are held, the finder releases
// them all, and the page then holds only its own faces. A screen that takes the
// page's place has them released likewise (MakeRoomForScreen()).
//
// Nothing here waits. SeekStep() does one step of finding a chapter or opening
// it (it reads one record of the bundle, or does one step of the chapter's
// segment reader), and PageStep() does one step of the pager. Each reports the
// state of the search, and the finder logs a line that states why it could not
// read, open or lay out a chapter.
//
// Start() allocates the memory for the line breaker, the
// paragraph setter, the pager's records and the lines of the page found: about
// 24 KB. Stop() frees it while the viewer imports a chapter.
class PageFinder final {
 public:
  // The most lines a page holds: the pager cuts a page short at this many.
  static constexpr std::size_t kMostLines = 128;
  // When a page begins with more faces than this held, the finder releases them
  // all.
  static constexpr std::size_t kKeptFaces = 8;
  // How many characters the viewer has imported for the page that the reader
  // waits for (StartWanted()): more than a page of the smallest text holds. A
  // page of an X4 holds about 700 in the usual size.
  static constexpr std::uint32_t kStartCharacters = 2000;

  // How a goal enters a chapter.
  enum class Entry : std::uint8_t {
    kStart,  // Its first page.
    kEnd,    // Its last page.
    kDown,   // The page that begins with the line that holds a place.
    kUp,     // The page that ends above a place.
    kAbout,  // The page about a place.
  };

  // The page that the viewer wants: its chapter and how to enter it, and where
  // to look if that chapter has nothing to show: at the chapter after (1), the
  // chapter before (-1), or nowhere (0).
  struct Goal {
    std::size_t chapter = 0;
    Entry entry = Entry::kStart;
    layout::ChapterPlace place;
    int direction = 0;
  };

  // The state of the search.
  enum class Found : std::uint8_t {
    kSeeking,      // The finder is finding or opening a chapter: call SeekStep() again.
    kPaging,       // The pager is laying out the page: call PageStep(), then PagingDone().
    kPage,         // The page is laid out: Chapter(), Page() and Lines() return it.
    kRefused,      // The importer refused the chapter: its note is the page (Record()).
    kCutShort,     // The end of a chapter that was cut short: its note is the page (OpenRecord()).
    kNotImported,  // The chapter has not been imported yet, or not as far as the page (Wanted() names it, and
                   // StartWanted() says how much to import): call Again() once it is.
    kNoChapter,    // There is no further chapter to show in the direction of the search.
    kNotAgain,     // The finder could not lay out the page of a goal with no direction.
    kCardFailed,   // Storage failed to read the bundle: the goal is unchanged, and Again() tries again.
  };

  // What a chapter's record gives a search that reaches the chapter.
  enum class Holds : std::uint8_t {
    kSomething,    // A page to show, or a note: the search stops there.
    kNotImported,  // The chapter has not been imported yet, or only its start: the search stops there too.
    kNothing,      // A document that is not a chapter, or an empty one: the search skips it.
  };
  static Holds HoldsOf(const epub::BundleChapter& record) noexcept;

  // `fonts`, `measure` and `setting` are the faces that the pages are laid out
  // in, as `choices` chose them; the finder reads the page's height from
  // `choices`. `defaultLanguage` is the tag of the application's default
  // language. All of them must outlast the finder.
  PageFinder(core::Clock& clock, core::TraceStream& stream, draw::FontImage& fonts, layout::FaceMeasure& measure,
             layout::FaceSetting& setting, const layout::ReadingChoices& choices,
             std::string_view defaultLanguage) noexcept;
  // Install between jobs. Page memory can be returned for import and
  // a replacement pager must receive the same source.
  void UseParagraphSource(layout::ParagraphSource& source) noexcept {
    source_ = &source;
    if (pager_) {
      pager_->UseParagraphSource(source_);
    }
  }
  ~PageFinder();
  PageFinder(const PageFinder&) = delete;
  PageFinder& operator=(const PageFinder&) = delete;

  // Allocates the finder buffers in the supplied region or on the heap.
  // Each built-in table has a hyphenator, which must outlast the finder.
  // On failure the finder finds nothing.
  bool Start(std::span<layout::Hyphenator> hyphenators, WorkspaceRegion* region = nullptr) noexcept;
  // Frees that memory, closes the open chapter, and forgets the page found and
  // what was laid out ahead. Call neither a search nor Forget() until the next
  // Start().
  void Stop() noexcept;

  // Sets the book whose pages the finder finds: `bundle`, which is open and
  // read through `file`, in `language` as its bundle names it (empty if it
  // names none). All three must stay unchanged until Close(). Call it again once
  // the viewer has imported chapters of the same book: the finder then looks
  // again for the first page of a next chapter that had not been imported, and
  // closes a chapter of which only the start was imported, since all of it may
  // be now.
  void Book(epub::Bundle& bundle, core::BlockFile& file, std::string_view language) noexcept;
  // Leaves the finder with no book: no chapter open, nothing laid out ahead,
  // and no page found.
  void Close() noexcept;
  // Discards what the pager remembers of blocks, and what was laid out ahead
  // with it. Call this when how pages are laid out has changed.
  void Forget() noexcept;
  // Where more than kKeptFaces faces are held, releases them all, for a screen
  // that takes the page's place, such as the menu: its own faces may not fit in
  // the image beside them. That abandons what the pager has under way and what
  // was laid out ahead, and the finder lays out the next page anew.
  void MakeRoomForScreen() noexcept;
  // The paragraph setter, for a paragraph of a screen's own, or null once Stop()
  // has freed it. That abandons the same work, which is in the setter. The finder
  // has it back once the paragraph is finished.
  layout::ParagraphSetter* LendSetter() noexcept;

  // Begins the search for the page of `goal`, or for the page that begins where
  // the book was left, `place`. The finder finds that place in its chapter as
  // it was saved, or by its source if the bundle was made under different text
  // rules.
  //
  // With `id`, the goal's place is where that id is in the goal's chapter,
  // which the finder finds once it has opened the chapter; it copies the id.
  // Where the chapter does not have the id, the place is the one that the goal
  // has. Wanted() then returns the goal with the place found.
  void Go(const Goal& goal, std::string_view id = {}) noexcept;
  // False for a missing id or one past the chapter's text. A footnote
  // must not fall back to the first or last page in either case.
  bool FoundId() const noexcept { return foundId_; }
  void GoWhereLeft(const epub::SavedPlace& place) noexcept;
  // Begins the last search again, from its chapter's record. Call this when the
  // search returned kNotImported and the chapter has since been imported, when
  // the book has been opened again, or to try again after kCardFailed, once the
  // caller has opened the bundle's file again (core/storage.h).
  void Again() noexcept;
  // The drawer could not read the chapter of the page that the finder found or
  // laid out ahead. Ends the search as a read that failed during it does:
  // forgets what is laid out ahead, closes the chapter so that the next search
  // opens it again, keeps the goal, and returns kCardFailed.
  Found DrawingFailed() noexcept { return CardFailed(); }
  // The goal of the search, as it stands now: the finder moves it on as it
  // skips chapters that have nothing to show.
  const Goal& Wanted() const noexcept { return goal_; }
  // How much of the goal's chapter the page needs, while the chapter is not
  // imported: the chapter's start, where the goal is its first page or an id in
  // it, or nothing where the page needs the whole chapter. A book whose body
  // class is not settled yet has more of the chapter imported, so that the
  // chapter's own text can settle it before its first page is laid out.
  WantedStart StartWanted() const noexcept;
  // One step of finding the chapter, while the search returns kSeeking.
  Found SeekStep() noexcept;
  // One step of the pager, while the search returns kPaging. Returns false once
  // the pager has finished; then PagingDone() returns the result.
  bool PageStep() noexcept;
  Found PagingDone() noexcept;

  // The page found: its chapter, where it begins and ends, and its lines. The
  // lines stay unchanged until another page begins, whether the finder lays it
  // out ahead or not.
  std::size_t Chapter() const noexcept { return goal_.chapter; }
  const layout::ChapterPage& Page() const noexcept { return page_; }
  std::span<const layout::ChapterLine> Lines() const noexcept { return {lines_.get(), lineCount_}; }
  // Forgets the page found: Lines() is empty, and the finder discards a page
  // after that it copied into the page found.
  void ForgetPage() noexcept {
    lineCount_ = 0;
    if (ahead_ == Ahead::kCopied || ahead_ == Ahead::kFinding) {
      DropAhead();
    }
  }
  // The segment reader of the open chapter, from which the viewer draws a page.
  epub::SegmentReader& Reader() noexcept { return reader_; }
  // The record of the chapter that the finder looked for last, the record of
  // the open chapter, and the place after the open chapter's last line.
  const epub::BundleChapter& Record() const noexcept { return record_; }
  const epub::BundleChapter& OpenRecord() const noexcept { return openRecord_; }
  layout::ChapterPlace End() const noexcept { return pager_->End(); }
  // Whether `chapter` is the open chapter, so that OpenRecord() and End() are
  // its. The chapter of the page shown is, until the finder looks for the first
  // page of the next one ahead. Never true between Stop() and the next Start(),
  // when the finder has no pager.
  bool HasOpen(std::size_t chapter) const noexcept { return chapterOpen_ && openChapter_ == chapter && pager_; }
  // Whether it is the open chapter, and only its start is imported.
  bool HasStart(std::size_t chapter) const noexcept { return HasOpen(chapter) && OpenIsStart(); }

  // The identity of this chapter's pagination, if all of it is open and the
  // reader knows the layout of the fonts and the tables in use. Reads no files.
  std::optional<PaginationKey> CountKey(std::size_t chapter) const noexcept;

  // Whether the finder can lay out ahead now the page after the one shown, in
  // `chapter` and beginning at `from`: the chapter is open and nothing else is
  // laid out ahead. And whether the finder is laying it out.
  bool CanSetAhead(std::size_t chapter) const noexcept;
  bool SettingAhead() const noexcept { return ahead_ == Ahead::kSetting; }
  // Lays it out ahead for one turn, until `until`. Where the chapter ends at
  // `from`, this only finds that out: NextChapterStep() looks for the page.
  void AheadStep(std::size_t chapter, layout::ChapterPlace from, std::uint64_t until) noexcept;
  // Whether the page after the one shown, the last page of `chapter`, is in the
  // next chapter, and the finder can look for it now or is looking for it.
  bool CanFindNext(std::size_t chapter) const noexcept {
    return aheadChapter_ == chapter && (ahead_ == Ahead::kFinding || (ahead_ == Ahead::kInNext && HasOpen(chapter)));
  }
  // Finds and lays out that page for one turn, until `until`: the first page of
  // the next chapter that has something to show, whose lines are then in the
  // page found (Lines()), as CopyAhead() leaves them. Where the page after is a
  // note, or there is no further chapter, the finder does nothing more ahead,
  // and searches again once the viewer requests it. It does the same where the
  // next chapter has not been imported yet, until the viewer has imported
  // chapters (Book()).
  void NextChapterStep(std::uint64_t until) noexcept;
  // Whether the page after or the page before that the finder laid out ahead is
  // the page of `goal`. TakeAhead() uses it as that page, and returns kPaging
  // while the pager is still laying it out, or the result of PagingDone() once
  // it has finished.
  bool CanTakeAhead(const Goal& goal) const noexcept;
  // Whether the page after the one shown, in `chapter` from `from`, has been
  // laid out ahead and has lines. CopyAhead() copies those lines into the page
  // found (Lines()), so that the viewer can draw the page before it requests
  // it. The page stays laid out ahead, and the finder uses it or discards it
  // as before. AheadChapter() is the chapter that the page is in.
  bool AheadSet(std::size_t chapter, layout::ChapterPlace from) const noexcept;
  void CopyAhead() noexcept;
  std::size_t AheadChapter() const noexcept { return aheadPageChapter_; }
  // The page after laid out ahead: where it begins and ends. Call it only
  // while AheadSet() is true.
  const layout::ChapterPage& AheadPage() const noexcept {
    return ahead_ == Ahead::kCopied ? aheadPage_ : pager_->Page();
  }
  Found TakeAhead(const Goal& goal) noexcept;
  // Whether the viewer has drawn the page after ahead, in full or in part. The
  // panel draws that page from the faces held, so meanwhile the finder begins
  // no page ahead that would first release them. It lays that page out once
  // the viewer requests it.
  void DrawnAhead(bool drawn) noexcept { drawnAhead_ = drawn; }
  // Whether the finder laid out the page found ahead, in part or in full, and
  // how long that took before the viewer requested it. Both hold until
  // ForgetCameAhead().
  bool CameAhead() const noexcept { return cameAhead_; }
  std::uint64_t CameAheadUs() const noexcept { return cameAheadUs_; }
  void ForgetCameAhead() noexcept { cameAhead_ = false; }

  // Whether the finder can lay out ahead now the page before the one shown, of
  // `goal`: the goal is down from a place or up to a place in the open chapter,
  // and the pager is free, because the finder has copied the page after
  // (CopyAhead()) or will not lay it out. Also true while the finder is laying
  // it out.
  bool CanSetBefore(const Goal& goal) const noexcept;
  // Lays it out ahead for one turn, until `until`.
  void BeforeStep(const Goal& goal, std::uint64_t until) noexcept;

  // Whether the finder can lay out a page of `chapter` for the viewer to count
  // (reader/page_count.h): the chapter is open, and the pager is free, because
  // the finder has copied the page after out or will not lay it out. Counting
  // discards a page before that the finder laid out ahead, so the viewer
  // counts first and lays out the page before afterward.
  bool CanCount(std::size_t chapter) const noexcept;
  // What a turn of counting did.
  enum class Counted : std::uint8_t {
    kMore,    // The pager is laying out the page: call CountStep() again.
    kPage,    // The page is laid out: CountedPage() returns it.
    kFailed,  // The pager could not lay out the page.
  };
  // Lays out, for one turn until `until`, the page of the open chapter that
  // begins at `from`, as the finder lays out the page that Down shows. Unlike
  // a page that the finder finds, it releases no face, because the panel may
  // still draw the page after from the faces held. A search, a page laid out
  // ahead and Forget() each abandon the page partway, and the next call
  // begins it again.
  Counted CountStep(layout::ChapterPlace from, std::uint64_t until) noexcept;
  // For another document of the same section. Only while CanCount():
  // the other pager borrows the setter and scratch arrays until the page
  // finishes or the caller drops the pager before resuming normal work.
  layout::ChapterHyphenators TablesFor(const epub::SegmentReader& reader) const noexcept;
  std::optional<PaginationKey> CountKey(std::size_t chapter, const epub::BundleChapter& record,
                                        const layout::ChapterHyphenators& tables) const noexcept;
  Counted OtherStep(epub::SegmentReader& reader, const layout::ChapterHyphenators& tables,
                    std::optional<layout::ChapterPager>& pager, layout::ChapterPlace from, bool begin,
                    std::uint64_t until) noexcept;

  // The page counted, once CountStep() returns kPage, until the pager begins
  // other work.
  const layout::ChapterPage& CountedPage() const noexcept { return pager_->Page(); }

 private:
  // How far the search for a chapter has progressed.
  enum class Seek : std::uint8_t {
    kRecord,  // The finder reads its record next.
    kOpen,    // The finder is opening its segment.
    kLeft,    // The finder is finding where the book was left in it, by its source.
    kId,      // The finder is finding the id in it.
    kBegin,   // The finder begins the pager next.
  };

  // How far the finder has laid out the page after the one shown ahead.
  enum class Ahead : std::uint8_t {
    kNone,     // Not begun.
    kSetting,  // The pager is laying it out.
    kSet,      // The pager has it, or has found that there is no page there.
    kCopied,   // Its lines are in the page found, and its page in aheadPage_: the pager is free.
    kInNext,   // It is in the next chapter, where the finder has not looked for it yet.
    kFinding,  // The finder is looking for it there, as a search of its own (goal_).
    kWaiting,  // The next chapter has not been imported yet.
    kDone,     // It is a note, there is none, or it could not be laid out: the finder does not try again.
  };
  // How far the finder has laid out the page before the one shown ahead.
  enum class Before : std::uint8_t {
    kNone,     // Not begun.
    kSetting,  // The pager is laying it out.
    kSet,      // The pager has it.
    kDone,     // It could not be laid out: the finder does not try again.
  };
  static bool SameGoal(const Goal& a, const Goal& b) noexcept;
  // Whether the pager has nothing to keep of the page after.
  bool PagerFree() const noexcept {
    return ahead_ == Ahead::kCopied || ahead_ == Ahead::kInNext || ahead_ == Ahead::kWaiting || ahead_ == Ahead::kDone;
  }

  // What the finder finds in a chapter once it is open, for the goal's place.
  enum class InChapter : std::uint8_t {
    kNothing,  // The goal has its place.
    kLeft,     // Where the book was left (left_).
    kId,       // The id (id_).
  };

  // Whether only the start of the open chapter is imported.
  bool OpenIsStart() const noexcept { return openRecord_.state == epub::ChapterState::kStarted; }
  // The start of the chapter does not have the goal's page: the search goes on
  // in the whole chapter, with its goal unchanged, or ends with kNotImported
  // where the viewer has still to import that.
  Found NeedsWhole() noexcept;
  // Finds where in the open chapter the book was left, or where the id is.
  void FindLeft() noexcept;
  void FindId() noexcept;
  // The chapter does not have the id, or the finder could not look for it, for
  // the reason `why`: the goal keeps its place.
  void NoId(std::string_view why) noexcept;
  // The chapter has nothing to show: moves on to the next chapter, or reports
  // that there is none.
  Found Advance() noexcept;
  // Storage failed to read the bundle: ends the search with its goal
  // unchanged, and closes the open chapter so that the next search opens it
  // again.
  Found CardFailed() noexcept;
  Found BeginPaging() noexcept;
  // The finder found a note: it has no lines, and nothing is laid out ahead.
  Found NoteFound(Found note) noexcept;
  void DropAhead() noexcept {
    ahead_ = Ahead::kNone;
    before_ = Before::kNone;
    counting_ = false;
  }
  // Abandons whatever the pager has under way, the page after laid out ahead or
  // a page that the finder is looking for, so that the pager can begin another.
  // A page laid out ahead stops partway when the viewer requests anything but
  // the page after it. A page that the finder is looking for stops partway when
  // the viewer requests something else while the pager lays it out.
  void GiveUpWork() noexcept;
  Counted LayOutCount(layout::ChapterPager& pager, layout::ChapterPlace from, bool begin, std::uint64_t until) noexcept;
  // When a page begins with more faces held than kKeptFaces, releases them all.
  void KeepFewFaces() noexcept;
  // The same for a page that the finder lays out ahead. Returns false, and
  // releases nothing, where the viewer has drawn a page from those faces.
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
  bool chapterOpen_ = false;        // The segment reader has a chapter open,
  std::size_t openChapter_ = 0;     // which is this one,
  epub::BundleChapter openRecord_;  // whose record is this.

  // The page that the finder is looking for; what it has still to find in the
  // chapter for the goal's place; and the place where the book was left, and
  // the id.
  Goal goal_;
  InChapter toFind_ = InChapter::kNothing;
  epub::SavedPlace left_;
  std::string id_;
  bool foundId_ = false;
  // The start of the goal's chapter does not have the page.
  bool needsWhole_ = false;
  Seek seek_ = Seek::kRecord;
  epub::BundleChapter record_;

  // How far the finder has laid out ahead the page after the one shown, and the
  // page before it.
  Ahead ahead_ = Ahead::kNone;
  Before before_ = Before::kNone;
  // The page after: the chapter of the page shown and where that page ends,
  // the chapter that the page after is in, whether the pager is laying it out
  // in the next chapter (kFinding), and how long laying it out has taken.
  std::size_t aheadChapter_ = 0;
  layout::ChapterPlace aheadFrom_;
  std::size_t aheadPageChapter_ = 0;
  bool findingPages_ = false;
  std::uint64_t aheadUs_ = 0;
  // The page before: its goal, and how long laying it out has taken.
  Goal beforeGoal_;
  std::uint64_t beforeUs_ = 0;
  // The viewer has drawn the page after from the faces held.
  bool drawnAhead_ = false;
  // The pager is laying out a page to count, which begins here.
  bool counting_ = false;
  layout::ChapterPlace countFrom_;
  // The finder laid out the page found ahead, which took this long.
  bool cameAhead_ = false;
  std::uint64_t cameAheadUs_ = 0;

  // The paragraph setter, the pager and the memory they work in, and the lines
  // of the page found, copied from the pager's.
  WorkspacePtr<layout::LineBreaker::Node[]> nodes_;
  WorkspacePtr<layout::ParagraphSetter::Record[]> records_;
  WorkspacePtr<layout::ParagraphSetter> setter_;
  WorkspacePtr<layout::PageFromBottom::Entry[]> entries_;
  WorkspacePtr<layout::ChapterLine[]> pagerLines_;
  WorkspacePtr<layout::ChapterLine[]> lines_;
  std::size_t lineCount_ = 0;
  layout::ParagraphSource* source_ = nullptr;
  WorkspacePtr<layout::ChapterPager> pager_;
  // The page found; and the page after, once its lines are copied into the
  // page found.
  layout::ChapterPage page_;
  layout::ChapterPage aheadPage_;
};

}  // namespace bn::reader
