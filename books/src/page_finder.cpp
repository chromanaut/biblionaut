#include "books/page_finder.h"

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
  // Destroys the pager first, because it uses the memory of all the others.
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
  // Abandons the pager's work first, because it reads through the segment
  // reader.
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
    // The pager measured its work with the faces that KeepFewFaces() releases.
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
  // Abandons the unfinished work of the previous search, because the pager and
  // the segment reader reject new work until then.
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
  // Lays out the page down, because the saved place is where the page that the
  // reader left began.
  Go({.chapter = place.chapter, .entry = Entry::kDown, .place = {}, .direction = 1});
  toFind_ = InChapter::kLeft;
  left_ = place;
}

void PageFinder::Again() noexcept {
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
  // Reads the chapter's record again, because the viewer may have imported the
  // whole chapter since the finder opened its start.
  seek_ = Seek::kRecord;
  return Found::kSeeking;
}

PageFinder::Holds PageFinder::HoldsOf(const epub::BundleChapter& record) noexcept {
  switch (record.state) {
    case ChapterState::kRefused:
      return Holds::kSomething;  // The chapter's note.
    case ChapterState::kNotImported:
    case ChapterState::kStarted:
      return Holds::kNotImported;
    case ChapterState::kWhole:
    case ChapterState::kCutShort:
      return record.segmentBytes == 0 || record.blocks == 0 ? Holds::kNothing : Holds::kSomething;
    case ChapterState::kNotDocument:
      break;
  }
  return Holds::kNothing;
}

PageFinder::Found PageFinder::SeekStep() noexcept {
  switch (seek_) {
    case Seek::kRecord: {
      // This also covers a step back from the first chapter, because the number
      // is unsigned and wraps around.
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
          return Found::kNotImported;
        case Holds::kNothing:
          return Advance();
      }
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
        // Again() must look for the place again.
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
        // Again() must look for the id again.
        toFind_ = InChapter::kId;
        return CardFailed();
      }
      if (OpenIsStart() &&
          (reader_.Status() != SegmentStatus::kOk || !reader_.Place().found || reader_.Place().atEnd)) {
        // The id may be after the start, so the next attempt must look for it
        // in the whole chapter.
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
            // The place is after the start, or the start cannot show where it
            // is under other text rules.
            return NeedsWhole();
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
    return Found::kNotAgain;
  }
  // A search back for a page enters the previous chapter at its end. A search
  // for a chapter's start always enters at the start.
  goal_.entry = goal_.direction > 0 || goal_.entry == Entry::kStart ? Entry::kStart : Entry::kEnd;
  goal_.chapter = goal_.direction > 0 ? goal_.chapter + 1 : goal_.chapter - 1;
  goal_.place = {};
  toFind_ = InChapter::kNothing;
  needsWhole_ = false;
  // The search continues in another chapter, where no page is laid out ahead.
  cameAhead_ = false;
  seek_ = Seek::kRecord;
  return Found::kSeeking;
}

PageFinder::Found PageFinder::CardFailed() noexcept {
  // Closing the chapter makes the next search open it again, so that the search
  // uses nothing that this attempt left in the segment reader.
  chapterOpen_ = false;
  cameAhead_ = false;
  DropAhead();
  seek_ = Seek::kRecord;
  return Found::kCardFailed;
}

PageFinder::Found PageFinder::BeginPaging() noexcept {
  KeepFewFaces();
  lineCount_ = 0;
  // The page after the last line of a chapter that was cut short is its note.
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
    // No page is above the chapter's first line, or after its last line.
    return Advance();
  }
  // Copies the lines, so that the pager can lay out the next page while the
  // viewer draws this one.
  const std::span<const ChapterLine> lines = pager_->Lines();
  std::ranges::copy(lines, lines_.get());
  lineCount_ = lines.size();
  page_ = page;
  DropAhead();
  return Found::kPage;
}

