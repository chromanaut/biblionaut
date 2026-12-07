#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/clock.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/place_file.h"
#include "epub/segment.h"
#include "layout/chapter_pager.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/hyphenator.h"
#include "layout/line_breaker.h"
#include "layout/page_chooser.h"
#include "layout/paragraph_setter.h"

namespace bn::reader {

// Finds the page of a book the book viewer (reader/book_viewer.h) is asked
// for, and sets it: the chapter it is in looked for in the open bundle and
// opened, and the page chosen by the chapter pager (layout/chapter_pager.h):
// filled down from a place, filled up to one, or the page about one.
//
// A chapter is a document of the book's spine that was imported and has
// something in it; the others are passed over, in whichever direction is
// being gone, but for a document that is not imported yet, where looking
// stops and says so, for it to be imported and looked for again. The page after a chapter's last is the first of the
// chapter after, and the page before its first is the last of the chapter before. Where the import could not take all
// of a chapter, as its bundle's record says (epub/chapter_import.h), the viewer shows a note: a chapter refused is
// found as its note, whichever way it is come into, and a chapter cut short has its note as the page after its last,
// found when the chapter is come into at its end, or asked for down from its last line or about its end. A note has no
// lines, and nothing is set ahead from it. A chapter is set as the setting has been asked to set it, a run's words
// broken by the built-in table of its language, and not at all where no
// table is of it (layout/chapter_hyphenators.h): which table each of a
// chapter's languages has is worked out when the chapter is opened, the
// book's own language standing for a run that names none, and the reader's
// default language for a book that names none either.
//
// The pager gives a page's lines in records of its own, and the page found
// is a copy of them (Lines()), so that the pager can set the page after it,
// ahead (AheadStep()), while it is drawn and shown. Setting ahead is from the
// end of the page shown, and in that page's chapter only: the first page of
// the chapter after is not set ahead. A page set ahead is taken as the page
// asked for if it is that page (TakeAhead()), and given up when anything
// else is looked for or anything changes how pages are set (Forget()).
//
// Once the lines of the page after are copied into the page found
// (CopyAhead()), the finder keeps that page's ChapterPage beside them, and
// the pager is free. The finder can then set the page before the one shown
// ahead in the pager (BeforeStep()), from a goal the viewer gives it: down
// from a place or up to one, in the chapter open. Up then takes that page
// as Down takes the page after, and Down still takes the page after, from
// the copy.
//
// The setting holds each face a page asks for and gives none up: when a
// page is begun, set ahead or asked for, with more than kKeptFaces held, all
// are given up, and the page holds its own again.
//
// Nothing here waits. SeekStep() does one step of looking for a chapter or
// opening it (a record of the bundle read, or a step of the chapter's
// reader), and PageStep() one step of the pager; each says what looking has
// come to, and a line of log text says why a chapter could not be read,
// opened or set.
//
// The memory for the breaker, the setter, the pager's records and the lines
// of the page found is taken from the heap at Start(): about 24 KB, given
// back at Stop() while the viewer imports a chapter.
class PageFinder final {
 public:
  // The most lines of a page: one of more is cut short there.
  static constexpr std::size_t kMostLines = 128;
  // When a page is begun with more faces than this held, all are given up.
  static constexpr std::size_t kKeptFaces = 8;

  // How a chapter is come into.
  enum class Entry : std::uint8_t {
    kStart,  // Its first page.
    kEnd,    // Its last.
    kDown,   // The page that begins with the line holding a place.
    kUp,     // The page that ends above a place.
    kAbout,  // The page about a place.
  };

  // The page that is wanted: of which chapter, come into how; and where to
  // look if that chapter has nothing to show: at the chapter after (1), the
  // one before (-1), or nowhere (0).
  struct Goal {
    std::size_t chapter = 0;
    Entry entry = Entry::kStart;
    layout::ChapterPlace place;
    int direction = 0;
  };

  // What looking has come to.
  enum class Found : std::uint8_t {
    kSeeking,      // A chapter is being looked for, or opened: SeekStep() goes on.
    kPaging,       // The pager is setting the page: PageStep(), then PagingDone().
    kPage,         // The page is set: Chapter(), Page() and Lines() say which.
    kRefused,      // The chapter is one the import refused: its note is the page (Record()).
    kCutShort,     // The end of a chapter cut short: its note is the page (OpenRecord()).
    kNotImported,  // The chapter looked for is not imported yet (Wanted() says which): Again() once it is.
    kNoChapter,    // There is no chapter to show further the way it was going.
    kNotAgain,     // The page of a goal that goes nowhere could not be set.
  };

