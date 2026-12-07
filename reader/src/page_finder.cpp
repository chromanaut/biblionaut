#include "reader/page_finder.h"

#include <algorithm>
#include <new>

#include "layout/chapter_hyphenators.h"
#include "log_line.h"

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

bool PageFinder::Start(std::span<layout::Hyphenator> hyphenators) noexcept {
  hyphenators_ = hyphenators;
  nodes_.reset(new (std::nothrow) layout::LineBreaker::Node[layout::LineBreaker::kUsualNodes]);
  records_.reset(new (std::nothrow) layout::ParagraphSetter::Record[layout::ParagraphSetter::kUsualRecords]);
  entries_.reset(new (std::nothrow) layout::PageFromBottom::Entry[layout::PageFromBottom::kUsualEntries]);
  pagerLines_.reset(new (std::nothrow) ChapterLine[kMostLines]);
  lines_.reset(new (std::nothrow) ChapterLine[kMostLines]);
  if (nodes_ && records_ && entries_ && pagerLines_ && lines_) {
    setter_.reset(new (std::nothrow) layout::ParagraphSetter({nodes_.get(), layout::LineBreaker::kUsualNodes},
                                                             {records_.get(), layout::ParagraphSetter::kUsualRecords}));
  }
  if (setter_) {
    pager_.reset(new (std::nothrow) layout::ChapterPager(reader_, *setter_, measure_, setting_,
                                                         {entries_.get(), layout::PageFromBottom::kUsualEntries},
                                                         {pagerLines_.get(), kMostLines}));
  }
  return pager_ != nullptr;
}

void PageFinder::Stop() noexcept {
  Close();
  // The pager first, which works in all the rest.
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
}

void PageFinder::Close() noexcept {
  // The pager reads through the reader: what it had under way first.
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

void PageFinder::GiveUpWork() noexcept {
  if (pager_) {
    pager_->GiveUp();
  }
  DropAhead();
}

// ---- Looking for a page ----

void PageFinder::Go(const Goal& goal) noexcept {
  // The pager is given other work.
  GiveUpWork();
  goal_ = goal;
  findLeft_ = false;
  seek_ = Seek::kRecord;
}

void PageFinder::GoWhereLeft(const epub::SavedPlace& place) noexcept {
  // Down from the place: the page shown when it was saved began there.
  Go({.chapter = place.chapter, .entry = Entry::kDown, .place = {}, .direction = 1});
  findLeft_ = true;
  left_ = place;
}

void PageFinder::Again() noexcept {
  // The goal, and where the book was left if that is what is looked for,
  // stay as they are.
  GiveUpWork();
  seek_ = Seek::kRecord;
}

PageFinder::Found PageFinder::SeekStep() noexcept {
  switch (seek_) {
    case Seek::kRecord: {
      // One before the first chapter is one past every chapter, as a count
      // that cannot go below nothing has it.
      if (goal_.chapter >= chapters_) {
        return Found::kNoChapter;
      }
      if (chapterOpen_ && openChapter_ == goal_.chapter) {
        seek_ = Seek::kBegin;
        return Found::kSeeking;
      }
      if (const epub::BundleStatus status = bundle_->ReadChapter(goal_.chapter, record_);
          status != epub::BundleStatus::kOk) {
        LogLine line;
        line.Text("book: the record of chapter ")
            .Number(goal_.chapter + 1)
            .Text(" could not be read (")
            .Text(epub::BundleStatusName(status))
            .Text(")");
        stream_.SendText(line.View());
        return Advance();
      }
      // A chapter refused is its note, whichever way it is come into.
      if (record_.state == ChapterState::kRefused) {
        return NoteFound(Found::kRefused);
      }
      // One not imported yet is the viewer's to import, and look for again.
      if (record_.state == ChapterState::kNotImported) {
        return Found::kNotImported;
      }
      // A document that is no chapter, or has nothing in it, is none to
      // show.
      if ((record_.state != ChapterState::kWhole && record_.state != ChapterState::kCutShort) ||
          record_.segmentBytes == 0 || record_.blocks == 0) {
        return Advance();
      }
      chapterOpen_ = false;
      if (const SegmentStatus status = reader_.BeginOpen(*file_, record_); status != SegmentStatus::kOk) {
        LogLine line;
        line.Text("book: chapter ")
            .Number(goal_.chapter + 1)
            .Text(" could not be opened (")
            .Text(epub::SegmentStatusName(status))
            .Text(")");
        stream_.SendText(line.View());
        return Advance();
      }
      seek_ = Seek::kOpen;
      return Found::kSeeking;
    }

    case Seek::kOpen:
      if (reader_.Step()) {
        return Found::kSeeking;
      }
      if (reader_.Status() != SegmentStatus::kOk || reader_.Blocks() == 0) {
        LogLine line;
        line.Text("book: chapter ")
            .Number(goal_.chapter + 1)
            .Text(" could not be opened (")
            .Text(epub::SegmentStatusName(reader_.Status()))
            .Text(")");
        stream_.SendText(line.View());
        return Advance();
      }
      chapterOpen_ = true;
      openChapter_ = goal_.chapter;
      openRecord_ = record_;
      setting_.HyphenateIn(layout::ChapterHyphenators(hyphenators_, defaultLanguage_, bookLanguage_, reader_));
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
      } else {
        goal_.place = {};
      }
      seek_ = Seek::kBegin;
      return Found::kSeeking;

    case Seek::kBegin:
      if (findLeft_) {
        FindLeft();
        return Found::kSeeking;
      }
      return BeginPaging();
  }
  return Found::kSeeking;
}