void PageFinder::KeepFewFaces() noexcept {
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

// ---- Laying out the next page ahead ----

bool PageFinder::CanSetAhead(std::size_t chapter) const noexcept {
  return (ahead_ == Ahead::kNone || ahead_ == Ahead::kSetting) && chapterOpen_ && openChapter_ == chapter;
}

void PageFinder::AheadStep(std::size_t chapter, ChapterPlace from, const core::Deadline& deadline) noexcept {
  const std::uint64_t began = clock_.NowUs();
  if (ahead_ == Ahead::kNone) {
    aheadChapter_ = chapter;
    aheadFrom_ = from;
    aheadPageChapter_ = chapter;
    aheadUs_ = 0;
    // No line follows. The next page is in another chapter, is the note of a
    // chapter that was cut short, or is in the part of this chapter that is not
    // imported.
    if (from == pager_->End()) {
      ahead_ = openRecord_.state == ChapterState::kWhole ? Ahead::kInNext : Ahead::kDone;
      return;
    }
    // Releases faces as BeginPaging() does, so that the page is the same as
    // after a press.
    if (!KeepFewFacesAhead()) {
      ahead_ = Ahead::kDone;
      return;
    }
    // A search that a press interrupted may have left a page unfinished.
    pager_->GiveUp();
    if (pager_->BeginDown(from, choices_.pageHeight) != PagerStatus::kOk) {
      ahead_ = Ahead::kDone;
      return;
    }
    ahead_ = Ahead::kSetting;
  }
  const bool more = core::RunSlice(deadline, true, [this] { return pager_->Step(); });
  aheadUs_ += clock_.NowUs() - began;
  if (!more) {
    // If the layout failed, kDone makes the finder lay out the page again when
    // the viewer requests it, and report the failure then. kDone is also right
    // for a page that reaches the end of the chapter's start, because that page
    // needs the whole chapter.
    const bool past = OpenIsStart() && pager_->Page().next == pager_->End();
    ahead_ = pager_->Status() == PagerStatus::kOk && !past ? Ahead::kSet : Ahead::kDone;
  }
}

void PageFinder::NextChapterStep(const core::Deadline& deadline) noexcept {
  const std::uint64_t began = clock_.NowUs();
  if (ahead_ == Ahead::kInNext) {
    // The same goal as Advance() gives a search that passes the end of the
    // chapter shown.
    Go({.chapter = aheadChapter_ + 1, .entry = Entry::kStart, .place = {}, .direction = 1});
    findingPages_ = false;
  }
  Found found = findingPages_ ? Found::kPaging : Found::kSeeking;
  (void)core::RunSlice(deadline, true, [this, &found] {
    if (found == Found::kSeeking) {
      found = SeekStep();
    } else if (!PageStep()) {
      found = PagingDone();
    }
    return found == Found::kSeeking || found == Found::kPaging;
  });
  aheadUs_ += clock_.NowUs() - began;
  findingPages_ = found == Found::kPaging;
  // Each search resets ahead_, so set it only after the steps above.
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
  // In kCopied, the page has lines: the viewer calls CopyAhead() only after this
  // function returned true, and NextChapterStep() sets kCopied only for a page
  // found.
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
  // Keeps a copy of the page, so that the pager is free for other work.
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
  // The finder is looking for the next page in another chapter. goal_ is
  // already that search's goal, so the search continues.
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
  // The previous page.
  if ((before_ == Before::kSetting || before_ == Before::kSet) && SameGoal(beforeGoal_, goal)) {
    const bool set = before_ == Before::kSet;
    cameAheadUs_ = beforeUs_;
    DropAhead();
    return set ? PagingDone() : Found::kPaging;
  }
  cameAheadUs_ = aheadUs_;
  // The next page, whose lines are already in lines_.
  if (ahead_ == Ahead::kCopied) {
    page_ = aheadPage_;
    DropAhead();
    return Found::kPage;
  }
  const bool set = ahead_ == Ahead::kSet;
  DropAhead();
  return set ? PagingDone() : Found::kPaging;
}

// ---- Laying out the previous page ahead ----

bool PageFinder::CanSetBefore(const Goal& goal) const noexcept {
  if (!chapterOpen_ || openChapter_ != goal.chapter || (goal.entry != Entry::kDown && goal.entry != Entry::kUp)) {
    return false;
  }
  if (before_ == Before::kSetting) {
    return SameGoal(beforeGoal_, goal);
  }
  return before_ == Before::kNone && PagerFree();
}

void PageFinder::BeforeStep(const Goal& goal, const core::Deadline& deadline) noexcept {
  const std::uint64_t began = clock_.NowUs();
  if (before_ == Before::kNone) {
    // AheadStep() explains this.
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
  const bool more = core::RunSlice(deadline, true, [this] { return pager_->Step(); });
  beforeUs_ += clock_.NowUs() - began;
  if (!more) {
    before_ = pager_->Status() == PagerStatus::kOk ? Before::kSet : Before::kDone;
  }
}

// ---- Laying out a page to count ----

bool PageFinder::CanCount(std::size_t chapter) const noexcept {
  return HasOpen(chapter) && !OpenIsStart() && before_ != Before::kSetting && PagerFree();
}

PageFinder::Counted PageFinder::CountStep(ChapterPlace from, const core::Deadline& deadline) noexcept {
  const bool begin = !counting_ || countFrom_ != from;
  if (begin) {
    before_ = Before::kNone;
    pager_->GiveUp();
    countFrom_ = from;
  }
  const auto result = LayOutCount(*pager_, from, begin, deadline);
  counting_ = result == Counted::kMore;
  return result;
}

PageFinder::Counted PageFinder::LayOutCount(layout::ChapterPager& pager, ChapterPlace from, bool begin,
                                            const core::Deadline& deadline) noexcept {
  const auto held = setting_.RunsNotHeld();
  if (begin && pager.BeginDown(from, choices_.pageHeight) != PagerStatus::kOk) {
    return Counted::kFailed;
  }
  const bool more = core::RunSlice(deadline, true, [&pager] { return pager.Step(); });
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
                                          const core::Deadline& deadline) noexcept {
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
  const auto result = LayOutCount(*pager, from, begin, deadline);
  setting_.HyphenateIn(original);
  return result;
}

}  // namespace bn::reader