  // `fonts`, `measure` and `setting` are the faces the pages are set in, as
  // `choices` chose them, of which the finder reads the page's height; and
  // `defaultLanguage` is the tag of the reader's default language. All have
  // to outlast the finder.
  PageFinder(core::Clock& clock, core::TraceStream& stream, draw::FontImage& fonts, layout::FaceMeasure& measure,
             layout::FaceSetting& setting, const layout::ReadingChoices& choices,
             std::string_view defaultLanguage) noexcept;
  ~PageFinder();
  PageFinder(const PageFinder&) = delete;
  PageFinder& operator=(const PageFinder&) = delete;

  // Takes its memory from the heap; `hyphenators` are one for each built-in
  // table, and have to outlast the finder. False if there is not the memory,
  // and then nothing is to be found.
  bool Start(std::span<layout::Hyphenator> hyphenators) noexcept;
  // Gives that memory back, the chapter open closed, the page found and
  // what was set ahead forgotten: nothing is to be found, nor Forget()
  // asked, until Start() again.
  void Stop() noexcept;

  // The book whose pages are found: `bundle`, open, read through `file`, in
  // `language` as its bundle names it (empty if none). All three have to stay
  // as they are until Close().
  void Book(epub::Bundle& bundle, core::BlockFile& file, std::string_view language) noexcept;
  // No book: no chapter open, nothing set ahead, and no page found.
  void Close() noexcept;
  // What the pager remembered of blocks is forgotten, and what was set ahead
  // with it: for when how pages are set has changed.
  void Forget() noexcept;

  // Begins looking for the page of `goal`; or for the page that begins where
  // the book was left, `place`, found again in its chapter as it was saved,
  // by its source if the bundle was made under other text rules.
  void Go(const Goal& goal) noexcept;
  void GoWhereLeft(const epub::SavedPlace& place) noexcept;
  // Looks for the page that was being looked for again, from its chapter's
  // record: for when looking said kNotImported, and the chapter has been
  // imported since, or for when the book has been opened again.
  void Again() noexcept;
  // The goal looked for, as it stands now: it is moved on as chapters with
  // nothing to show are passed over.
  const Goal& Wanted() const noexcept { return goal_; }
  // One step of looking for the chapter, while it says kSeeking.
  Found SeekStep() noexcept;
  // One step of the pager, while looking says kPaging. False once the pager
  // is done; then PagingDone() says what it came to.
  bool PageStep() noexcept;
  Found PagingDone() noexcept;

  // Of the page found: its chapter, where it begins and ends, and its lines,
  // which stay as they are until another page is begun, set ahead or not.
  std::size_t Chapter() const noexcept { return goal_.chapter; }
  const layout::ChapterPage& Page() const noexcept { return page_; }
  std::span<const layout::ChapterLine> Lines() const noexcept { return {lines_.get(), lineCount_}; }
  // The page found is forgotten: Lines() is empty, and a page after copied
  // into it is given up.
  void ForgetPage() noexcept {
    lineCount_ = 0;
    if (ahead_ == Ahead::kCopied) {
      DropAhead();
    }
  }
  // The reader of the open chapter, from which a page is drawn.
  epub::SegmentReader& Reader() noexcept { return reader_; }
  // The record of the chapter last looked for, and of the chapter open; and
  // the place after the open chapter's last line.
  const epub::BundleChapter& Record() const noexcept { return record_; }
  const epub::BundleChapter& OpenRecord() const noexcept { return openRecord_; }
  layout::ChapterPlace End() const noexcept { return pager_->End(); }

  // Whether the page after the one shown, of `chapter` and beginning at
  // `from`, can be set ahead now, the chapter being open and nothing else
  // set ahead; and whether it is being set.
  bool CanSetAhead(std::size_t chapter) const noexcept;
  bool SettingAhead() const noexcept { return ahead_ == Ahead::kSetting; }
  // A turn of setting it ahead, until `until`.
  void AheadStep(std::size_t chapter, layout::ChapterPlace from, std::uint64_t until) noexcept;
  // Whether the page after or the page before that was set ahead is the
  // page of `goal`; and taking it as that page: kPaging while the pager is
  // still setting it, and what PagingDone() comes to once it has.
  bool CanTakeAhead(const Goal& goal) const noexcept;
  // Whether the page after the one shown, of `chapter` from `from`, has been
  // set ahead and has lines; and those lines copied into the page found
  // (Lines()), for it to be drawn before it is asked for. It stays set
  // ahead, to be taken or given up as before.
  bool AheadSet(std::size_t chapter, layout::ChapterPlace from) const noexcept;
  void CopyAhead() noexcept;
  Found TakeAhead(const Goal& goal) noexcept;
  // Whether the page found came set ahead, in part or wholly, and how long
  // that took before it was asked for; until ForgetCameAhead().
  bool CameAhead() const noexcept { return cameAhead_; }
  std::uint64_t CameAheadUs() const noexcept { return cameAheadUs_; }
  void ForgetCameAhead() noexcept { cameAhead_ = false; }