void PageFinder::FindLeft() noexcept {
  findLeft_ = false;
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
    // The page that was shown cannot be made again.
    return Found::kNotAgain;
  }
  // Going back for a page comes into a chapter at its end; going to a
  // chapter, back or forward, at its start.
  goal_.entry = goal_.direction > 0 || goal_.entry == Entry::kStart ? Entry::kStart : Entry::kEnd;
  goal_.chapter = goal_.direction > 0 ? goal_.chapter + 1 : goal_.chapter - 1;
  goal_.place = {};
  findLeft_ = false;
  // A page set ahead that came to nothing: the page now looked for is not.
  cameAhead_ = false;
  seek_ = Seek::kRecord;
  return Found::kSeeking;
}

PageFinder::Found PageFinder::BeginPaging() noexcept {
  KeepFewFaces();
  lineCount_ = 0;
  // The end of a chapter cut short is its note: come into at its end, or
  // asked for down from its last line or about its end.
  if (openRecord_.state == ChapterState::kCutShort &&
      (goal_.entry == Entry::kEnd ||
       ((goal_.entry == Entry::kDown || goal_.entry == Entry::kAbout) && goal_.place == pager_->End()))) {
    return NoteFound(Found::kCutShort);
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
    LogLine line;
    line.Text("book: chapter ")
        .Number(goal_.chapter + 1)
        .Text(" could not be set (")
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
    LogLine line;
    line.Text("book: chapter ")
        .Number(goal_.chapter + 1)
        .Text(" could not be set (")
        .Text(status == PagerStatus::kReadFailed  ? epub::SegmentStatusName(pager_->ReaderStatus())
              : status == PagerStatus::kSetFailed ? layout::ParagraphStatusName(pager_->SetterStatus())
                                                  : layout::PagerStatusName(status))
        .Text(")");
    stream_.SendText(line.View());
    return Advance();
  }
  const layout::ChapterPage& page = pager_->Page();
  if (!page.found || page.lines == 0) {
    // Nothing above a chapter's first line, and nothing from its end on.
    return Advance();
  }
  // A copy, so that the pager can set the page after while this one is
  // drawn and shown.
  const std::span<const ChapterLine> lines = pager_->Lines();
  std::copy(lines.begin(), lines.end(), lines_.get());
  lineCount_ = lines.size();
  page_ = page;
  DropAhead();
  return Found::kPage;
}

void PageFinder::KeepFewFaces() noexcept {
  // The setting holds each face a page asks for and gives none up. The
  // page before has been shown, or is to be made again.
  if (fonts_.Held() > kKeptFaces) {
    fonts_.ReleaseFaces();
    setting_.Forget();
  }
}

// ---- Setting the page after the one shown ahead ----

bool PageFinder::CanSetAhead(std::size_t chapter) const noexcept {
  return (ahead_ == Ahead::kNone || ahead_ == Ahead::kSetting) && chapterOpen_ && openChapter_ == chapter;
}

void PageFinder::AheadStep(std::size_t chapter, ChapterPlace from, std::uint64_t until) noexcept {
  const std::uint64_t began = clock_.NowUs();
  if (ahead_ == Ahead::kNone) {
    // The page after a chapter's last is the first of another chapter,
    // which is not opened ahead.
    if (from == pager_->End()) {
      ahead_ = Ahead::kDone;
      return;
    }
    // As BeginPaging() does, so that the page is set as it would be after
    // the press; a page looked for and given up part of the way, as for a
    // press the other way, is given up for it.
    KeepFewFaces();
    pager_->GiveUp();
    if (pager_->BeginDown(from, choices_.pageHeight) != PagerStatus::kOk) {
      ahead_ = Ahead::kDone;
      return;
    }
    ahead_ = Ahead::kSetting;
    aheadChapter_ = chapter;
    aheadFrom_ = from;
    aheadUs_ = 0;
  }
  bool more = true;
  do {
    more = pager_->Step();
  } while (more && clock_.NowUs() < until);
  aheadUs_ += clock_.NowUs() - began;
  if (!more) {
    // One that could not be set is set again when it is asked for, and
    // what became of it said then.
    ahead_ = pager_->Status() == PagerStatus::kOk ? Ahead::kSet : Ahead::kDone;
  }
}

