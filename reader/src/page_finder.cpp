#include "reader/page_finder.h"

#include <algorithm>
#include <expected>
#include <string_view>

#include "core/log_line.h"
#include "core/work_slice.h"
#include "layout/chapter_hyphenators.h"

namespace bn::reader {

namespace {

using epub::ChapterState;
using epub::SegmentStatus;
using layout::ChapterLine;
using layout::ChapterPlace;
using layout::PagerStatus;

}  // namespace

PageFinder::PageFinder(core::Clock& clock, core::TraceStream& stream, draw::FontImage& fonts,
                       layout::FaceMeasure& measure, layout::FaceSetting& setting,
                       const layout::ReadingChoices& choices, std::string_view defaultLanguage) noexcept
    : clock_(clock),
      stream_(stream),
      fonts_(fonts),
      measure_(measure),
      setting_(setting),
      choices_(choices),
      defaultLanguage_(defaultLanguage) {}

PageFinder::~PageFinder() = default;

bool PageFinder::Start(std::span<layout::Hyphenator> hyphenators, WorkspaceRegion* region) noexcept {
  hyphenators_ = hyphenators;
  nodes_ = ArrayIn<layout::LineBreaker::Node>(region, layout::LineBreaker::kUsualNodes);
  records_ = ArrayIn<layout::ParagraphSetter::Record>(region, layout::ParagraphSetter::kUsualRecords);
  entries_ = ArrayIn<layout::PageFromBottom::Entry>(region, layout::PageFromBottom::kUsualEntries);
  pagerLines_ = ArrayIn<ChapterLine>(region, kMostLines);
  lines_ = ArrayIn<ChapterLine>(region, kMostLines);
  if (nodes_ && records_ && entries_ && pagerLines_ && lines_) {
    setter_ = MakeIn<layout::ParagraphSetter>(region, std::span{nodes_.get(), layout::LineBreaker::kUsualNodes},
                                              std::span{records_.get(), layout::ParagraphSetter::kUsualRecords});
  }
  if (setter_) {
    pager_ = MakeIn<layout::ChapterPager>(region, reader_, *setter_, measure_, setting_,
                                          std::span{entries_.get(), layout::PageFromBottom::kUsualEntries},
                                          std::span{pagerLines_.get(), kMostLines});
  }
  if (pager_) {
    pager_->UseParagraphSource(source_);
  }
  return pager_ != nullptr;
}

void PageFinder::Stop() noexcept {
  Close();
  // The pager first, because it works in the memory of all the rest.
  pager_.reset();
  setter_.reset();
  lines_.reset();
  pagerLines_.reset();
  entries_.reset();
  records_.reset();
  nodes_.reset();
}

void PageFinder::Book(epub::Bundle& bundle, core::BlockFile& file, std::string_view language) noexcept {
  bundle_ = &bundle;
  file_ = &file;
  bookLanguage_ = language;
  chapters_ = bundle.Book().documents;
  if (chapterOpen_ && OpenIsStart()) {
    GiveUpWork();
    reader_.Close();
    chapterOpen_ = false;
  }
  if (ahead_ == Ahead::kWaiting) {
    ahead_ = Ahead::kInNext;
  }
}

std::optional<PaginationKey> PageFinder::CountKey(std::size_t chapter) const noexcept {
  if (!HasOpen(chapter) || OpenIsStart()) {
    return std::nullopt;
  }
  return CountKey(chapter, openRecord_, setting_.Hyphenators());
}

layout::ChapterHyphenators PageFinder::TablesFor(const epub::SegmentReader& reader) const noexcept {
  return {hyphenators_, defaultLanguage_, bookLanguage_, reader};
}

std::optional<PaginationKey> PageFinder::CountKey(std::size_t chapter, const epub::BundleChapter& record,
                                                  const layout::ChapterHyphenators& tables) const noexcept {
  const auto fonts = setting_.LayoutChecksum();
  if (!fonts || setting_.Size() == 0) {
    return std::nullopt;
  }
  return MakePaginationKey(*fonts, setting_.Choices(), tables, bundle_->Book(), chapter, record);
}

void PageFinder::Close() noexcept {
  // The pager reads through the segment reader, so abandon its work first.
  GiveUpWork();
  reader_.Close();
  chapterOpen_ = false;
  chapters_ = 0;
  lineCount_ = 0;
}

void PageFinder::Forget() noexcept {
  GiveUpWork();
  if (pager_) {
    pager_->Forget();
  }
}

void PageFinder::MakeRoomForScreen() noexcept {
  if (fonts_.Held() > kKeptFaces) {
    // The pager's work was measured in the faces that this releases.
    GiveUpWork();
    KeepFewFaces();
  }
}

layout::ParagraphSetter* PageFinder::LendSetter() noexcept {
  GiveUpWork();
  return setter_.get();
}

void PageFinder::GiveUpWork() noexcept {
  if (pager_) {
    pager_->GiveUp();
  }
  DropAhead();
}

// ---- Finding a page ----

void PageFinder::Go(const Goal& goal, std::string_view id) noexcept {
  // The search assigns the pager other work, and the segment reader, which may
  // be looking for a place or an id for the search before.
  GiveUpWork();
  reader_.GiveUp();
  goal_ = goal;
  id_ = id;
  foundId_ = false;
  toFind_ = id.empty() ? InChapter::kNothing : InChapter::kId;
  needsWhole_ = false;
  seek_ = Seek::kRecord;
}

void PageFinder::GoWhereLeft(const epub::SavedPlace& place) noexcept {
  // Down from the place: the page that was shown when the place was saved began
  // there.
  Go({.chapter = place.chapter, .entry = Entry::kDown, .place = {}, .direction = 1});
  toFind_ = InChapter::kLeft;
  left_ = place;
}

void PageFinder::Again() noexcept {
  // The goal, and where the book was left or the id if the search has still to
  // find that, stay unchanged.
  GiveUpWork();
  reader_.GiveUp();
  seek_ = Seek::kRecord;
}

WantedStart PageFinder::StartWanted() const noexcept {
  const bool atPlace = toFind_ == InChapter::kId || (toFind_ == InChapter::kNothing && goal_.place == ChapterPlace{});
  if (needsWhole_ || !atPlace || goal_.entry == Entry::kEnd || goal_.entry == Entry::kUp) {
    return {};
  }
  const bool settled = layout::BodyClassOf(bundle_->Totals()) != layout::BodyClass::kUndetermined;
  return {.characters = kStartCharacters + (settled ? 0U : std::uint32_t{layout::kBodyClassCharacters}),
          .id = toFind_ == InChapter::kId ? id_ : std::string()};
}

PageFinder::Found PageFinder::NeedsWhole() noexcept {
  needsWhole_ = true;
  chapterOpen_ = false;
  cameAhead_ = false;
  lineCount_ = 0;
  DropAhead();
  // The viewer may have imported the whole chapter since the finder opened its
  // start, so the finder reads the chapter's record again.
  seek_ = Seek::kRecord;
  return Found::kSeeking;
}

PageFinder::Holds PageFinder::HoldsOf(const epub::BundleChapter& record) noexcept {
  switch (record.state) {
    case ChapterState::kRefused:
      // Its note.
      return Holds::kSomething;
    case ChapterState::kNotImported:
    case ChapterState::kStarted:
      return Holds::kNotImported;
    case ChapterState::kWhole:
    case ChapterState::kCutShort:
      // Unless it is empty.
      return record.segmentBytes == 0 || record.blocks == 0 ? Holds::kNothing : Holds::kSomething;
    case ChapterState::kNotDocument:
      break;
  }
  // A document that is not a chapter.
  return Holds::kNothing;
}

PageFinder::Found PageFinder::SeekStep() noexcept {
  switch (seek_) {
    case Seek::kRecord: {
      // The chapter before the first is past every chapter, because the count
      // is unsigned and wraps around below zero.
      if (goal_.chapter >= chapters_) {
        return Found::kNoChapter;
      }
      if (chapterOpen_ && openChapter_ == goal_.chapter) {
        seek_ = Seek::kBegin;
        return Found::kSeeking;
      }
      const std::expected<epub::BundleChapter, epub::BundleStatus> record = bundle_->ReadChapter(goal_.chapter);
      if (!record) {
        const epub::BundleStatus status = record.error();
        core::LogLine line;
        line.Text("book: the finder could not read the record of chapter ")
            .Number(goal_.chapter + 1)
            .Text(" (")
            .Text(epub::BundleStatusName(status))
            .Text(")");
        stream_.SendText(line.View());
        return status == epub::BundleStatus::kStoreFailed ? CardFailed() : Advance();
      }
      record_ = *record;
      switch (HoldsOf(record_)) {
        case Holds::kSomething:
          break;
        case Holds::kNotImported:
          if (record_.state == ChapterState::kStarted && !needsWhole_) {
            break;  // The page may be in the chapter's start.
          }
          // The viewer imports the chapter, and searches for it again.
          return Found::kNotImported;
        case Holds::kNothing:
          return Advance();
      }
      // A refused chapter is its note, whichever way the goal enters it.
      if (record_.state == ChapterState::kRefused) {
        return NoteFound(Found::kRefused);
      }
      chapterOpen_ = false;
      if (const SegmentStatus status = reader_.BeginOpen(*file_, record_); status != SegmentStatus::kOk) {
        core::LogLine line;
        line.Text("book: the finder could not open chapter ")
            .Number(goal_.chapter + 1)
            .Text(" (")
            .Text(epub::SegmentStatusName(status))
            .Text(")");
        stream_.SendText(line.View());
        return status == SegmentStatus::kStoreFailed ? CardFailed() : Advance();
      }
      seek_ = Seek::kOpen;
      return Found::kSeeking;
    }

    case Seek::kOpen:
      if (reader_.Step()) {
        return Found::kSeeking;
      }
      if (reader_.Status() != SegmentStatus::kOk || reader_.Blocks() == 0) {
        core::LogLine line;
        line.Text("book: the finder could not open chapter ")
            .Number(goal_.chapter + 1)
            .Text(" (")
            .Text(epub::SegmentStatusName(reader_.Status()))
            .Text(")");
        stream_.SendText(line.View());
        return reader_.Status() == SegmentStatus::kStoreFailed ? CardFailed() : Advance();
      }
      chapterOpen_ = true;
      openChapter_ = goal_.chapter;
      openRecord_ = record_;
      setting_.HyphenateIn(TablesFor(reader_));
      Forget();
      seek_ = Seek::kBegin;
      return Found::kSeeking;

    case Seek::kLeft:
      if (reader_.Step()) {
        return Found::kSeeking;
      }
      if (reader_.Status() == SegmentStatus::kOk) {
        const epub::PlaceInChapter place = epub::PlaceFromSource(left_, reader_.Place(), reader_.Blocks());
        goal_.place = ChapterPlace{.block = place.block, .into = place.into};
      } else if (reader_.Status() == SegmentStatus::kStoreFailed) {
        // The place is still to be found: the next attempt looks for it again.
        toFind_ = InChapter::kLeft;
        return CardFailed();
      } else {
        goal_.place = {};
      }
      seek_ = Seek::kBegin;
      return Found::kSeeking;

    case Seek::kId:
      if (reader_.Step()) {
        return Found::kSeeking;
      }
      seek_ = Seek::kBegin;
      if (reader_.Status() == SegmentStatus::kStoreFailed) {
        // The id is still to be found, as above.
        toFind_ = InChapter::kId;
        return CardFailed();
      }
      if (OpenIsStart() &&
          (reader_.Status() != SegmentStatus::kOk || !reader_.Place().found || reader_.Place().atEnd)) {
        // The id may be after the chapter's start, and is still to be found.
        toFind_ = InChapter::kId;
        return NeedsWhole();
      }
      if (reader_.Status() != SegmentStatus::kOk) {
        NoId(epub::SegmentStatusName(reader_.Status()));
      } else if (const epub::SegmentPlace& place = reader_.Place(); !place.found) {
        NoId("the chapter does not have it");
      } else if (place.atEnd) {
        // An id after all of the chapter's text is on its last page.
        goal_.entry = Entry::kEnd;
      } else {
        foundId_ = true;
        goal_.place = ChapterPlace{.block = place.block, .into = place.into};
      }
      return Found::kSeeking;

    case Seek::kBegin:
      switch (toFind_) {
        case InChapter::kLeft:
          if (OpenIsStart() && (left_.textRules != bundle_->Book().textRules || left_.block >= reader_.Blocks())) {
            return NeedsWhole();  // The book was left after the chapter's start.
          }
          FindLeft();
          return Found::kSeeking;
        case InChapter::kId:
          FindId();
          return Found::kSeeking;
        case InChapter::kNothing:
          break;
      }
      return BeginPaging();
  }
  return Found::kSeeking;
}

void PageFinder::FindId() noexcept {
  toFind_ = InChapter::kNothing;
  if (const SegmentStatus status = reader_.BeginFindAnchor(id_); status != SegmentStatus::kOk) {
    NoId(epub::SegmentStatusName(status));
    seek_ = Seek::kBegin;
    return;
  }
  seek_ = Seek::kId;
}

void PageFinder::NoId(std::string_view why) noexcept {
  core::LogLine line;
  line.Text("book: the finder could not find the id in chapter ")
      .Number(goal_.chapter + 1)
      .Text(" (")
      .Text(why)
      .Text(")");
  stream_.SendText(line.View());
}

void PageFinder::FindLeft() noexcept {
  toFind_ = InChapter::kNothing;
  if (left_.textRules == bundle_->Book().textRules) {
    const epub::PlaceInChapter place = epub::PlaceUnderItsRules(left_, reader_.Blocks());
    goal_.place = ChapterPlace{.block = place.block, .into = place.into};
    seek_ = Seek::kBegin;
    return;
  }
  if (reader_.BeginFindSource(left_.source) != SegmentStatus::kOk) {
    goal_.place = {};
    seek_ = Seek::kBegin;
    return;
  }
  seek_ = Seek::kLeft;
}

PageFinder::Found PageFinder::Advance() noexcept {
  if (goal_.direction == 0) {
    // The finder cannot lay out again the page that was shown.
    return Found::kNotAgain;
  }
  // A search that moves back for a page enters a chapter at its end. A search
  // for a chapter's start, back or forward, enters it at its start.
  goal_.entry = goal_.direction > 0 || goal_.entry == Entry::kStart ? Entry::kStart : Entry::kEnd;
  goal_.chapter = goal_.direction > 0 ? goal_.chapter + 1 : goal_.chapter - 1;
  goal_.place = {};
  toFind_ = InChapter::kNothing;
  needsWhole_ = false;
  // A page laid out ahead that led to nothing: the page that the finder looks
  // for now was not laid out ahead.
  cameAhead_ = false;
  seek_ = Seek::kRecord;
  return Found::kSeeking;
}

PageFinder::Found PageFinder::CardFailed() noexcept {
  // The goal stays as it is, so that Again() searches for the same page. The
  // next search opens its chapter again, and so uses nothing that this
  // attempt left in the segment reader.
  chapterOpen_ = false;
  cameAhead_ = false;
  DropAhead();
  seek_ = Seek::kRecord;
  return Found::kCardFailed;
}

PageFinder::Found PageFinder::BeginPaging() noexcept {
  KeepFewFaces();
  lineCount_ = 0;
  // The end of a chapter that was cut short is its note, when the goal enters
  // the chapter at its end, or requests the page down from its last line or
  // about its end.
  if (openRecord_.state == ChapterState::kCutShort &&
      (goal_.entry == Entry::kEnd ||
       ((goal_.entry == Entry::kDown || goal_.entry == Entry::kAbout) && goal_.place == pager_->End()))) {
    return NoteFound(Found::kCutShort);
  }
  if (OpenIsStart() && (goal_.entry == Entry::kEnd || goal_.place.block >= pager_->End().block)) {
    return NeedsWhole();
  }
  const std::uint16_t height = choices_.pageHeight;
  PagerStatus begun = PagerStatus::kOk;
  switch (goal_.entry) {
    case Entry::kStart:
      begun = pager_->BeginDown(ChapterPlace{}, height);
      break;
    case Entry::kEnd:
      begun = pager_->BeginUp(pager_->End(), height);
      break;
    case Entry::kDown:
      begun = pager_->BeginDown(goal_.place, height);
      break;
    case Entry::kUp:
      begun = pager_->BeginUp(goal_.place, height);
      break;
    case Entry::kAbout:
      begun = pager_->BeginAbout(goal_.place, height);
      break;
  }
  if (begun != PagerStatus::kOk) {
    core::LogLine line;
    line.Text("book: the finder could not lay out chapter ")
        .Number(goal_.chapter + 1)
        .Text(" (")
        .Text(layout::PagerStatusName(begun))
        .Text(")");
    stream_.SendText(line.View());
    return Advance();
  }
  return Found::kPaging;
}

PageFinder::Found PageFinder::NoteFound(Found note) noexcept {
  lineCount_ = 0;
  DropAhead();
  return note;
}

bool PageFinder::PageStep() noexcept { return pager_->Step(); }

PageFinder::Found PageFinder::PagingDone() noexcept {
  const PagerStatus status = pager_->Status();
  if (status != PagerStatus::kOk) {
    core::LogLine line;
    line.Text("book: the finder could not lay out chapter ")
        .Number(goal_.chapter + 1)
        .Text(" (")
        .Text(status == PagerStatus::kReadFailed  ? epub::SegmentStatusName(pager_->ReaderStatus())
              : status == PagerStatus::kSetFailed ? layout::ParagraphStatusName(pager_->SetterStatus())
                                                  : layout::PagerStatusName(status))
        .Text(")");
    stream_.SendText(line.View());
    if (status == PagerStatus::kReadFailed && pager_->ReaderStatus() == SegmentStatus::kStoreFailed) {
      return CardFailed();
    }
    return Advance();
  }
  const layout::ChapterPage& page = pager_->Page();
  if (OpenIsStart() && page.next == pager_->End()) {
    return NeedsWhole();  // More of the chapter may belong on the page.
  }
  if (!page.found || page.lines == 0) {
    // There is no page above a chapter's first line, and none from its end on.
    return Advance();
  }
  // A copy, so that the pager can lay out the page after while the viewer draws
  // and shows this one.
  const std::span<const ChapterLine> lines = pager_->Lines();
  std::ranges::copy(lines, lines_.get());
  lineCount_ = lines.size();
  page_ = page;
  DropAhead();
  return Found::kPage;
}

void PageFinder::KeepFewFaces() noexcept {
  // The face setting holds every face that a page requests and releases none.
  // The page before has been shown, or the finder will lay it out again.
  if (fonts_.Held() > kKeptFaces) {
    fonts_.ReleaseFaces();
    setting_.Forget();
  }
}

bool PageFinder::KeepFewFacesAhead() noexcept {
  if (drawnAhead_ && fonts_.Held() > kKeptFaces) {
    return false;
  }
  KeepFewFaces();
  return true;
}

// ---- Laying out the page after the one shown ahead ----

bool PageFinder::CanSetAhead(std::size_t chapter) const noexcept {
  return (ahead_ == Ahead::kNone || ahead_ == Ahead::kSetting) && chapterOpen_ && openChapter_ == chapter;
}

void PageFinder::AheadStep(std::size_t chapter, ChapterPlace from, std::uint64_t until) noexcept {
  const std::uint64_t began = clock_.NowUs();
  if (ahead_ == Ahead::kNone) {
    aheadChapter_ = chapter;
    aheadFrom_ = from;
    aheadPageChapter_ = chapter;
    aheadUs_ = 0;
    // The page after a chapter's last page is the first page of another
    // chapter, or the note of a chapter that was cut short.
    if (from == pager_->End()) {
      ahead_ = openRecord_.state == ChapterState::kWhole ? Ahead::kInNext : Ahead::kDone;
      return;
    }
    // As BeginPaging() does, so that the finder lays out the page as it would
    // after the press. The finder also abandons the pager's work on a page that
    // a search left partly laid out, such as a page that a press in the other
    // direction abandoned.
    if (!KeepFewFacesAhead()) {
      ahead_ = Ahead::kDone;
      return;
    }
    pager_->GiveUp();
    if (pager_->BeginDown(from, choices_.pageHeight) != PagerStatus::kOk) {
      ahead_ = Ahead::kDone;
      return;
    }
    ahead_ = Ahead::kSetting;
  }
  const bool more = core::RunSlice({clock_, until}, true, [this] { return pager_->Step(); });
  aheadUs_ += clock_.NowUs() - began;
  if (!more) {
    // When the viewer requests a page that the finder could not lay out ahead,
    // the finder lays it out again and reports the result then. So it does for
    // a page that may go on after the chapter's start.
    const bool past = OpenIsStart() && pager_->Page().next == pager_->End();
    ahead_ = pager_->Status() == PagerStatus::kOk && !past ? Ahead::kSet : Ahead::kDone;
  }
}

void PageFinder::NextChapterStep(std::uint64_t until) noexcept {
  const std::uint64_t began = clock_.NowUs();
  if (ahead_ == Ahead::kInNext) {
    // The search that a press for the page after comes to once it has passed
    // the end of the chapter shown (Advance()).
    Go({.chapter = aheadChapter_ + 1, .entry = Entry::kStart, .place = {}, .direction = 1});
    findingPages_ = false;
  }
  Found found = findingPages_ ? Found::kPaging : Found::kSeeking;
  (void)core::RunSlice({clock_, until}, true, [this, &found] {
    if (found == Found::kSeeking) {
      found = SeekStep();
    } else if (!PageStep()) {
      found = PagingDone();
    }
    return found == Found::kSeeking || found == Found::kPaging;
  });
  aheadUs_ += clock_.NowUs() - began;
  findingPages_ = found == Found::kPaging;
  // The steps above forget what was laid out ahead, as each search does, so
  // this sets how far the page after is only now.
  switch (found) {
    case Found::kSeeking:
    case Found::kPaging:
      ahead_ = Ahead::kFinding;
      return;
    case Found::kPage:
      aheadPage_ = page_;
      aheadPageChapter_ = goal_.chapter;
      ahead_ = Ahead::kCopied;
      return;
    case Found::kNotImported:
      ahead_ = Ahead::kWaiting;
      return;
    case Found::kRefused:
    case Found::kCutShort:
    case Found::kNoChapter:
    case Found::kNotAgain:
    case Found::kCardFailed:
      ahead_ = Ahead::kDone;
      return;
  }
}

bool PageFinder::AheadSet(std::size_t chapter, ChapterPlace from) const noexcept {
  if (aheadChapter_ != chapter || aheadFrom_ != from || !chapterOpen_ || openChapter_ != aheadPageChapter_) {
    return false;
  }
  // A page copied out had lines.
  return ahead_ == Ahead::kCopied || (ahead_ == Ahead::kSet && pager_->Status() == PagerStatus::kOk &&
                                      pager_->Page().found && pager_->Page().lines != 0);
}

void PageFinder::CopyAhead() noexcept {
  if (ahead_ != Ahead::kSet) {
    return;
  }
  const std::span<const ChapterLine> lines = pager_->Lines();
  std::ranges::copy(lines, lines_.get());
  lineCount_ = lines.size();
  // The finder keeps its page beside its lines, so that the pager is free to
  // lay out the page before.
  aheadPage_ = pager_->Page();
  ahead_ = Ahead::kCopied;
}

bool PageFinder::SameGoal(const Goal& a, const Goal& b) noexcept {
  return a.chapter == b.chapter && a.entry == b.entry && a.place == b.place;
}

bool PageFinder::CanTakeAhead(const Goal& goal) const noexcept {
  const bool after = goal.entry == Entry::kDown && aheadChapter_ == goal.chapter && aheadFrom_ == goal.place;
  if (ahead_ == Ahead::kFinding) {
    return after;
  }
  if (!chapterOpen_) {
    return false;
  }
  if ((before_ == Before::kSetting || before_ == Before::kSet) && openChapter_ == goal.chapter &&
      SameGoal(beforeGoal_, goal)) {
    return true;
  }
  return (ahead_ == Ahead::kSetting || ahead_ == Ahead::kSet || ahead_ == Ahead::kCopied) && after &&
         openChapter_ == aheadPageChapter_;
}

PageFinder::Found PageFinder::TakeAhead(const Goal& goal) noexcept {
  cameAhead_ = true;
  // The page after, in another chapter: the search for it goes on, or has
  // found it, with the goal of its own that names that chapter.
  if (ahead_ == Ahead::kFinding) {
    cameAheadUs_ = aheadUs_;
    DropAhead();
    return findingPages_ ? Found::kPaging : Found::kSeeking;
  }
  const bool inNext = ahead_ == Ahead::kCopied && aheadPageChapter_ != goal.chapter;
  if (!inNext) {
    goal_ = goal;
    toFind_ = InChapter::kNothing;
  }
  // The page before, which the pager has or is laying out.
  if ((before_ == Before::kSetting || before_ == Before::kSet) && SameGoal(beforeGoal_, goal)) {
    const bool set = before_ == Before::kSet;
    cameAheadUs_ = beforeUs_;
    DropAhead();
    return set ? PagingDone() : Found::kPaging;
  }
  cameAheadUs_ = aheadUs_;
  // The page after, copied out: its lines are already the page found's.
  if (ahead_ == Ahead::kCopied) {
    page_ = aheadPage_;
    DropAhead();
    return Found::kPage;
  }
  const bool set = ahead_ == Ahead::kSet;
  DropAhead();
  return set ? PagingDone() : Found::kPaging;
}

// ---- Laying out the page before the one shown ahead ----

bool PageFinder::CanSetBefore(const Goal& goal) const noexcept {
  if (!chapterOpen_ || openChapter_ != goal.chapter || (goal.entry != Entry::kDown && goal.entry != Entry::kUp)) {
    return false;
  }
  if (before_ == Before::kSetting) {
    return SameGoal(beforeGoal_, goal);
  }
  // The pager is free once the finder has copied the page after out, or where
  // the finder does not lay that page out in this chapter.
  return before_ == Before::kNone && PagerFree();
}

void PageFinder::BeforeStep(const Goal& goal, std::uint64_t until) noexcept {
  const std::uint64_t began = clock_.NowUs();
  if (before_ == Before::kNone) {
    // As BeginPaging() does, so that the finder lays out the page as it would
    // after the press.
    if (!KeepFewFacesAhead()) {
      before_ = Before::kDone;
      return;
    }
    pager_->GiveUp();
    const PagerStatus begun = goal.entry == Entry::kDown ? pager_->BeginDown(goal.place, choices_.pageHeight)
                                                         : pager_->BeginUp(goal.place, choices_.pageHeight);
    if (begun != PagerStatus::kOk) {
      before_ = Before::kDone;
      return;
    }
    counting_ = false;
    before_ = Before::kSetting;
    beforeGoal_ = goal;
    beforeUs_ = 0;
  }
  const bool more = core::RunSlice({clock_, until}, true, [this] { return pager_->Step(); });
  beforeUs_ += clock_.NowUs() - began;
  if (!more) {
    // When the viewer requests a page that the finder could not lay out ahead,
    // the finder lays it out again and reports the result then.
    before_ = pager_->Status() == PagerStatus::kOk ? Before::kSet : Before::kDone;
  }
}

// ---- Laying out a page to count ----

bool PageFinder::CanCount(std::size_t chapter) const noexcept {
  return HasOpen(chapter) && !OpenIsStart() && before_ != Before::kSetting && PagerFree();
}

PageFinder::Counted PageFinder::CountStep(ChapterPlace from, std::uint64_t until) noexcept {
  const bool begin = !counting_ || countFrom_ != from;
  if (begin) {
    before_ = Before::kNone;
    pager_->GiveUp();
    countFrom_ = from;
  }
  const auto result = LayOutCount(*pager_, from, begin, until);
  counting_ = result == Counted::kMore;
  return result;
}

PageFinder::Counted PageFinder::LayOutCount(layout::ChapterPager& pager, ChapterPlace from, bool begin,
                                            std::uint64_t until) noexcept {
  const auto held = setting_.RunsNotHeld();
  if (begin && pager.BeginDown(from, choices_.pageHeight) != PagerStatus::kOk) {
    return Counted::kFailed;
  }
  const bool more = core::RunSlice({clock_, until}, true, [&pager] { return pager.Step(); });
  if (setting_.RunsNotHeld() != held) {
    return Counted::kFailed;
  }
  if (more) {
    return Counted::kMore;
  }
  return pager.Status() == PagerStatus::kOk ? Counted::kPage : Counted::kFailed;
}

PageFinder::Counted PageFinder::OtherStep(epub::SegmentReader& reader, const layout::ChapterHyphenators& tables,
                                          std::optional<layout::ChapterPager>& pager, ChapterPlace from, bool begin,
                                          std::uint64_t until) noexcept {
  if (!pager) {
    before_ = Before::kNone;
    counting_ = false;
    pager_->GiveUp();
    pager.emplace(reader, *setter_, measure_, setting_,
                  std::span{entries_.get(), layout::PageFromBottom::kUsualEntries},
                  std::span{pagerLines_.get(), kMostLines});
  }
  const auto original = setting_.Hyphenators();
  setting_.HyphenateIn(tables);
  const auto result = LayOutCount(*pager, from, begin, until);
  setting_.HyphenateIn(original);
  return result;
}

}  // namespace bn::reader