  // Whether the page before the one shown, of `goal`, can be set ahead now:
  // the goal is down from a place or up to one in the chapter open, and the
  // pager is free, the page after copied (CopyAhead()) or not to be set.
  // True too while it is being set.
  bool CanSetBefore(const Goal& goal) const noexcept;
  // A turn of setting it ahead, until `until`.
  void BeforeStep(const Goal& goal, std::uint64_t until) noexcept;

 private:
  // How far looking for a chapter has got.
  enum class Seek : std::uint8_t {
    kRecord,  // Its record is to be read.
    kOpen,    // Its segment is being opened.
    kLeft,    // The place the book was left at is being found in it, by its source.
    kBegin,   // The pager is to be begun.
  };

  // How far the page after the one shown has been set ahead.
  enum class Ahead : std::uint8_t {
    kNone,     // Not begun.
    kSetting,  // The pager is setting it.
    kSet,      // The pager has it, or has found that there is none there.
    kCopied,   // Its lines are in the page found, and its page in aheadPage_: the pager is free.
    kDone,     // It is the next chapter's, or could not be set: not tried again.
  };
  // How far the page before the one shown has been set ahead.
  enum class Before : std::uint8_t {
    kNone,     // Not begun.
    kSetting,  // The pager is setting it.
    kSet,      // The pager has it.
    kDone,     // It could not be set: not tried again.
  };
  static bool SameGoal(const Goal& a, const Goal& b) noexcept;

  // The chapter the book was left in is open: where in it.
  void FindLeft() noexcept;
  // The chapter looked at has nothing to show: on to the next, or none.
  Found Advance() noexcept;
  Found BeginPaging() noexcept;
  // A note is found: it has no lines, and nothing is set ahead.
  Found NoteFound(Found note) noexcept;
  void DropAhead() noexcept {
    ahead_ = Ahead::kNone;
    before_ = Before::kNone;
  }
  // Whatever the pager has under way, the page after set ahead or a page
  // looked for, is given up, so that it can begin another: a page set ahead
  // stops part of the way when anything but the page after it is asked for,
  // and a page looked for when something else is asked for while it is set.
  void GiveUpWork() noexcept;
  // When a page is begun with more faces held than kKeptFaces, all are
  // given up.
  void KeepFewFaces() noexcept;

  core::Clock& clock_;
  core::TraceStream& stream_;
  draw::FontImage& fonts_;
  layout::FaceMeasure& measure_;
  layout::FaceSetting& setting_;
  const layout::ReadingChoices& choices_;
  std::string_view defaultLanguage_;
  std::span<layout::Hyphenator> hyphenators_;

  // The book, and the chapter open.
  epub::Bundle* bundle_ = nullptr;
  core::BlockFile* file_ = nullptr;
  std::string_view bookLanguage_;
  std::size_t chapters_ = 0;
  alignas(4) std::array<std::uint8_t, epub::kBundlePageBytes> readerPage_{};
  epub::SegmentReader reader_{readerPage_};
  bool chapterOpen_ = false;        // The reader has a chapter open,
  std::size_t openChapter_ = 0;     // which is this one,
  epub::BundleChapter openRecord_;  // whose record is this.

  // The page being looked for; whether it is where the book was left, and
  // that place.
  Goal goal_;
  bool findLeft_ = false;
  epub::SavedPlace left_;
  Seek seek_ = Seek::kRecord;
  epub::BundleChapter record_;

  // How far the page after the one shown, and the page before it, have
  // been set ahead.
  Ahead ahead_ = Ahead::kNone;
  Before before_ = Before::kNone;
  // The page after: of which chapter, from where, and how long setting it
  // has taken.
  std::size_t aheadChapter_ = 0;
  layout::ChapterPlace aheadFrom_;
  std::uint64_t aheadUs_ = 0;
  // The page before: its goal, and how long setting it has taken.
  Goal beforeGoal_;
  std::uint64_t beforeUs_ = 0;
  // The page found came set ahead, which took this long.
  bool cameAhead_ = false;
  std::uint64_t cameAheadUs_ = 0;

  // The setter, the pager and what they work in, and the lines of the page
  // found, copied from the pager's.
  std::unique_ptr<layout::LineBreaker::Node[]> nodes_;
  std::unique_ptr<layout::ParagraphSetter::Record[]> records_;
  std::unique_ptr<layout::ParagraphSetter> setter_;
  std::unique_ptr<layout::PageFromBottom::Entry[]> entries_;
  std::unique_ptr<layout::ChapterLine[]> pagerLines_;
  std::unique_ptr<layout::ChapterLine[]> lines_;
  std::size_t lineCount_ = 0;
  std::unique_ptr<layout::ChapterPager> pager_;
  // The page found; and the page after, once its lines are copied into the
  // page found.
  layout::ChapterPage page_;
  layout::ChapterPage aheadPage_;
};

}  // namespace bn::reader