bool PageFinder::AheadSet(std::size_t chapter, ChapterPlace from) const noexcept {
  if (aheadChapter_ != chapter || aheadFrom_ != from || !chapterOpen_ || openChapter_ != chapter) {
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
  std::copy(lines.begin(), lines.end(), lines_.get());
  lineCount_ = lines.size();
  // Its page is kept beside its lines, so that the pager is free to set the
  // page before.
  aheadPage_ = pager_->Page();
  ahead_ = Ahead::kCopied;
}

bool PageFinder::SameGoal(const Goal& a, const Goal& b) noexcept {
  return a.chapter == b.chapter && a.entry == b.entry && a.place == b.place;
}

bool PageFinder::CanTakeAhead(const Goal& goal) const noexcept {
  if (!chapterOpen_ || openChapter_ != goal.chapter) {
    return false;
  }
  if ((before_ == Before::kSetting || before_ == Before::kSet) && SameGoal(beforeGoal_, goal)) {
    return true;
  }
  return (ahead_ == Ahead::kSetting || ahead_ == Ahead::kSet || ahead_ == Ahead::kCopied) &&
         goal.entry == Entry::kDown && aheadChapter_ == goal.chapter && aheadFrom_ == goal.place;
}

PageFinder::Found PageFinder::TakeAhead(const Goal& goal) noexcept {
  goal_ = goal;
  findLeft_ = false;
  cameAhead_ = true;
  // The page before, which the pager has or is setting.
  if ((before_ == Before::kSetting || before_ == Before::kSet) && SameGoal(beforeGoal_, goal)) {
    const bool set = before_ == Before::kSet;
    cameAheadUs_ = beforeUs_;
    DropAhead();
    return set ? PagingDone() : Found::kPaging;
  }
  cameAheadUs_ = aheadUs_;
  // The page after, copied out: its lines are the page found's already.
  if (ahead_ == Ahead::kCopied) {
    page_ = aheadPage_;
    DropAhead();
    return Found::kPage;
  }
  const bool set = ahead_ == Ahead::kSet;
  DropAhead();
  return set ? PagingDone() : Found::kPaging;
}

// ---- Setting the page before the one shown ahead ----

bool PageFinder::CanSetBefore(const Goal& goal) const noexcept {
  if (!chapterOpen_ || openChapter_ != goal.chapter || (goal.entry != Entry::kDown && goal.entry != Entry::kUp)) {
    return false;
  }
  if (before_ == Before::kSetting) {
    return SameGoal(beforeGoal_, goal);
  }
  // The pager is free once the page after is copied out, or where that page
  // is not to be set.
  return before_ == Before::kNone && (ahead_ == Ahead::kCopied || ahead_ == Ahead::kDone);
}

void PageFinder::BeforeStep(const Goal& goal, std::uint64_t until) noexcept {
  const std::uint64_t began = clock_.NowUs();
  if (before_ == Before::kNone) {
    // As BeginPaging() does, so that the page is set as it would be after
    // the press. The viewer asks only while no more faces are held than
    // kKeptFaces, so that none is given up that the page after, drawn
    // ahead, is drawn in.
    KeepFewFaces();
    pager_->GiveUp();
    const PagerStatus begun = goal.entry == Entry::kDown ? pager_->BeginDown(goal.place, choices_.pageHeight)
                                                         : pager_->BeginUp(goal.place, choices_.pageHeight);
    if (begun != PagerStatus::kOk) {
      before_ = Before::kDone;
      return;
    }
    before_ = Before::kSetting;
    beforeGoal_ = goal;
    beforeUs_ = 0;
  }
  bool more = true;
  do {
    more = pager_->Step();
  } while (more && clock_.NowUs() < until);
  beforeUs_ += clock_.NowUs() - began;
  if (!more) {
    // One that could not be set is set again when it is asked for, and
    // what became of it said then.
    before_ = pager_->Status() == PagerStatus::kOk ? Before::kSet : Before::kDone;
  }
}

}  // namespace bn::reader
