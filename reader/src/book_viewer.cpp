#include "reader/book_viewer.h"

#include <algorithm>
#include <expected>
#include <new>

#include "draw/font.h"
#include "epub/chapter_import.h"
#include "hyphenation/built_in.h"
#include "log_line.h"

namespace bn::reader {

namespace {

using epub::ChapterState;
using epub::SegmentStatus;
using layout::ChapterLine;
using layout::ChapterPlace;
using layout::PagerStatus;

// The longest name of a book that is listed.
constexpr std::size_t kLongestName = 255;

const char* KindName(draw::FaceRole kind) noexcept { return kind == draw::FaceRole::kSans ? "sans" : "serif"; }

// The reason a chapter's record gives, as the importer means it: none for a
// number it has no reason of.
epub::ImportReason ReasonOf(std::uint8_t reason) noexcept {
  return reason < epub::kImportReasons ? static_cast<epub::ImportReason>(reason) : epub::ImportReason::kNone;
}

// What a note says: of which chapter, and why, in words a reader is to
// understand without knowing how a book is imported.
void NoteWords(BookViewer::Note note, epub::ImportReason reason, std::size_t chapter, std::size_t chapters,
               std::string& title, std::string& text) {
  const bool refused = note == BookViewer::Note::kRefused;
  title = "Chapter " + std::to_string(chapter + 1) + " of " + std::to_string(chapters) +
          (refused ? " could not be imported" : " stops here");
  switch (reason) {
    case epub::ImportReason::kNoMemory:
      text = refused ? "It needs more memory to import than this device has."
                     : "The rest of it needs more memory to import than this device has.";
      return;
    case epub::ImportReason::kNotXml:
      text = refused ? "Its file in the book is not written as it should be, and could not be read."
                     : "The rest of its file in the book is not written as it should be, and could not be read.";
      return;
    case epub::ImportReason::kUnreadable:
      text = refused ? "Its file in the book is damaged, and could not be read."
                     : "The rest of its file in the book is damaged, and could not be read.";
      return;
    case epub::ImportReason::kNoFile:
      text = refused ? "The book does not have its file." : "The rest of it could not be imported.";
      return;
    case epub::ImportReason::kNone:
      break;
  }
  text = refused ? "Why was not recorded." : "The rest of it could not be imported.";
}

// The ways lines are justified, in the order the menu has them, and what it
// calls each.
constexpr std::array<layout::Justification, 3> kJustifications = {
    layout::Justification::kRagged, layout::Justification::kAsTheBook, layout::Justification::kJustified};
constexpr std::array<const char*, 3> kJustificationLabels = {"Ragged", "As the book sets them", "Justified"};
// And how the top list says which is chosen.
constexpr std::array<const char*, 3> kJustificationNames = {"ragged", "as the book sets them", "justified"};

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
      drawer_(clock, stream, setting_, measure_),
      menuDrawer_(setting_, measure_) {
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
  const bool drawer = drawer_.Start();
  letters_.reset(new (std::nothrow) std::uint8_t[kLetterBytes]);
  if (letters_) {
    panel_.UseOwnPictures({letters_.get(), kLetterBytes});
  }
  pictures_.reset(new (std::nothrow) PagePictures(storage_, clock_, kPictureCache,
                                                  std::max<std::uint32_t>(display_.Levels(), 2), panel_.PageWidth()));
  if (pictures_) {
    panel_.UsePictureRows(pictures_.get());
  }
  if (!pager_ || !drawer || !letters_ || !pictures_) {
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
  note_ = Note::kNone;
  needsShow_ = false;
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
  const std::expected<epub::SavedPlace, epub::PlaceStatus> read = places_.Read(path);
  if (!read && read.error() == epub::PlaceStatus::kNone) {
    return false;
  }
  LogLine line;
  if (!read) {
    line.Text("book: where it was left could not be read (")
        .Text(epub::PlaceStatusName(read.error()))
        .Text(", ")
        .Text(core::StorageStatusName(places_.StoreStatus()))
        .Text("); from its start");
    stream_.SendText(line.View());
    return false;
  }
  const epub::SavedPlace& place = *read;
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
  // well enough to be saved; nor is a page of nothing, nor a note, which is
  // no place in the book.
  if (tour_ || !hasPage_ || note_ != Note::kNone || !drawer_.SourceKnown() || !bundle_.IsOpen()) {
    return;
  }
  epub::PlaceTheBook(bundle_.Book(), pending_);
  pending_.chapter = static_cast<std::uint32_t>(chapter_);
  pending_.block = page_.first.block;
  pending_.into = page_.first.into;
  pending_.source = drawer_.Source();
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
  const Action action = ActionOf(event);
  if (action == Action::kNone) {
    return;
  }
  // While the menu is open every action is its own, the last asked taken
  // once the panel is at rest.
  if (menu_.IsOpen()) {
    menuAction_ = action;
    pressAsked_ = {.atUs = event.timeUs, .button = event.button};
    return;
  }
  switch (action) {
    case Action::kNext:
      asked_ = Asked::kNextPage;
      break;
    case Action::kPrevious:
      asked_ = Asked::kPreviousPage;
      break;
    case Action::kNextChapter:
      asked_ = Asked::kNextChapter;
      break;
    case Action::kPreviousChapter:
      asked_ = Asked::kPreviousChapter;
      break;
    case Action::kSelect:
    case Action::kMenu:
      asked_ = Asked::kMenu;
      break;
    case Action::kNone:
    case Action::kBack:
      // Back on a page has nowhere to go back to yet.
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
  switch (asked) {
    case Asked::kNothing:
      break;
    case Asked::kNextPage:
      if (hasPage_) {
        // After a chapter's last line there is nothing, which looking for a
        // page there finds, and the chapter after is gone on to; after a
        // note, which is the chapter's last page, the chapter after at once.
        goal = note_ != Note::kNone
                   ? Goal{.chapter = chapter_ + 1, .entry = Entry::kStart, .place = {}, .direction = 1}
                   : Goal{.chapter = chapter_, .entry = Entry::kDown, .place = page_.next, .direction = 1};
        go = true;
      }
      break;
    case Asked::kPreviousPage:
      if (hasPage_) {
        // Before a chapter's first line there is the chapter before; before
        // the first chapter there is none, which looking for it finds. A
        // chapter refused has its note at its start, and the note after a
        // chapter cut short is at its end, above which is its last page.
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
    case Asked::kMenu:
      // Only from the page shown, which is on the panel and at rest.
      OpenMenu();
      return true;
    case Asked::kBook:
      if (!names_.empty()) {
        if (writing) {
          panel_.GiveUp();
        }
        // The page last shown is where this book was left, if it was not
        // saved yet.
        SavePlace();
        flight_ = asked;
        OpenBook(bookAsked_ % names_.size());
        return true;
      }
      break;
    case Asked::kAgain:
    case Asked::kReturn:
      if (!hasPage_) {
        // The book had nothing to show: it is looked through again.
        flight_ = Asked::kBook;
        OpenBook(book_);
        return true;
      }
      // The page that begins where the one shown did, or where how pages
      // are set has changed, the page about that place.
      goal = Goal{.chapter = chapter_,
                  .entry = asked == Asked::kAgain ? Entry::kAbout : Entry::kDown,
                  .place = page_.first,
                  .direction = 0};
      go = true;
      break;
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
  // The menu is opened from the page once it is on the panel.
  if (asked_ == Asked::kMenu) {
    return false;
  }
  // Drawn, and its pictures being made or its rows written.
  const bool drawn = phase_ == Phase::kPicturing || phase_ == Phase::kShowing;
  if (!FromShown()) {
    // There is no page of the book to come back to: what was asked is done
    // from the page on its way once it is drawn.
    return drawn && TakeAsked();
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
  note_ = shownNote_;
  hasPage_ = true;
  needsShow_ = false;
  lineCount_ = 0;
  press_ = {};
  flight_ = Asked::kNothing;
  phase_ = Phase::kIdle;
}

// ---- Setting the page after the one shown ahead ----

bool BookViewer::AheadWanted() const noexcept {
  // After a note is another chapter, which is not opened ahead.
  if ((ahead_ != Ahead::kNone && ahead_ != Ahead::kSetting) || !hasPage_ || note_ != Note::kNone || needsShow_ ||
      sleepAsked_ || !chapterOpen_ || openChapter_ != chapter_ ||
      (asked_ != Asked::kNothing && asked_ != Asked::kNextPage)) {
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
    case Phase::kMenu:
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
    case Phase::kMenu:
      return panel_.WorkWaiting() || menuAction_ != Action::kNone;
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
        done = drawer_.Step();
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

    case Phase::kMenu: {
      if (!menuShown_) {
        switch (panel_.Tick(until, menuAction_ != Action::kNone || sleepAsked_)) {
          case GlyphPanel::Turn::kShown:
            menuShown_ = true;
            return;
          case GlyphPanel::Turn::kFailed:
            Fail();
            return;
          case GlyphPanel::Turn::kIdle:
          case GlyphPanel::Turn::kWorking:
          case GlyphPanel::Turn::kWaiting:
            return;
        }
        return;
      }
      // An action is taken, and the device put to sleep, once the panel
      // is at rest.
      const bool busy = panel_.Busy(now);
      if (busy && panel_.Failed()) {
        Fail();
        return;
      }
      if (busy) {
        return;
      }
      if (sleepAsked_) {
        SavePlace();
        if (display_.Sleep()) {
          state_ = State::kAsleep;
        } else if (display_.Failed()) {
          Fail();
        }
        return;
      }
      if (menuAction_ != Action::kNone) {
        const Action action = menuAction_;
        menuAction_ = Action::kNone;
        MenuActed(menu_.Act(action));
      }
      return;
    }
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
      // A chapter refused is its note, whichever way it is come into.
      if (record_.state == ChapterState::kRefused) {
        ShowNote(Note::kRefused, record_);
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
      openRecord_ = record_;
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
  note_ = Note::kNone;
  needsShow_ = false;
  lineCount_ = 0;
  panel_.Clear();
  panel_.Show(GlyphPanel::Change::kAnew, press_);
  phase_ = Phase::kShowing;
}

void BookViewer::ShowNote(Note note, const epub::BundleChapter& record) noexcept {
  note_ = note;
  noteReason_ = record.reason;
  chapter_ = goal_.chapter;
  // A chapter refused has no lines, and its note is all of it; the note
  // after a chapter cut short stands at its end, after its last line.
  page_ = layout::ChapterPage{};
  page_.found = true;
  page_.first = note == Note::kCutShort ? pager_->End() : ChapterPlace{};
  page_.next = page_.first;
  lineCount_ = 0;
  hasPage_ = true;
  DropAhead();
  NoteWords(note, ReasonOf(record.reason), chapter_, chapters_, noteTitle_, noteText_);
  // Nothing of the page before is kept on the panel, its pictures among it.
  pictures_->Clear();
  menuDrawer_.DrawNote(noteTitle_, noteText_, panel_, {letters_.get(), kLetterBytes}, margin_);
  ShowDrawn();
}

void BookViewer::BeginPaging() noexcept {
  KeepFewFaces();
  lineCount_ = 0;
  // The end of a chapter cut short is its note: come into at its end, or
  // asked for down from its last line or about its end.
  if (openRecord_.state == ChapterState::kCutShort &&
      (goal_.entry == Entry::kEnd ||
       ((goal_.entry == Entry::kDown || goal_.entry == Entry::kAbout) && goal_.place == pager_->End()))) {
    ShowNote(Note::kCutShort, openRecord_);
    return;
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
  note_ = Note::kNone;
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
  picturedUs_ = 0;
  drawer_.Begin(reader_, chapter_, {lines_.get(), lineCount_},
                {.panel = panel_, .own = {letters_.get(), kLetterBytes}, .pictures = *pictures_}, margin_,
                choices_.pageHeight);
  phase_ = Phase::kDrawing;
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
  if (note_ != Note::kNone) {
    line.Text("book: chapter ")
        .Number(chapter_ + 1)
        .Text(": the note that it is ")
        .Text(note_ == Note::kRefused ? "refused" : "cut short")
        .Text(" (")
        .Text(epub::ImportReasonName(ReasonOf(noteReason_)))
        .Text("), made in ")
        .Number(openUs_ / 1000)
        .Text(" ms");
    stream_.SendText(line.View());
    line.Clear();
    line.Text("book: the panel: planes ");
  } else if (hasPage_) {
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
  // A note was not drawn by the page's drawer, whose counts are another
  // page's.
  const PageDrawer::LeftOut left = note_ == Note::kNone ? drawer_.Left() : PageDrawer::LeftOut{};
  if (panel_.LeftOut() > 0 || left.letters > 0 || left.markers > 0 || left.rules > 0 || left.lines > 0 ||
      left.pictures > 0) {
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
    note(left.letters, " letter", " letters", " not drawn, for want of room");
    note(left.markers, " marker", " markers", " not drawn, for want of room");
    note(left.rules, " rule", " rules", " not drawn, for want of room");
    note(left.lines, " line under or through text", " lines under or through text", " not drawn, for want of room");
    note(left.pictures, " picture", " pictures", " not placed");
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
  shownNote_ = note_;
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
    bookAsked_ = book_ + 1;
    return;
  }
  tourDone_ = true;
  stream_.SendText("book: the tour is done.");
}

// ---- The menu ----

void BookViewer::OpenMenu() noexcept {
  menu_.Open(kMenuTop);
  menuAction_ = Action::kNone;
  menuChanged_ = false;
  ShowMenu();
}

void BookViewer::ShowMenu() noexcept {
  DrawMenu();
  panel_.Show(GlyphPanel::Change::kTurn, press_);
  press_ = {};
  menuShown_ = false;
  phase_ = Phase::kMenu;
  LogLine line;
  line.Text("book: menu: ")
      .Text(MenuTitle(menu_.List()))
      .Text(", ")
      .Count(MenuCount(menu_.List()), " item", " items")
      .Text(", the mark on ")
      .Number(menu_.Mark() + 1);
  stream_.SendText(line.View());
}

void BookViewer::DrawMenu() noexcept {
  // Nothing of the page is kept on the panel, its pictures among it.
  pictures_->Clear();
  menuDrawer_.Draw(menu_, panel_, {letters_.get(), kLetterBytes}, margin_);
}

void BookViewer::MenuActed(Menu::Result result) noexcept {
  switch (result) {
    case Menu::Result::kNothing:
      return;
    case Menu::Result::kMoved:
    case Menu::Result::kEntered:
    case Menu::Result::kLeft:
    case Menu::Result::kChosen:
      press_ = pressAsked_;
      pressAsked_ = {};
      ShowMenu();
      return;
    case Menu::Result::kClosed:
      CloseMenu();
      return;
  }
}

void BookViewer::CloseMenu() noexcept {
  phase_ = Phase::kIdle;
  stream_.SendText("book: the menu is closed");
  // A book chosen is opened; otherwise the page shown before the menu is
  // asked for again, by the press that closed it.
  if (asked_ != Asked::kBook) {
    asked_ = menuChanged_ ? Asked::kAgain : Asked::kReturn;
  }
  menuChanged_ = false;
}

std::string BookViewer::MenuTitle(std::uint16_t list) const {
  switch (list) {
    case kMenuTop:
      return "Menu";
    case kMenuFont:
      return "Font";
    case kMenuSize:
      return "Size";
    case kMenuTypeface:
      return "Typeface";
    case kMenuLines:
      return "Lines";
    case kMenuBooks:
      return "Books";
    default:
      break;
  }
  return {};
}

std::size_t BookViewer::MenuCount(std::uint16_t list) const {
  switch (list) {
    case kMenuTop:
      return 3;
    case kMenuFont:
    case kMenuTypeface:
      return 2;
    case kMenuSize:
      return setting_.Steps().size();
    case kMenuLines:
      return kJustifications.size();
    case kMenuBooks:
      return names_.size();
    default:
      break;
  }
  return 0;
}

std::string BookViewer::MenuLabel(std::uint16_t list, std::size_t index) const {
  const std::string size = std::to_string(setting_.Size()) + " px";
  switch (list) {
    case kMenuTop:
      if (index == 0) {
        return std::string("Font: ") + KindName(choices_.kind) + ", " + size;
      }
      if (index == 1) {
        const auto at =
            static_cast<std::size_t>(std::find(kJustifications.begin(), kJustifications.end(), choices_.justification) -
                                     kJustifications.begin());
        return std::string("Lines: ") + (at < kJustificationNames.size() ? kJustificationNames[at] : "");
      }
      return "Books";
    case kMenuFont:
      return index == 0 ? "Size: " + size : std::string("Typeface: ") + KindName(choices_.kind);
    case kMenuSize:
      return index < setting_.Steps().size() ? std::to_string(setting_.Steps()[index]) + " px" : std::string();
    case kMenuTypeface:
      return index == 0 ? "Serif" : "Sans";
    case kMenuLines:
      return index < kJustificationLabels.size() ? kJustificationLabels[index] : "";
    case kMenuBooks:
      return index < names_.size() ? names_[index] : std::string();
    default:
      break;
  }
  return {};
}

MenuItem BookViewer::MenuItemAt(std::uint16_t list, std::size_t index) const {
  switch (list) {
    case kMenuTop:
      return {.kind = MenuItem::Kind::kList,
              .list = static_cast<std::uint16_t>(index == 0   ? kMenuFont
                                                 : index == 1 ? kMenuLines
                                                              : kMenuBooks)};
    case kMenuFont:
      return {.kind = MenuItem::Kind::kList,
              .list = static_cast<std::uint16_t>(index == 0 ? kMenuSize : kMenuTypeface)};
    case kMenuSize:
      return {.kind = MenuItem::Kind::kOption,
              .current = index < setting_.Steps().size() && setting_.Steps()[index] == setting_.Size()};
    case kMenuTypeface:
      return {.kind = MenuItem::Kind::kOption,
              .current = (index == 0 ? draw::FaceRole::kSerif : draw::FaceRole::kSans) == choices_.kind};
    case kMenuLines:
      return {.kind = MenuItem::Kind::kOption,
              .current = index < kJustifications.size() && kJustifications[index] == choices_.justification};
    case kMenuBooks:
      return {.kind = MenuItem::Kind::kOption, .current = index == book_};
    default:
      break;
  }
  return {};
}

MenuAfter BookViewer::MenuChoose(std::uint16_t list, std::size_t index) {
  switch (list) {
    case kMenuSize:
      if (index < setting_.Steps().size() && setting_.Steps()[index] != setting_.Size()) {
        choices_.size = setting_.Steps()[index];
        static_cast<void>(ChooseSetting());
      }
      return MenuAfter::kUp;
    case kMenuTypeface: {
      const draw::FaceRole was = choices_.kind;
      choices_.kind = index == 0 ? draw::FaceRole::kSerif : draw::FaceRole::kSans;
      if (choices_.kind != was && !ChooseSetting()) {
        // The image has no face of that kind to read in: the setting is put
        // back as it was, and the list stays.
        choices_.kind = was;
        static_cast<void>(Choose());
        LogLine line;
        line.Text("book: the fonts image has no ")
            .Text(KindName(index == 0 ? draw::FaceRole::kSerif : draw::FaceRole::kSans));
        stream_.SendText(line.View());
        return MenuAfter::kStay;
      }
      return MenuAfter::kUp;
    }
    case kMenuLines:
      if (index < kJustifications.size() && kJustifications[index] != choices_.justification) {
        // Where lines break is the same however they are justified.
        choices_.justification = kJustifications[index];
        static_cast<void>(Choose());
        ForgetBlocks();
        menuChanged_ = true;
        LogLine line;
        line.Text("book: lines justified: ").Text(layout::JustificationName(choices_.justification));
        stream_.SendText(line.View());
      }
      return MenuAfter::kUp;
    case kMenuBooks:
      asked_ = Asked::kBook;
      bookAsked_ = index;
      return MenuAfter::kClose;
    default:
      break;
  }
  return MenuAfter::kStay;
}

bool BookViewer::ChooseSetting() noexcept {
  // Every face held is of the size or the kind left behind: the panel is at
  // rest, and lets go of them.
  fonts_.ReleaseFaces();
  if (!Choose()) {
    return false;
  }
  ForgetBlocks();
  menuChanged_ = true;
  LogLine line;
  line.Text("book: read in the ").Text(KindName(choices_.kind)).Text(" at ").Number(setting_.Size()).Text(" px");
  stream_.SendText(line.View());
  return true;
}

void BookViewer::Fail() noexcept {
  file_.Close();
  state_ = State::kFailed;
}

}  // namespace bn::reader
