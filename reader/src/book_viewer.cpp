#include "reader/book_viewer.h"

#include <algorithm>
#include <new>

#include "draw/font.h"
#include "draw/marker.h"
#include "hyphenation/built_in.h"
#include "log_line.h"

namespace bn::reader {

namespace {

using epub::ChapterState;
using epub::ItemKind;
using epub::SegmentStatus;
using layout::ChapterLine;
using layout::ChapterPlace;
using layout::PagerStatus;

// The longest name of a book that is listed.
constexpr std::size_t kLongestName = 255;
// What stands for a picture among a block's characters, as the pager gives
// it to the setter.
constexpr char kPictureByte = layout::ChapterPager::kPictureByte;

const char* KindName(draw::FaceRole kind) noexcept { return kind == draw::FaceRole::kSans ? "sans" : "serif"; }

}  // namespace

BookViewer::BookViewer(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
                       core::ByteMap& fonts, std::string_view defaultLanguage, std::uint16_t margin)
    : display_(display),
      clock_(clock),
      storage_(storage),
      stream_(stream),
      fontMap_(fonts),
      defaultLanguage_(defaultLanguage),
      margin_(margin),
      setting_(fonts_, measure_),
      panel_(display, clock, fonts_),
      placer_(measure_) {
  choices_.justification = layout::Justification::kRagged;
}

BookViewer::~BookViewer() = default;

void BookViewer::Start() noexcept {
  if (state_ != State::kNotStarted) {
    return;
  }
  const draw::FontStatus status = fonts_.Open(fontMap_);
  if (status != draw::FontStatus::kOk) {
    LogLine line;
    line.Text("book: the fonts image is no good (").Text(draw::FontStatusName(status)).Text(").");
    stream_.SendText(line.View());
    Fail();
    return;
  }
  const std::span<const hyphenation::Patterns> tables = hyphenation::BuiltIn();
  hyphenators_.reset(new (std::nothrow) layout::Hyphenator[tables.size()]);
  hyphenatorCount_ = hyphenators_ ? tables.size() : 0;
  for (std::size_t i = 0; i < hyphenatorCount_; ++i) {
    if (hyphenators_[i].Open(tables[i].table) != layout::HyphenStatus::kOk) {
      stream_.SendText("book: a built-in hyphenation table would not open.");
    }
  }
  if (!panel_.Start()) {
    stream_.SendText("book: the panel would not start, or there is no memory for a page");
    Fail();
    return;
  }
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
  cells_.reset(new (std::nothrow)
                   std::int16_t[draw::LetterPainter::CellsFor(kWidestLetter, draw::LetterPainter::kMostStripRows)]);
  letterGray_.reset(new (std::nothrow)
                        std::uint8_t[draw::LetterPainter::GrayFor(kWidestLetter, draw::LetterPainter::kMostStripRows)]);
  letters_.reset(new (std::nothrow) std::uint8_t[kLetterBytes]);
  if (cells_ && letterGray_ && letters_) {
    painter_.reset(new (std::nothrow) draw::LetterPainter(
        {cells_.get(), draw::LetterPainter::CellsFor(kWidestLetter, draw::LetterPainter::kMostStripRows)},
        {letterGray_.get(), draw::LetterPainter::GrayFor(kWidestLetter, draw::LetterPainter::kMostStripRows)}));
    panel_.UseOwnPictures({letters_.get(), kLetterBytes});
  }
  pictures_.reset(new (std::nothrow) PagePictures(storage_, clock_, kPictureCache,
                                                  std::max<std::uint32_t>(display_.Levels(), 2), panel_.PageWidth()));
  if (pictures_) {
    panel_.UsePictureRows(pictures_.get());
  }
  if (!pager_ || !painter_ || !pictures_) {
    stream_.SendText("book: no memory to set it in");
    Fail();
    return;
  }

  choices_.kind = draw::FaceRole::kSerif;
  choices_.size = kFirstSize;
  margin_ = std::min(margin_, MostMargin(panel_.PageWidth(), panel_.PageHeight()));
  choices_.pageWidth = static_cast<std::uint16_t>(std::max<std::int32_t>(panel_.PageWidth() - (2 * margin_), 1));
  choices_.pageHeight = static_cast<std::uint16_t>(std::max<std::int32_t>(panel_.PageHeight() - (2 * margin_), 1));
  choices_.pageMargin = margin_;
  if (!Choose()) {
    choices_.kind = draw::FaceRole::kSans;
    if (!Choose()) {
      stream_.SendText("book: the fonts image has no serif or sans in regular.");
      Fail();
      return;
    }
  }
  state_ = State::kReady;
  ListBooks();
  if (names_.empty()) {
    LogLine line;
    line.Text("book: none in ").Text(kFolder);
    stream_.SendText(line.View());
    if (tour_) {
      tourDone_ = true;
      stream_.SendText("book: the tour is done.");
    }
    return;
  }
  OpenBook(0);
}

bool BookViewer::Choose() noexcept { return setting_.Choose(choices_); }

namespace {

// Whether a file's name ends in ".epub", in any case.
bool IsEpubName(std::string_view name) noexcept {
  constexpr std::string_view kEnding = ".epub";
  if (name.size() < kEnding.size()) {
    return false;
  }
  const std::string_view end = name.substr(name.size() - kEnding.size());
  return std::equal(end.begin(), end.end(), kEnding.begin(),
                    [](char a, char b) { return (a >= 'A' && a <= 'Z' ? static_cast<char>(a - 'A' + 'a') : a) == b; });
}

}  // namespace

void BookViewer::ListBooks() noexcept {
  // Every file of the folder, in the order of their names.
  core::DirectoryHandle directory = core::kNoDirectory;
  if (storage_.OpenDirectory(kFolder, directory) != core::StorageStatus::kOk) {
    return;
  }
  std::array<char, kLongestName + 1> name{};
  std::size_t length = 0;
  core::FileInfo info;
  while (names_.size() < kMostBooks &&
         storage_.NextInDirectory(directory, name, length, info) == core::StorageStatus::kOk && length > 0) {
    const std::string_view found(name.data(), std::min(length, name.size()));
    // A name that begins with a dot is hidden, as the `._` files a Mac
    // writes beside each file it copies to a card are; and an EPUB is a
    // book's, beside its bundle for its pictures.
    if (!info.isDirectory && !found.starts_with('.') && !IsEpubName(found)) {
      names_.emplace_back(found);
    }
  }
  storage_.CloseDirectory(directory);
  std::sort(names_.begin(), names_.end());
}

void BookViewer::OpenBook(std::size_t index) noexcept {
  book_ = index;
  pictures_->NoBook();
  epubSaid_ = false;
  reader_.Close();
  bundle_.Close();
  file_.Close();
  chapterOpen_ = false;
  DropAhead();
  hasPage_ = false;
  needsShow_ = false;
  sourceKnown_ = false;
  hasSaved_ = false;
  savePending_ = false;
  chapters_ = 0;
  lineCount_ = 0;
  openUs_ = 0;
  pagedUs_ = 0;
  drawnUs_ = 0;
  std::string path(kFolder);
  path += '/';
  path += names_[index];
  const core::StorageStatus opened = file_.Open(storage_, path, core::OpenMode::kRead);
  if (opened != core::StorageStatus::kOk) {
    EmptyPage(core::StorageStatusName(opened));
    return;
  }
  if (const epub::BundleStatus begun = bundle_.BeginOpen(file_); begun != epub::BundleStatus::kOk) {
    EmptyPage(epub::BundleStatusName(begun));
    return;
  }
  phase_ = Phase::kOpeningBook;
}

void BookViewer::BookOpened() noexcept {
  if (bundle_.Status() != epub::BundleStatus::kOk) {
    EmptyPage(epub::BundleStatusName(bundle_.Status()));
    return;
  }
  chapters_ = bundle_.Book().documents;
  // A language that cannot be read is taken as none named.
  static_cast<void>(bundle_.ReadString(epub::BundleString::kLanguage, bookLanguageRoom_, bookLanguage_));
  std::string path(kFolder);
  path += '/';
  path += names_[book_];
  pictures_->Book(bundle_, path);
  // What kind of face the book's text is mostly in decides which of the
  // image's kinds a run is set in, so the faces are chosen again.
  choices_.body = layout::BodyClassOf(bundle_.Totals());
  fonts_.ReleaseFaces();
  static_cast<void>(Choose());
  ForgetBlocks();
  LogLine line;
  line.Text("book: ")
      .Text(names_[book_])
      .Text(": ")
      .Count(chapters_, " chapter", " chapters")
      .Text(", its body ")
      .Text(layout::BodyClassName(choices_.body))
      .Text("; read in the ")
      .Text(KindName(choices_.kind))
      .Text(" at ")
      .Number(setting_.Size())
      .Text(" px");
  stream_.SendText(line.View());
  if (!tour_ && ReadPlace()) {
    // Down from the place: the page shown when it was saved began there.
    Go({.chapter = left_.chapter, .entry = Entry::kDown, .place = {}, .direction = 1, .left = true});
    return;
  }
  Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
}

std::string BookViewer::PlacePath() const {
  std::string path(kPlaces);
  path += '/';
  path += names_[book_];
  return core::IsStoragePath(path) ? path : std::string();
}

bool BookViewer::ReadPlace() noexcept {
  const std::string path = PlacePath();
  if (path.empty()) {
    stream_.SendText("book: its name is too long for its place to be saved");
    return false;
  }
  epub::SavedPlace place;
  const epub::PlaceStatus status = places_.Read(path, place);
  if (status == epub::PlaceStatus::kNone) {
    return false;
  }
  LogLine line;
  if (status != epub::PlaceStatus::kOk) {
    line.Text("book: where it was left could not be read (")
        .Text(epub::PlaceStatusName(status))
        .Text(", ")
        .Text(core::StorageStatusName(places_.StoreStatus()))
        .Text("); from its start");
    stream_.SendText(line.View());
    return false;
  }
  const epub::BundleBook& book = bundle_.Book();
  if (!epub::PlaceIsOf(place, book) || place.chapter >= chapters_) {
    line.Text("book: the place saved is not one in this bundle's EPUB; from its start");
    stream_.SendText(line.View());
    return false;
  }
  // It stays saved as it was, until a page is shown elsewhere.
  hasSaved_ = true;
  saved_ = place;
  left_ = place;
  line.Text("book: where it was left: chapter ")
      .Number(place.chapter + 1)
      .Text(" at ")
      .Number(place.block)
      .Text("+")
      .Number(place.into);
  if (place.textRules != book.textRules) {
    line.Text(", imported under other text rules, found again by where in the source it began (")
        .Number(place.source)
        .Text(")");
  }
  stream_.SendText(line.View());
  return true;
}

void BookViewer::FindLeft() noexcept {
  goal_.left = false;
  if (left_.textRules == bundle_.Book().textRules) {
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

void BookViewer::KeepPlace() noexcept {
  // A page that could not be drawn as far as its first block is not known
  // well enough to be saved; nor is a page of nothing.
  if (tour_ || !hasPage_ || !sourceKnown_ || !bundle_.IsOpen()) {
    return;
  }
  epub::PlaceTheBook(bundle_.Book(), pending_);
  pending_.chapter = static_cast<std::uint32_t>(chapter_);
  pending_.block = page_.first.block;
  pending_.into = page_.first.into;
  pending_.source = source_;
  savePending_ = true;
  saveAtUs_ = clock_.NowUs() + kSaveAfterUs;
}

void BookViewer::SavePlace() noexcept {
  if (!savePending_) {
    return;
  }
  savePending_ = false;
  const epub::SavedPlace& place = pending_;
  if (hasSaved_ && place == saved_) {
    return;
  }
  const std::string path = PlacePath();
  if (path.empty()) {
    return;
  }
  const std::uint64_t began = clock_.NowUs();
  if (!placesMade_) {
    const core::StorageStatus made = storage_.MakeDirectory(kPlaces);
    placesMade_ = made == core::StorageStatus::kOk || made == core::StorageStatus::kExists;
  }
  const epub::PlaceStatus status = places_.Write(path, place);
  LogLine line;
  if (status != epub::PlaceStatus::kOk) {
    // Tried again for the next page shown.
    placesMade_ = false;
    line.Text("book: its place could not be saved (")
        .Text(epub::PlaceStatusName(status))
        .Text(", ")
        .Text(core::StorageStatusName(places_.StoreStatus()))
        .Text(")");
    stream_.SendText(line.View());
    return;
  }
  hasSaved_ = true;
  saved_ = place;
  ++placesSaved_;
  line.Text("book: its place is saved, chapter ")
      .Number(place.chapter + 1)
      .Text(" at ")
      .Number(place.block)
      .Text("+")
      .Number(place.into)
      .Text(", in ")
      .Number((clock_.NowUs() - began) / 1000)
      .Text(" ms");
  stream_.SendText(line.View());
}

void BookViewer::OnInput(const core::InputEvent& event) noexcept {
  if (state_ != State::kReady || sleepAsked_) {
    return;
  }
  if (event.button == core::Button::kConfirm) {
    // Let go without having been held, it is the next size; held, the
    // other kind of face.
    switch (event.kind) {
      case core::InputEventKind::kPress:
        confirmDown_ = true;
        confirmHeld_ = false;
        break;
      case core::InputEventKind::kHold:
        if (confirmDown_) {
          confirmHeld_ = true;
          asked_ = Asked::kKind;
          pressAsked_ = {.atUs = event.timeUs, .button = event.button};
        }
        break;
      case core::InputEventKind::kRelease:
        if (confirmDown_ && !confirmHeld_) {
          asked_ = Asked::kSize;
          pressAsked_ = {.atUs = event.timeUs, .button = event.button};
        }
        confirmDown_ = false;
        break;
    }
    return;
  }
  if (event.button == core::Button::kBack) {
    // Let go without having been held, it is the next book; held, the next
    // way lines are justified.
    switch (event.kind) {
      case core::InputEventKind::kPress:
        backDown_ = true;
        backHeld_ = false;
        break;
      case core::InputEventKind::kHold:
        if (backDown_) {
          backHeld_ = true;
          asked_ = Asked::kJustification;
          pressAsked_ = {.atUs = event.timeUs, .button = event.button};
        }
        break;
      case core::InputEventKind::kRelease:
        if (backDown_ && !backHeld_) {
          asked_ = Asked::kBook;
          pressAsked_ = {.atUs = event.timeUs, .button = event.button};
        }
        backDown_ = false;
        break;
    }
    return;
  }
  if (event.kind != core::InputEventKind::kPress) {
    return;
  }
  switch (event.button) {
    case core::Button::kDown:
      asked_ = Asked::kNextPage;
      break;
    case core::Button::kUp:
      asked_ = Asked::kPreviousPage;
      break;
    case core::Button::kRight:
      asked_ = Asked::kNextChapter;
      break;
    case core::Button::kLeft:
      asked_ = Asked::kPreviousChapter;
      break;
    default:
      return;
  }
  pressAsked_ = {.atUs = event.timeUs, .button = event.button};
}

bool BookViewer::TakeAsked() noexcept {
  const Asked asked = asked_;
  asked_ = Asked::kNothing;
  if (asked == Asked::kNothing) {
    return false;
  }
  // The page it leads to, if any, was asked for by its press.
  press_ = pressAsked_;
  pressAsked_ = {};
  // A page that is being drawn, whose pictures are being made, or whose
  // rows are being written, is given up for what was asked.
  const bool writing = panel_.Writing() || phase_ == Phase::kPicturing;
  const bool drawing = phase_ == Phase::kDrawing;
  Goal goal;
  bool go = false;
  bool again = false;  // The page shown is set again, about where it began.
  switch (asked) {
    case Asked::kNothing:
      break;
    case Asked::kNextPage:
      if (hasPage_) {
        // After a chapter's last line there is nothing, which looking for a
        // page there finds, and the chapter after is gone on to.
        goal = Goal{.chapter = chapter_, .entry = Entry::kDown, .place = page_.next, .direction = 1};
        go = true;
      }
      break;
    case Asked::kPreviousPage:
      if (hasPage_) {
        // Before a chapter's first line there is the chapter before; before
        // the first chapter there is none, which looking for it finds.
        goal = page_.first == ChapterPlace{}
                   ? Goal{.chapter = chapter_ - 1, .entry = Entry::kEnd, .place = {}, .direction = -1}
                   : Goal{.chapter = chapter_, .entry = Entry::kUp, .place = page_.first, .direction = -1};
        go = true;
      }
      break;
    case Asked::kNextChapter:
      if (hasPage_) {
        goal = Goal{.chapter = chapter_ + 1, .entry = Entry::kStart, .place = {}, .direction = 1};
        go = true;
      }
      break;
    case Asked::kPreviousChapter:
      if (hasPage_) {
        goal = Goal{.chapter = chapter_ - 1, .entry = Entry::kStart, .place = {}, .direction = -1};
        go = true;
      }
      break;
    case Asked::kSize: {
      const std::span<const std::uint16_t> steps = setting_.Steps();
      if (steps.size() > 1) {
        const std::size_t at =
            static_cast<std::size_t>(std::find(steps.begin(), steps.end(), setting_.Size()) - steps.begin());
        choices_.size = steps[(at + 1) % steps.size()];
        again = true;
      }
      break;
    }
    case Asked::kKind: {
      const draw::FaceRole was = choices_.kind;
      choices_.kind = was == draw::FaceRole::kSerif ? draw::FaceRole::kSans : draw::FaceRole::kSerif;
      if (Choose()) {
        again = true;
      } else {
        // The image has no face of the other kind to read in: the setting is
        // put back as it was.
        choices_.kind = was;
        static_cast<void>(Choose());
      }
      break;
    }
    case Asked::kJustification: {
      // Where lines break is the same however they are justified: the page
      // shown is drawn again.
      choices_.justification =
          choices_.justification == layout::Justification::kRagged      ? layout::Justification::kAsTheBook
          : choices_.justification == layout::Justification::kAsTheBook ? layout::Justification::kJustified
                                                                        : layout::Justification::kRagged;
      static_cast<void>(Choose());
      ForgetBlocks();
      LogLine line;
      line.Text("book: lines justified: ").Text(layout::JustificationName(choices_.justification));
      stream_.SendText(line.View());
      if (hasPage_) {
        goal = Goal{.chapter = chapter_, .entry = Entry::kAbout, .place = page_.first, .direction = 0};
        go = true;
      }
      break;
    }
    case Asked::kBook:
      if (!names_.empty()) {
        if (writing) {
          panel_.GiveUp();
        }
        // The page last shown is where this book was left, if it was not
        // saved yet.
        SavePlace();
        flight_ = asked;
        OpenBook((book_ + 1) % names_.size());
        return true;
      }
      break;
  }
  if (again) {
    // Every face held is of the size or the kind left behind.
    fonts_.ReleaseFaces();
    static_cast<void>(Choose());
    ForgetBlocks();
    LogLine line;
    line.Text("book: read in the ").Text(KindName(choices_.kind)).Text(" at ").Number(setting_.Size()).Text(" px");
    stream_.SendText(line.View());
    if (hasPage_) {
      goal = Goal{.chapter = chapter_, .entry = Entry::kAbout, .place = page_.first, .direction = 0};
      go = true;
    }
  }
  if (!go) {
    if (tour_ && !tourDone_) {
      TourOn();
    }
    return false;
  }
  if (writing) {
    panel_.GiveUp();
  }
  if (writing || drawing) {
    needsShow_ = true;
  }
  openUs_ = 0;
  pagedUs_ = 0;
  drawnUs_ = 0;
  cameAhead_ = false;
  flight_ = asked;
  if (asked == Asked::kNextPage && TakeAhead(goal)) {
    return true;
  }
  Go(goal);
  return true;
}

bool BookViewer::SameWay(Asked asked, Asked before) noexcept {
  return asked == before && (asked == Asked::kNextPage || asked == Asked::kPreviousPage ||
                             asked == Asked::kNextChapter || asked == Asked::kPreviousChapter);
}

bool BookViewer::OtherWay(Asked asked, Asked before) noexcept {
  return (asked == Asked::kNextPage && before == Asked::kPreviousPage) ||
         (asked == Asked::kPreviousPage && before == Asked::kNextPage) ||
         (asked == Asked::kNextChapter && before == Asked::kPreviousChapter) ||
         (asked == Asked::kPreviousChapter && before == Asked::kNextChapter);
}

bool BookViewer::FromShown() const noexcept {
  // A book's first page was asked for from no page of it, even where the
  // book is the one on the panel again.
  return hasShown_ && shownBook_ == book_ && flight_ != Asked::kBook;
}

bool BookViewer::TakeOver() noexcept {
  // Drawn, and its pictures being made or its rows written.
  const bool drawn = phase_ == Phase::kPicturing || phase_ == Phase::kShowing;
  if (!FromShown()) {
    // There is no page of the book to come back to: the book after is
    // gone to at once, and anything else is done from the page on its way
    // once it is drawn.
    return (asked_ == Asked::kBook || drawn) && TakeAsked();
  }
  if (SameWay(asked_, flight_) && (phase_ == Phase::kSeeking || phase_ == Phase::kPaging)) {
    // Where the page after the one on its way begins is known once that
    // one is set; it is then gone past, at the turn that would have begun
    // drawing it.
    return false;
  }
  if (OtherWay(asked_, flight_)) {
    asked_ = Asked::kNothing;
    pressAsked_ = {};
    BackToShown();
    // The page that stays is the one whose line was said last.
    stream_.SendText("book: the page on its way is given up for the press the other way");
    return true;
  }
  // From the page on its way if it is set, and from the page shown if not,
  // which is what page_ is.
  return TakeAsked();
}

void BookViewer::BackToShown() noexcept {
  // Nothing of it is on the panel.
  panel_.GiveUp();
  pictures_->Clear();
  page_ = shownPage_;
  chapter_ = shownChapter_;
  hasPage_ = true;
  needsShow_ = false;
  lineCount_ = 0;
  press_ = {};
  flight_ = Asked::kNothing;
  phase_ = Phase::kIdle;
}

// ---- Setting the page after the one shown ahead ----

bool BookViewer::AheadWanted() const noexcept {
  if ((ahead_ != Ahead::kNone && ahead_ != Ahead::kSetting) || !hasPage_ || needsShow_ || sleepAsked_ ||
      !chapterOpen_ || openChapter_ != chapter_ || (asked_ != Asked::kNothing && asked_ != Asked::kNextPage)) {
    return false;
  }
  switch (phase_) {
    case Phase::kIdle:
      return true;
    case Phase::kShowing:
      // Faces are given up only once the panel has let go of the page
      // shown, which may be drawn from them until then.
      return ahead_ == Ahead::kSetting || fonts_.Held() <= kKeptFaces;
    case Phase::kOpeningBook:
    case Phase::kSeeking:
    case Phase::kPaging:
    case Phase::kDrawing:
    case Phase::kPicturing:
      break;
  }
  return false;
}

void BookViewer::AheadStep(std::uint64_t until) noexcept {
  const std::uint64_t began = clock_.NowUs();
  if (ahead_ == Ahead::kNone) {
    // The page after a chapter's last is the first of another chapter,
    // which is not opened ahead.
    if (page_.next == pager_->End()) {
      ahead_ = Ahead::kDone;
      return;
    }
    // As BeginPaging() does, so that the page is set as it would be after
    // the press.
    KeepFewFaces();
    if (pager_->BeginDown(page_.next, choices_.pageHeight) != PagerStatus::kOk) {
      ahead_ = Ahead::kDone;
      return;
    }
    ahead_ = Ahead::kSetting;
    aheadChapter_ = chapter_;
    aheadFrom_ = page_.next;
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

bool BookViewer::TakeAhead(const Goal& goal) noexcept {
  if ((ahead_ != Ahead::kSetting && ahead_ != Ahead::kSet) || aheadChapter_ != goal.chapter ||
      aheadFrom_ != goal.place || !chapterOpen_ || openChapter_ != goal.chapter) {
    return false;
  }
  const bool set = ahead_ == Ahead::kSet;
  DropAhead();
  goal_ = goal;
  cameAhead_ = true;
  cameAheadUs_ = aheadUs_;
  phase_ = Phase::kPaging;
  if (set) {
    PagingDone();
  }
  return true;
}

void BookViewer::KeepFewFaces() noexcept {
  // The setting holds each face a page asks for and gives none up. The
  // page before has been shown, or is to be made again.
  if (fonts_.Held() > kKeptFaces) {
    fonts_.ReleaseFaces();
    setting_.Forget();
  }
}

void BookViewer::ForgetBlocks() noexcept {
  pager_->Forget();
  DropAhead();
}

bool BookViewer::WorkWaiting() const noexcept {
  if (state_ != State::kReady) {
    return false;
  }
  switch (phase_) {
    case Phase::kIdle:
      return asked_ != Asked::kNothing || AheadWanted();
    case Phase::kOpeningBook:
    case Phase::kSeeking:
    case Phase::kPaging:
    case Phase::kDrawing:
    case Phase::kPicturing:
      return true;
    case Phase::kShowing:
      return panel_.WorkWaiting() || AheadWanted();
  }
  return false;
}

void BookViewer::Tick() noexcept {
  if (state_ != State::kReady) {
    return;
  }
  const std::uint64_t now = clock_.NowUs();
  const std::uint64_t until = now + kSliceUs;
  // A press while a page is on its way is done at once where it can be.
  if (asked_ != Asked::kNothing &&
      (phase_ == Phase::kOpeningBook || phase_ == Phase::kSeeking || phase_ == Phase::kPaging ||
       phase_ == Phase::kDrawing || phase_ == Phase::kPicturing || (phase_ == Phase::kShowing && panel_.Writing())) &&
      TakeOver()) {
    return;
  }
  switch (phase_) {
    case Phase::kIdle: {
      const bool busy = panel_.Busy(now);
      if (busy && panel_.Failed()) {
        Fail();
        return;
      }
      if (!busy) {
        if (sleepAsked_) {
          // Where the book was left, before the device sleeps.
          SavePlace();
          // The voltages, if they are up, go off first.
          if (display_.Sleep()) {
            state_ = State::kAsleep;
          } else if (display_.Failed()) {
            Fail();
          }
          return;
        }
        if (TakeAsked()) {
          return;
        }
        if (savePending_ && now >= saveAtUs_) {
          SavePlace();
        }
      }
      if (AheadWanted()) {
        AheadStep(clock_.NowUs() + kAheadSliceUs);
      }
      return;
    }

    case Phase::kOpeningBook: {
      bool more = true;
      do {
        more = bundle_.Step();
      } while (more && clock_.NowUs() < until);
      openUs_ += clock_.NowUs() - now;
      if (!more) {
        BookOpened();
      }
      return;
    }

    case Phase::kSeeking:
      do {
        SeekStep();
      } while (phase_ == Phase::kSeeking && clock_.NowUs() < until);
      openUs_ += clock_.NowUs() - now;
      return;

    case Phase::kPaging: {
      bool more = true;
      do {
        more = pager_->Step();
      } while (more && clock_.NowUs() < until);
      pagedUs_ += clock_.NowUs() - now;
      if (!more) {
        PagingDone();
      }
      return;
    }

    case Phase::kDrawing: {
      bool done = false;
      do {
        done = DrawStep();
      } while (!done && clock_.NowUs() < until);
      const std::uint64_t after = clock_.NowUs();
      drawnUs_ += after - now;
      if (done) {
        Drawn();
      }
      return;
    }

    case Phase::kPicturing: {
      bool more = true;
      do {
        more = pictures_->Step();
      } while (more && clock_.NowUs() < until);
      const std::uint64_t after = clock_.NowUs();
      picturedUs_ += after - now;
      if (!more) {
        SayPictures();
        ShowDrawn();
      }
      return;
    }

    case Phase::kShowing:
      switch (panel_.Tick(until, asked_ != Asked::kNothing || sleepAsked_)) {
        case GlyphPanel::Turn::kShown:
          Finished();
          return;
        case GlyphPanel::Turn::kFailed:
          Fail();
          return;
        case GlyphPanel::Turn::kWaiting:
          // The panel is busy with nothing to be written now: the page
          // after is set ahead meanwhile.
          if (AheadWanted()) {
            AheadStep(std::min(until, clock_.NowUs() + kAheadSliceUs));
          }
          return;
        case GlyphPanel::Turn::kIdle:
        case GlyphPanel::Turn::kWorking:
          return;
      }
      return;
  }
}

void BookViewer::Sleep() noexcept {
  if (state_ == State::kReady) {
    sleepAsked_ = true;
  }
}

// ---- Looking for a page ----

void BookViewer::Go(const Goal& goal) noexcept {
  // The pager is given other work.
  DropAhead();
  goal_ = goal;
  seek_ = Seek::kRecord;
  phase_ = Phase::kSeeking;
}

void BookViewer::SeekStep() noexcept {
  switch (seek_) {
    case Seek::kRecord: {
      // One before the first chapter is one past every chapter, as a count
      // that cannot go below nothing has it.
      if (goal_.chapter >= chapters_) {
        Stay();
        return;
      }
      if (chapterOpen_ && openChapter_ == goal_.chapter) {
        seek_ = Seek::kBegin;
        return;
      }
      if (const epub::BundleStatus status = bundle_.ReadChapter(goal_.chapter, record_);
          status != epub::BundleStatus::kOk) {
        LogLine line;
        line.Text("book: the record of chapter ")
            .Number(goal_.chapter + 1)
            .Text(" could not be read (")
            .Text(epub::BundleStatusName(status))
            .Text(")");
        stream_.SendText(line.View());
        Advance();
        return;
      }
      // A document that was not imported, or has nothing in it, is no
      // chapter to show.
      if ((record_.state != ChapterState::kWhole && record_.state != ChapterState::kCutShort) ||
          record_.segmentBytes == 0 || record_.blocks == 0) {
        Advance();
        return;
      }
      chapterOpen_ = false;
      if (const SegmentStatus status = reader_.BeginOpen(file_, record_); status != SegmentStatus::kOk) {
        LogLine line;
        line.Text("book: chapter ")
            .Number(goal_.chapter + 1)
            .Text(" could not be opened (")
            .Text(epub::SegmentStatusName(status))
            .Text(")");
        stream_.SendText(line.View());
        Advance();
        return;
      }
      seek_ = Seek::kOpen;
      return;
    }

    case Seek::kOpen:
      if (reader_.Step()) {
        return;
      }
      if (reader_.Status() != SegmentStatus::kOk || reader_.Blocks() == 0) {
        LogLine line;
        line.Text("book: chapter ")
            .Number(goal_.chapter + 1)
            .Text(" could not be opened (")
            .Text(epub::SegmentStatusName(reader_.Status()))
            .Text(")");
        stream_.SendText(line.View());
        Advance();
        return;
      }
      chapterOpen_ = true;
      openChapter_ = goal_.chapter;
      setting_.HyphenateIn(
          layout::ChapterHyphenators({hyphenators_.get(), hyphenatorCount_}, defaultLanguage_, bookLanguage_, reader_));
      ForgetBlocks();
      seek_ = Seek::kBegin;
      return;

    case Seek::kLeft:
      if (reader_.Step()) {
        return;
      }
      if (reader_.Status() == SegmentStatus::kOk) {
        const epub::PlaceInChapter place = epub::PlaceFromSource(left_, reader_.Place(), reader_.Blocks());
        goal_.place = ChapterPlace{.block = place.block, .into = place.into};
      } else {
        goal_.place = {};
      }
      seek_ = Seek::kBegin;
      return;

    case Seek::kBegin:
      if (goal_.left) {
        FindLeft();
        return;
      }
      BeginPaging();
      return;
  }
}

void BookViewer::Advance() noexcept {
  if (goal_.direction == 0) {
    // The page that was shown cannot be made again.
    EmptyPage("the page could not be set");
    return;
  }
  // Going back for a page comes into a chapter at its end; going to a
  // chapter, back or forward, at its start.
  goal_.entry = goal_.direction > 0 || goal_.entry == Entry::kStart ? Entry::kStart : Entry::kEnd;
  goal_.chapter = goal_.direction > 0 ? goal_.chapter + 1 : goal_.chapter - 1;
  goal_.place = {};
  goal_.left = false;
  // A page set ahead that came to nothing: the page now looked for is not.
  cameAhead_ = false;
  seek_ = Seek::kRecord;
  phase_ = Phase::kSeeking;
}

void BookViewer::Stay() noexcept {
  if (!hasPage_) {
    EmptyPage("no chapter of it has anything to show");
    return;
  }
  LogLine line;
  line.Text("book: nothing ")
      .Text(goal_.direction < 0 ? "before" : "after")
      .Text(" chapter ")
      .Number(chapter_ + 1)
      .Text(" to show");
  stream_.SendText(line.View());
  if (needsShow_) {
    // The page was given up, or gone past, for what was asked: it is made
    // again, asked for by nothing.
    flight_ = Asked::kNothing;
    Go({.chapter = chapter_, .entry = Entry::kDown, .place = page_.first, .direction = 0});
    return;
  }
  phase_ = Phase::kIdle;
  if (tour_ && !tourDone_) {
    TourOn();
  }
}

void BookViewer::EmptyPage(std::string_view why) noexcept {
  LogLine line;
  line.Text("book: ").Text(names_[book_]).Text(": nothing to show (").Text(why).Text(")");
  stream_.SendText(line.View());
  hasPage_ = false;
  needsShow_ = false;
  lineCount_ = 0;
  panel_.Clear();
  panel_.Show(GlyphPanel::Change::kAnew, press_);
  phase_ = Phase::kShowing;
}

void BookViewer::BeginPaging() noexcept {
  KeepFewFaces();
  lineCount_ = 0;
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
    Advance();
    return;
  }
  phase_ = Phase::kPaging;
}

void BookViewer::PagingDone() noexcept {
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
    Advance();
    return;
  }
  const layout::ChapterPage& page = pager_->Page();
  if (!page.found || page.lines == 0) {
    // Nothing above a chapter's first line, and nothing from its end on.
    Advance();
    return;
  }
  page_ = page;
  chapter_ = goal_.chapter;
  // Drawn from a copy, so that the pager can set the page after while this
  // one is drawn and shown.
  const std::span<const ChapterLine> lines = pager_->Lines();
  std::copy(lines.begin(), lines.end(), lines_.get());
  lineCount_ = lines.size();
  hasPage_ = true;
  DropAhead();
  // A press the same way as the one this page was asked for by, waiting
  // for where it ends, goes past it before anything of it is drawn: the
  // next turn begins with it (TakeOver()).
  BeginDrawing();
}

// ---- Drawing the page ----

void BookViewer::BeginDrawing() noexcept {
  panel_.Clear();
  pictures_->Clear();
  picturesLeftOut_ = 0;
  picturedUs_ = 0;
  sourceKnown_ = false;
  lineAt_ = 0;
  lineOpen_ = false;
  readerPlaced_ = false;
  drawFailed_ = false;
  text_ = {};
  draw_ = Draw::kGo;
  letterAt_ = 0;
  lettersLeftOut_ = 0;
  markersLeftOut_ = 0;
  rulesLeftOut_ = 0;
  linesLeftOut_ = 0;
  inkAt_ = 0;
  inkThickness_ = 0;
  phase_ = Phase::kDrawing;
}

bool BookViewer::DrawFailed(SegmentStatus status) noexcept {
  LogLine line;
  line.Text("book: chapter ")
      .Number(chapter_ + 1)
      .Text(" could not be read again (")
      .Text(epub::SegmentStatusName(status))
      .Text("); the page is shown as far as it was");
  stream_.SendText(line.View());
  drawFailed_ = true;
  return true;
}

bool BookViewer::DrawStep() noexcept {
  if (lineAt_ >= lineCount_ || drawFailed_) {
    return true;
  }
  const std::uint32_t wanted = lines_[lineAt_].block;
  switch (draw_) {
    case Draw::kGo: {
      if (readerPlaced_ && readerAt_ == wanted) {
        draw_ = Draw::kHead;
        return false;
      }
      // By the index; or, for a block past the last that is indexed, from
      // that one on.
      const std::uint32_t indexed = reader_.IndexedBlocks();
      if (indexed == 0) {
        return DrawFailed(SegmentStatus::kDamaged);
      }
      readerPlaced_ = false;
      readerAt_ = std::min(wanted, indexed - 1);
      if (const SegmentStatus status = reader_.BeginFindBlock(readerAt_); status != SegmentStatus::kOk) {
        return DrawFailed(status);
      }
      draw_ = Draw::kFinding;
      return false;
    }

    case Draw::kFinding: {
      if (reader_.Step()) {
        return false;
      }
      if (reader_.Status() != SegmentStatus::kOk) {
        return DrawFailed(reader_.Status());
      }
      const epub::SegmentPlace& place = reader_.Place();
      if (!place.found || place.atEnd) {
        return DrawFailed(SegmentStatus::kDamaged);
      }
      if (lineAt_ == 0) {
        // Where the page's first block began in the source, which its
        // place is saved with: or, for a block past the last that is
        // indexed, where that one began.
        source_ = place.source;
        sourceKnown_ = true;
      }
      if (const SegmentStatus status = reader_.Seek(place); status != SegmentStatus::kOk) {
        return DrawFailed(status);
      }
      readerPlaced_ = true;
      draw_ = readerAt_ == wanted ? Draw::kHead : Draw::kPassHead;
      return false;
    }

    case Draw::kPassHead: {
      epub::SegmentBlock head;
      const SegmentStatus status = reader_.ReadBlock(head);
      if (status == SegmentStatus::kOk) {
        draw_ = Draw::kPassItems;
      } else if (status != SegmentStatus::kMore) {
        return DrawFailed(status);
      }
      return false;
    }

    case Draw::kPassItems: {
      epub::SegmentItem item;
      const SegmentStatus status = reader_.NextItem(item);
      if (status == SegmentStatus::kMore) {
        return false;
      }
      if (status != SegmentStatus::kOk) {
        return DrawFailed(status);
      }
      if (item.kind == ItemKind::kEnd) {
        ++readerAt_;
        draw_ = readerAt_ == wanted ? Draw::kHead : Draw::kPassHead;
      }
      return false;
    }

    case Draw::kHead: {
      const SegmentStatus status = reader_.ReadBlock(head_);
      if (status == SegmentStatus::kMore) {
        return false;
      }
      if (status != SegmentStatus::kOk) {
        return DrawFailed(status);
      }
      readerPlaced_ = false;
      block_ = wanted;
      BlockBegun();
      draw_ = Draw::kItems;
      return false;
    }

    case Draw::kItems: {
      epub::SegmentItem item;
      const SegmentStatus status = reader_.NextItem(item);
      if (status == SegmentStatus::kMore) {
        return false;
      }
      if (status != SegmentStatus::kOk) {
        return DrawFailed(status);
      }
      switch (item.kind) {
        case ItemKind::kText:
          text_ = item.text;
          blockSeen_ = blockSeen_ || !text_.empty();
          if (capital_.Gathering() && !text_.empty()) {
            // The capital's characters are drawn beside the lines, and not
            // in the first: they are gone past.
            const std::size_t before = text_.size();
            capital_.Take(text_);
            characters_ += static_cast<std::uint32_t>(before - text_.size());
            if (!capital_.Gathering()) {
              CapitalSettled();
            }
          }
          if (!text_.empty()) {
            GoOn(Draw::kText);
          }
          break;
        case ItemKind::kStyle: {
          // A change of style after the capital's first character ends it.
          if (capital_.Gathering() && capital_.Started()) {
            CapitalSettled();
          }
          layout::RunMeasures run;
          setting_.MeasureRun(head_, item.style, run);
          style_ = run.style;
          marks_ = static_cast<std::uint8_t>(((item.style.bits & epub::kTextUnderline) != 0 ? kUnderlined : 0U) |
                                             ((item.style.bits & epub::kTextLineThrough) != 0 ? kStruck : 0U));
          if (capital_.Gathering()) {
            capital_.Under(item.style);
          }
          break;
        }
        case ItemKind::kPicture:
          if (capital_.Gathering()) {
            CapitalSettled();
          }
          // As the pager set it: as high as the picture, in a block that is
          // one and where it comes first, and otherwise one character.
          if (head_.kind == static_cast<std::uint8_t>(epub::SegmentBlockKind::kPicture) && !blockSeen_) {
            blockSeen_ = true;
            PlacePicture(item);
            break;
          }
          blockSeen_ = true;
          text_ = std::string_view(&kPictureByte, 1);
          GoOn(Draw::kText);
          break;
        case ItemKind::kEnd:
          if (capital_.Gathering()) {
            CapitalSettled();
          }
          BlockOver();
          readerPlaced_ = true;
          readerAt_ = block_ + 1;
          GoOn(Draw::kGo);
          break;
        case ItemKind::kLinkStart:
        case ItemKind::kLinkEnd:
          break;
      }
      return false;
    }

    case Draw::kText: {
      const std::size_t take = std::min(text_.size(), kFeedBytes);
      Feed(text_.substr(0, take));
      text_.remove_prefix(take);
      if (text_.empty()) {
        draw_ = Draw::kItems;
      }
      return false;
    }

    case Draw::kLetter:
      FillStep();
      return false;
  }
  return true;
}

void BookViewer::BlockBegun() noexcept {
  // Asked as the pager asked: of the block's record, and then of the run
  // that says nothing, so that each run is given the face it was set in.
  layout::BlockMeasures measures;
  setting_.MeasureBlock(head_, measures);
  place_ = setting_.PlaceOf(head_);
  lineHeight_ = measures.lineHeight;
  layout::RunMeasures run;
  setting_.MeasureRun(head_, epub::RunStyle{}, run);
  style_ = run.style;
  ownStyle_ = run.style;
  marks_ = 0;
  characters_ = 0;
  lineOpen_ = false;
  blockSeen_ = false;
  // Its capital is wanted only where the pager set lines of the page
  // beside it.
  dropped_ = false;
  capital_.Begin(head_);
  if (lineAt_ >= lineCount_ || lines_[lineAt_].block != block_ || lines_[lineAt_].beside == 0) {
    capital_.End();
  }
}

void BookViewer::CapitalSettled() noexcept {
  capital_.End();
  dropped_ = capital_.Started() && setting_.Dropped(head_, capital_.Run(), capital_.Capital(), letter_);
  // It is drawn where the block's first line is on the page, which is the
  // next to be drawn.
  if (!dropped_ || lineAt_ >= lineCount_ || lines_[lineAt_].block != block_ ||
      !lines_[lineAt_].Is(layout::kLineFirst) || lineOpen_) {
    return;
  }
  const ChapterLine& first = lines_[lineAt_];
  // At the side of the block lines start from, as a book's floated first
  // letter is, where the first line would have begun but for its indent.
  const std::int32_t left = margin_ + place_.restLeft;
  letterLeft_ = head_.style.direction != 0 ? left + place_.restWidth - letter_.ink : left;
  const std::uint32_t top = std::min<std::uint32_t>(first.top, choices_.pageHeight);
  letterBaseline_ = margin_ + static_cast<std::int32_t>(top) + setting_.Baseline(head_, lineHeight_) + letter_.below;
  letterGlyph_ = 0;
  filling_ = false;
  fillUs_ = 0;
  afterLetter_ = draw_;
  draw_ = Draw::kLetter;
}

void BookViewer::GoOn(Draw next) noexcept {
  if (draw_ == Draw::kLetter) {
    afterLetter_ = next;
  } else {
    draw_ = next;
  }
}

void BookViewer::FillStep() noexcept {
  const std::uint64_t began = clock_.NowUs();
  if (letterGlyph_ >= letter_.glyphs) {
    LogLine line;
    line.Text("book: a capital dropped beside ")
        .Number(letter_.lines)
        .Text(" lines, ")
        .Number(letter_.ink)
        .Text(" pixels across at ")
        .Number(static_cast<std::uint32_t>(letter_.size / draw::kFixedOne))
        .Text(" to the em: filled in ")
        .Number(fillUs_)
        .Text(" us");
    stream_.SendText(line.View());
    draw_ = afterLetter_;
    return;
  }
  if (!filling_) {
    const std::span<std::uint8_t> room(letters_.get() + letterAt_, kLetterBytes - letterAt_);
    const draw::LetterStatus status =
        painter_->Begin(letter_.glyph[letterGlyph_], letter_.face.Units(), letter_.size, room);
    if (status != draw::LetterStatus::kOk) {
      lettersLeftOut_ += status == draw::LetterStatus::kNoMemory ? 1 : 0;
      ++letterGlyph_;
      fillUs_ += clock_.NowUs() - began;
      return;
    }
    filling_ = true;
  }
  if (!painter_->Step()) {
    filling_ = false;
    const draw::LetterMeasures& measures = painter_->Measures();
    if (painter_->Status() == draw::LetterStatus::kOk) {
      panel_.PlaceOwn(letterAt_, measures.width, measures.height,
                      letterLeft_ + letter_.pen[letterGlyph_] + measures.left, letterBaseline_ - measures.top);
      letterAt_ += static_cast<std::uint32_t>(draw::PictureBytes(measures.width, measures.height));
    }
    ++letterGlyph_;
  }
  fillUs_ += clock_.NowUs() - began;
}

void BookViewer::Feed(std::string_view text) noexcept {
  while (!text.empty() && lineAt_ < lineCount_ && lines_[lineAt_].block == block_) {
    const ChapterLine& line = lines_[lineAt_];
    if (!lineOpen_) {
      if (line.begin > characters_) {
        // What comes before the line: the lines above the page, or what the
        // line before ended at.
        const std::size_t skip = std::min<std::size_t>(text.size(), line.begin - characters_);
        text.remove_prefix(skip);
        characters_ += static_cast<std::uint32_t>(skip);
        if (line.begin > characters_) {
          return;
        }
      }
      OpenLine(line);
    }
    const std::size_t take = line.end > characters_ ? std::min<std::size_t>(text.size(), line.end - characters_) : 0;
    placer_.Add(text.substr(0, take), style_, marks_);
    text.remove_prefix(take);
    characters_ += static_cast<std::uint32_t>(take);
    if (characters_ >= line.end) {
      CloseLine(line);
    }
  }
  characters_ += static_cast<std::uint32_t>(text.size());
}

void BookViewer::BlockOver() noexcept {
  // A line with nothing on it, and one that says it holds more than the
  // block has.
  while (lineAt_ < lineCount_ && lines_[lineAt_].block == block_) {
    const ChapterLine& line = lines_[lineAt_];
    if (!lineOpen_) {
      OpenLine(line);
    }
    CloseLine(line);
  }
}

void BookViewer::OpenLine(const ChapterLine& line) noexcept {
  textLines_ = {};
  const bool first = line.Is(layout::kLineFirst);
  std::int32_t available = first ? place_.firstWidth : place_.restWidth;
  std::int32_t pen = margin_ + (first ? place_.firstLeft : place_.restLeft);
  // A line beside a dropped capital is as wide as the block's lines after
  // its first less the capital, at the side lines start from: the first
  // line has no indent.
  const bool beside = line.beside != 0 && dropped_;
  if (beside) {
    available = std::max<std::int32_t>(place_.restWidth - letter_.width, 0);
    pen = margin_ + place_.restLeft + (head_.style.direction != 0 ? 0 : letter_.width);
  }
  if (line.room != 0) {
    // In a row of a table set side by side: in its cell's columns, the
    // first line as much narrower as the block's is.
    const std::int32_t indent = first ? std::max<std::int32_t>(place_.restWidth - place_.firstWidth, 0) : 0;
    available = std::max<std::int32_t>((line.room / layout::FaceMeasure::kUnitsToAPixel) - indent, 0);
    pen = margin_ + (line.left / layout::FaceMeasure::kUnitsToAPixel) + (head_.style.direction != 0 ? 0 : indent);
  }
  const auto width = static_cast<std::int32_t>(line.width / layout::FaceMeasure::kUnitsToAPixel);
  const std::int32_t over = std::max<std::int32_t>(available - width, 0);
  std::uint32_t spread = 0;
  switch (place_.align) {
    case layout::LineAlign::kLeft:
      break;
    case layout::LineAlign::kRight:
      pen += over;
      break;
    case layout::LineAlign::kCentre:
      pen += over / 2;
      break;
    case layout::LineAlign::kJustified:
      // What is over goes between the words, but not of a line that ends
      // its paragraph or is too wide already.
      if (!line.Is(layout::kLineLast) && !line.Is(layout::kLineOverfull) && line.spaces > 0) {
        spread = static_cast<std::uint32_t>(over);
      }
      break;
  }
  const std::uint32_t top = std::min<std::uint32_t>(line.top, choices_.pageHeight);
  // The last line beside a capital may be higher than the block's lines, its
  // text at the top of it.
  baseline_ = margin_ + static_cast<std::int32_t>(top) + setting_.Baseline(head_, beside ? lineHeight_ : line.height);
  if (first && line.room == 0 && (head_.style.has & epub::kBlockMarker) != 0) {
    PlaceMarker();
  }
  if (head_.kind == static_cast<std::uint8_t>(epub::SegmentBlockKind::kRule)) {
    PlaceRule(line, top);
  }
  placer_.Begin(*this, pen, spread, line.spaces);
  lineOpen_ = true;
}

void BookViewer::PlaceMarker() noexcept {
  layout::ListMarker marker;
  if (!setting_.Marker(head_, ownStyle_, marker)) {
    return;
  }
  const std::int32_t pen = margin_ + marker.pen;
  if (!marker.picture) {
    placer_.Begin(*this, pen, 0, 0);
    placer_.Add(marker.Text(), marker.style);
    placer_.End(false);
    return;
  }
  const std::size_t bytes = draw::PictureBytes(marker.width, marker.height);
  if (letterAt_ + bytes > kLetterBytes) {
    ++markersLeftOut_;
    return;
  }
  if (draw::PaintMarker(marker.shape, marker.width, marker.height, {letters_.get() + letterAt_, bytes})) {
    panel_.PlaceOwn(letterAt_, marker.width, marker.height, pen + marker.left, baseline_ - marker.top);
    letterAt_ += static_cast<std::uint32_t>(bytes);
  }
}

void BookViewer::PlaceRule(const ChapterLine& line, std::uint32_t top) noexcept {
  layout::RuleLine rule;
  if (!setting_.Rule(head_, line.height, line.left, line.room, rule)) {
    return;
  }
  if (!PlaceInk(margin_ + rule.left, margin_ + static_cast<std::int32_t>(top) + rule.top, rule.width, rule.thickness)) {
    ++rulesLeftOut_;
  }
}

bool BookViewer::PlaceInk(std::int32_t left, std::int32_t top, std::uint32_t width, std::uint8_t thickness) noexcept {
  if (width == 0 || thickness == 0) {
    return true;
  }
  // The page's strip: all ink, as wide as a picture may be, and as thick as
  // the thickest line asked for so far; a thinner or shorter piece of it is
  // as much ink, its first bytes read as a picture of that size.
  if (thickness > inkThickness_) {
    const std::size_t bytes = draw::PictureBytes(UINT8_MAX, thickness);
    if (letterAt_ + bytes > kLetterBytes) {
      return false;
    }
    std::fill_n(letters_.get() + letterAt_, bytes, std::uint8_t{0xFF});
    inkAt_ = letterAt_;
    inkThickness_ = thickness;
    letterAt_ += static_cast<std::uint32_t>(bytes);
  }
  // Placed again along the line as many times as it takes; the last where
  // the line ends, over the one before.
  const auto piece = static_cast<std::uint8_t>(std::min<std::uint32_t>(width, UINT8_MAX));
  for (std::uint32_t done = 0; done < width; done += piece) {
    const std::uint32_t at = std::min<std::uint32_t>(done, width - piece);
    panel_.PlaceOwn(inkAt_, piece, thickness, left + static_cast<std::int32_t>(at), top);
  }
  return true;
}

void BookViewer::CloseLine(const ChapterLine& line) noexcept {
  placer_.End(line.Is(layout::kLineHyphen));
  EndTextLine(0);
  EndTextLine(1);
  lineOpen_ = false;
  ++lineAt_;
}

void BookViewer::OnStep(const layout::GlyphSink::Step& step) noexcept {
  for (std::size_t kind = 0; kind < textLines_.size(); ++kind) {
    TextLine& line = textLines_[kind];
    if ((step.marks & (kind == 0 ? kUnderlined : kStruck)) == 0) {
      // Text without it ends the stretch that has it.
      if (step.to != step.from) {
        EndTextLine(kind);
      }
      continue;
    }
    if (line.open && step.from == line.spaced) {
      // It goes on: past a glyph, or past a space that a glyph after it
      // would take it over.
      line.spaced = step.to;
      if (!step.space) {
        line.to = step.to;
      }
      continue;
    }
    EndTextLine(kind);
    // A stretch begins with a glyph, not a space.
    if (!step.space) {
      line = {
          .open = true, .from = step.from, .to = step.to, .spaced = step.to, .style = step.style, .rise = step.rise};
    }
  }
}

void BookViewer::EndTextLine(std::size_t kind) noexcept {
  TextLine& line = textLines_[kind];
  if (!line.open) {
    return;
  }
  line.open = false;
  const draw::FaceLines lines = setting_.Lines(line.style);
  const std::int16_t top = kind == 0 ? lines.underline : lines.strikeout;
  const std::uint16_t thickness = kind == 0 ? lines.underlineThickness : lines.strikeoutThickness;
  if (line.to <= line.from || thickness == 0) {
    return;
  }
  if (!PlaceInk(line.from, baseline_ - line.rise - top, static_cast<std::uint32_t>(line.to - line.from),
                static_cast<std::uint8_t>(std::min<std::uint16_t>(thickness, UINT8_MAX)))) {
    ++linesLeftOut_;
  }
}

void BookViewer::OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept {
  panel_.Place(glyph, pen, baseline_ - rise);
}

void BookViewer::Drawn() noexcept {
  if (pictures_->Count() != 0) {
    pictures_->BeginMaking();
    phase_ = Phase::kPicturing;
    return;
  }
  ShowDrawn();
}

void BookViewer::ShowDrawn() noexcept {
  // A page of the chapter on the panel is turned to; one of another chapter
  // or book is shown anew.
  const bool turned = hasShown_ && shownBook_ == book_ && shownChapter_ == chapter_;
  panel_.Show(turned ? GlyphPanel::Change::kTurn : GlyphPanel::Change::kAnew, press_);
  phase_ = Phase::kShowing;
}

void BookViewer::PlacePicture(const epub::SegmentItem& item) noexcept {
  // It is one character of the block, as the pager counted it.
  const std::uint32_t at = characters_++;
  if (lineAt_ >= lineCount_ || lines_[lineAt_].block != block_ || lines_[lineAt_].begin > at) {
    return;  // Its line is above the page.
  }
  const ChapterLine& line = lines_[lineAt_];
  if (!lineOpen_) {
    OpenLine(line);
  }
  // As high as its line, which the pager made as high as the picture, and
  // as wide as that makes it.
  epub::SegmentPicture sized;
  bool found = false;
  const bool known = item.picture != epub::kSegmentNoPicture &&
                     reader_.ReadPicture(item.picture, sized, found) == epub::SegmentStatus::kOk && found &&
                     sized.sized && sized.width != 0 && sized.height != 0;
  const bool first = line.Is(layout::kLineFirst);
  std::int32_t available = std::max<std::int32_t>(first ? place_.firstWidth : place_.restWidth, 1);
  std::int32_t left = margin_ + (first ? place_.firstLeft : place_.restLeft);
  if (line.room != 0) {
    // In a row of a table set side by side: in its cell's columns.
    const std::int32_t indent = first ? std::max<std::int32_t>(place_.restWidth - place_.firstWidth, 0) : 0;
    available = std::max<std::int32_t>((line.room / layout::FaceMeasure::kUnitsToAPixel) - indent, 1);
    left = margin_ + (line.left / layout::FaceMeasure::kUnitsToAPixel) + (head_.style.direction != 0 ? 0 : indent);
  }
  std::uint32_t height = line.height;
  std::uint32_t width = 0;
  if (known) {
    width = static_cast<std::uint32_t>(((std::uint64_t{sized.width} * height) + (sized.height / 2U)) / sized.height);
    if (line.room != 0 && width > static_cast<std::uint32_t>(available)) {
      // Wider than its cell: as wide as the cell, and as much less high,
      // at the top of its line.
      width = static_cast<std::uint32_t>(available);
      height = std::max<std::uint32_t>(
          static_cast<std::uint32_t>(((std::uint64_t{sized.height} * width) + (sized.width / 2U)) / sized.width), 1);
    }
    width = std::clamp<std::uint32_t>(width, 1, static_cast<std::uint32_t>(available));
  }
  if (!known || height == 0 || height > 65535) {
    ++picturesLeftOut_;
  } else {
    // Across, as the block's lines stand; spread to both sides is where
    // they start from.
    const auto over = static_cast<std::int32_t>(static_cast<std::uint32_t>(available) - width);
    std::int32_t x = left;
    switch (place_.align) {
      case layout::LineAlign::kLeft:
        break;
      case layout::LineAlign::kRight:
        x += over;
        break;
      case layout::LineAlign::kCentre:
        x += over / 2;
        break;
      case layout::LineAlign::kJustified:
        x += head_.style.direction != 0 ? over : 0;
        break;
    }
    const std::int32_t y = margin_ + static_cast<std::int32_t>(std::min<std::uint32_t>(line.top, choices_.pageHeight));
    const std::uint32_t index =
        pictures_->Add(item.picture, static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height));
    if (index == PagePictures::kNone ||
        !panel_.PlacePicture(index, x, y, static_cast<std::uint16_t>(width), static_cast<std::uint16_t>(height))) {
      ++picturesLeftOut_;
    }
  }
  if (characters_ >= line.end) {
    CloseLine(line);
  }
}

void BookViewer::SayPictures() noexcept {
  if (pictures_->EpubFound() && !epubSaid_) {
    epubSaid_ = true;
    LogLine line;
    line.Text("book: its EPUB, for its pictures: ").Text(pictures_->EpubPath());
    stream_.SendText(line.View());
  }
  const std::uint32_t total = bundle_.Book().pictures;
  for (std::uint32_t i = 0; i < pictures_->Count(); ++i) {
    LogLine line;
    line.Text("book: picture ")
        .Number(pictures_->Number(i) + 1U)
        .Text(" of ")
        .Number(total)
        .Text(", ")
        .Number(pictures_->Width(i))
        .Text("x")
        .Number(pictures_->Height(i))
        .Text(": ");
    switch (pictures_->StateOf(i)) {
      case PagePictures::State::kKept:
        if (!pictures_->Made(i)) {
          line.Text("from the cache");
          break;
        }
        {
          const draw::PictureMaker::Times& times = pictures_->Timing(i);
          line.Text("made from a ")
              .Text(pictures_->FileName(i))
              .Text(", ")
              .Text(pictures_->KindName(i))
              .Text(", read at ")
              .Number(pictures_->ReadWidth(i))
              .Text("x")
              .Number(pictures_->ReadHeight(i))
              .Text(" in ")
              .Number(pictures_->MakingUs(i) / 1000)
              .Text(" ms: reading ")
              .Number(times.reading / 1000)
              .Text(" ms, scaling ")
              .Number(times.scaling / 1000)
              .Text(" ms, dithering ")
              .Number(times.dithering / 1000)
              .Text(" ms, keeping ")
              .Number(pictures_->KeepingUs(i) / 1000)
              .Text(" ms");
        }
        break;
      case PagePictures::State::kWaiting:
        line.Text("not shown, the page was given up");
        break;
      case PagePictures::State::kNotShown:
        line.Text("not shown, ").Text(pictures_->Note(i) != nullptr ? pictures_->Note(i) : "?");
        break;
    }
    stream_.SendText(line.View());
  }
  LogLine line;
  line.Text("book: ")
      .Count(pictures_->Count(), " picture", " pictures")
      .Text(" on the page, ready in ")
      .Number(picturedUs_ / 1000)
      .Text(" ms");
  stream_.SendText(line.View());
}

void BookViewer::Finished() noexcept {
  ++shown_;
  needsShow_ = false;
  LogLine line;
  if (hasPage_) {
    line.Text("book: chapter ")
        .Number(chapter_ + 1)
        .Text(" at ")
        .Number(page_.first.block)
        .Text("+")
        .Number(page_.first.into)
        .Text(", ")
        .Count(page_.lines, " line, ", " lines, ")
        .Count(panel_.Glyphs().size(), " glyph", " glyphs")
        .Text(": opened ")
        .Number(openUs_ / 1000)
        .Text(" ms, paged ")
        .Number(pagedUs_ / 1000)
        .Text(" ms");
    if (cameAhead_) {
      line.Text(" (set ahead in ").Number(cameAheadUs_ / 1000).Text(" ms)");
    }
    line.Text(", drawn ").Number(drawnUs_ / 1000).Text(" ms");
    // What the panel took has a line of its own: with it, a page's line
    // would be longer than a line of log text may be.
    stream_.SendText(line.View());
    line.Clear();
    line.Text("book: the panel: planes ");
  } else {
    line.Text("book: an empty page: planes ");
  }
  line.Number(panel_.PlanesUs() / 1000)
      .Text(" ms, ")
      .Text(panel_.RefreshName())
      .Text(" ")
      .Number(panel_.RefreshUs() / 1000)
      .Text(" ms");
  if (panel_.GrayShown()) {
    line.Text(", gray planes ")
        .Number(panel_.GrayPlanesUs() / 1000)
        .Text(" ms, gray pass ")
        .Number(panel_.GrayPassUs() / 1000)
        .Text(" ms");
  }
  if (panel_.OldPlaneWritten()) {
    line.Text(", old plane ").Number(panel_.OldPlaneUs() / 1000).Text(" ms");
  }
  if (!panel_.GrayShown() && panel_.GrayNote() != nullptr) {
    line.Text("; no grays: ").Text(panel_.GrayNote());
  }
  stream_.SendText(line.View());
  // What did not fit has a line of its own, which the figures above leave
  // no room for.
  if (panel_.LeftOut() > 0 || lettersLeftOut_ > 0 || markersLeftOut_ > 0 || rulesLeftOut_ > 0 || linesLeftOut_ > 0 ||
      picturesLeftOut_ > 0) {
    LogLine notes;
    notes.Text("book: of that page, ");
    bool first = true;
    const auto note = [&notes, &first](std::size_t count, const char* one, const char* many, const char* what) {
      if (count > 0) {
        notes.Text(first ? "" : "; ").Count(count, one, many).Text(what);
        first = false;
      }
    };
    note(panel_.LeftOut(), " glyph", " glyphs", " left out");
    note(lettersLeftOut_, " letter", " letters", " not drawn, for want of room");
    note(markersLeftOut_, " marker", " markers", " not drawn, for want of room");
    note(rulesLeftOut_, " rule", " rules", " not drawn, for want of room");
    note(linesLeftOut_, " line under or through text", " lines under or through text", " not drawn, for want of room");
    note(picturesLeftOut_, " picture", " pictures", " not placed");
    stream_.SendText(notes.View());
  }
  if (press_.atUs != 0) {
    LogLine pressed;
    pressed.Text("book: from the press, ")
        .Number(panel_.PressToRefreshUs() / 1000)
        .Text(" ms to the refresh and ")
        .Number(panel_.PressToShownUs() / 1000)
        .Text(" ms to the page");
    stream_.SendText(pressed.View());
  }
  hasShown_ = hasPage_;
  shownBook_ = book_;
  shownChapter_ = chapter_;
  shownPage_ = page_;
  press_ = {};
  flight_ = Asked::kNothing;
  cameAhead_ = false;
  SayFaces();
  KeepPlace();
  phase_ = Phase::kIdle;
  if (tour_ && !tourDone_) {
    TourOn();
  }
}

void BookViewer::SayFaces() noexcept {
  if (fonts_.Held() == facesSaid_) {
    return;
  }
  facesSaid_ = fonts_.Held();
  LogLine line;
  line.Text("book: ")
      .Count(fonts_.Held(), " face", " faces")
      .Text(" held, ")
      .Number(fonts_.HeldBytes() / 1024)
      .Text(" KB of the image; ")
      .Number(fontMap_.MappedBytes() / 1024)
      .Text(" KB mapped; ")
      .Count(setting_.RunsGivenUp(), " run", " runs")
      .Text(" in another face for want of a number, ")
      .Number(setting_.RunsNotHeld())
      .Text(" for want of room");
  stream_.SendText(line.View());
}

void BookViewer::TourOn() noexcept {
  // The first page of a book is one of those gone forward through.
  ++tourSteps_;
  if (tourSteps_ < kTourForward) {
    asked_ = Asked::kNextPage;
    return;
  }
  if (tourSteps_ < kTourForward + kTourBack) {
    asked_ = Asked::kPreviousPage;
    return;
  }
  tourSteps_ = 0;
  if (book_ + 1 < names_.size()) {
    asked_ = Asked::kBook;
    return;
  }
  tourDone_ = true;
  stream_.SendText("book: the tour is done.");
}

void BookViewer::Fail() noexcept {
  file_.Close();
  state_ = State::kFailed;
}

}  // namespace bn::reader
