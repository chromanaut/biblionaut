#include "reader/book_viewer.h"

#include <algorithm>
#include <new>

#include "draw/font.h"
#include "epub/chapter_import.h"
#include "hyphenation/built_in.h"
#include "log_line.h"
#include "reader/book_epub.h"

namespace bn::reader {

namespace {

using layout::ChapterPlace;

const char* KindName(draw::FaceRole kind) noexcept { return kind == draw::FaceRole::kSans ? "sans" : "serif"; }

// Whether the image has a regular face of `kind` at any size, which reading
// in it needs.
bool HasRegular(const draw::FontImage& fonts, draw::FaceRole kind) noexcept {
  for (std::size_t i = 0; i < fonts.Faces(); ++i) {
    const draw::Face face = fonts.FaceAt(i);
    if (face.Valid() && face.Role() == kind && face.Style() == 0) {
      return true;
    }
  }
  return false;
}

// The reason a chapter's record gives, as the importer means it: none for a
// number it has no reason of.
epub::ImportReason ReasonOf(std::uint8_t reason) noexcept {
  return reason < epub::kImportReasons ? static_cast<epub::ImportReason>(reason) : epub::ImportReason::kNone;
}

// What a note says: of which chapter, and why, in words a reader is to
// understand without knowing how a book is imported. The panel calls
// importing "preparing", and says what the reader can do where there is
// something to do.
void NoteWords(BookViewer::Note note, epub::ImportReason reason, std::size_t chapter, std::size_t chapters,
               std::string& title, std::string& text) {
  const bool refused = note == BookViewer::Note::kRefused;
  title = "Chapter " + std::to_string(chapter + 1) + " of " + std::to_string(chapters) +
          (refused ? " cannot be shown" : " is incomplete");
  switch (reason) {
    case epub::ImportReason::kNoMemory:
      text = refused ? "This chapter is too large for this device to show."
                     : "The rest of this chapter is too large for this device to show.";
      return;
    case epub::ImportReason::kNotXml:
      text = refused ? "This chapter is not formatted correctly in the book, so it cannot be shown."
                     : "This chapter is not formatted correctly in the book, so the rest of it cannot be shown.";
      return;
    case epub::ImportReason::kUnreadable:
      text = refused ? "Part of the book's file is damaged, so this chapter cannot be shown."
                     : "Part of the book's file is damaged, so the rest of this chapter cannot be shown.";
      return;
    case epub::ImportReason::kNoFile:
      text = refused ? "This chapter is missing from the book's file."
                     : "The rest of this chapter could not be read from the book.";
      return;
    case epub::ImportReason::kNone:
      break;
  }
  text = refused ? "This chapter could not be read from the book."
                 : "The rest of this chapter could not be read from the book.";
}

// What the note that a chapter could not be imported now says.
void NotImportedWords(BookViewer::NotImported why, std::size_t chapter, std::size_t chapters, std::string& title,
                      std::string& text) {
  title = "Chapter " + std::to_string(chapter + 1) + " of " + std::to_string(chapters) + " cannot be opened";
  switch (why) {
    case BookViewer::NotImported::kNoEpub:
      text =
          "To open this chapter, the device needs the book's EPUB file, which is not on the memory card. Copy it "
          "back to the card to keep reading.";
      return;
    case BookViewer::NotImported::kNoMemory:
      text = "The device does not have enough free memory to open it right now.";
      return;
    case BookViewer::NotImported::kFailed:
      break;
  }
  text = "Something went wrong while preparing it from the book's EPUB file.";
}

// What the note that a book's bundle could not be made now says.
void BookNotImportedWords(BookViewer::NotImported why, std::string& title, std::string& text) {
  title = "This book cannot be opened";
  switch (why) {
    case BookViewer::NotImported::kNoEpub:
      text =
          "To open this book, the device needs to prepare it again from its EPUB file, which is not on the memory "
          "card. Copy it back to the card to read this book.";
      return;
    case BookViewer::NotImported::kNoMemory:
      text = "The device does not have enough free memory to prepare it right now.";
      return;
    case BookViewer::NotImported::kFailed:
      break;
  }
  text = "Something went wrong while preparing it from its EPUB file.";
}

// What the note that a book cannot be opened, or its page shown, says.
void NotOpenedWords(BookViewer::NotOpened why, std::string& title, std::string& text) {
  title = "This book cannot be opened";
  switch (why) {
    case BookViewer::NotOpened::kNotABook:
      text = "This file is not a book the device can read.";
      return;
    case BookViewer::NotOpened::kUnreadable:
      break;
    case BookViewer::NotOpened::kNotPrepared:
      text = "Something went wrong while preparing it from its EPUB file.";
      return;
    case BookViewer::NotOpened::kNothingToShow:
      text = "It has nothing in it the device can show.";
      return;
    case BookViewer::NotOpened::kPageNotSet:
      title = "This page cannot be shown";
      text = "Something went wrong while laying out the page. Open and close the menu to try again.";
      return;
  }
  text = "The device could not read it from the memory card.";
}

// Why a chapter could not be imported, in a line of log text.
const char* NotImportedName(BookViewer::NotImported why) noexcept {
  switch (why) {
    case BookViewer::NotImported::kNoEpub:
      return "its EPUB is not on the card";
    case BookViewer::NotImported::kNoMemory:
      return "no memory for the importer";
    case BookViewer::NotImported::kFailed:
      break;
  }
  return "importing it failed";
}

// The ways lines are justified, in the order the menu has them, and what it
// calls each.
constexpr std::array<layout::Justification, 3> kJustifications = {
    layout::Justification::kRagged, layout::Justification::kAsTheBook, layout::Justification::kJustified};
constexpr std::array<const char*, 3> kJustificationLabels = {"Left", "As in the book", "Justified"};
// And how the top list says which is chosen.
constexpr std::array<const char*, 3> kJustificationNames = {"left", "as in the book", "justified"};

}  // namespace

BookViewer::BookViewer(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
                       core::ByteMap& fonts, std::string_view defaultLanguage, std::uint16_t margin,
                       const epub::MemoryBudget& budget)
    : display_(display),
      clock_(clock),
      storage_(storage),
      stream_(stream),
      fontMap_(fonts),
      defaultLanguage_(defaultLanguage),
      margin_(margin),
      setting_(fonts_, measure_),
      shelf_(storage, clock, stream),
      finder_(clock, stream, fonts_, measure_, setting_, choices_, defaultLanguage),
      panel_(display, clock, fonts_),
      drawer_(clock, stream, setting_, measure_),
      menuDrawer_(setting_, measure_),
      budget_(budget) {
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
  const bool finder = finder_.Start({hyphenators_.get(), hyphenatorCount_});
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
  if (!finder || !drawer || !letters_ || !pictures_) {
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
  shelf_.List();
  if (shelf_.Names().empty()) {
    LogLine line;
    line.Text("book: none in ").Text(kFolder);
    stream_.SendText(line.View());
    if (tour_) {
      tourDone_ = true;
      stream_.SendText("book: the tour is done.");
    }
    ShowNoBooks();
    return;
  }
  OpenBook(0);
}

bool BookViewer::Choose() noexcept { return setting_.Choose(choices_); }

void BookViewer::OpenBook(std::size_t index) noexcept {
  ForgetShown();
  legs_ = 0;
  drawnAhead_ = DrawnAhead::kNone;
  pictures_->NoBook();
  epubSaid_ = false;
  finder_.Close();
  hasPage_ = false;
  note_ = Note::kNone;
  needsShow_ = false;
  openUs_ = 0;
  pagedUs_ = 0;
  drawnUs_ = 0;
  madeBook_ = false;
  if (const std::string_view why = shelf_.BeginOpen(index); !why.empty()) {
    if (shelf_.ToBeMade() != BookShelf::Remake::kNo) {
      BeginMaking();
      return;
    }
    NotOpenedNote(NotOpened::kUnreadable, why);
    return;
  }
  phase_ = Phase::kOpeningBook;
}

void BookViewer::BookOpened() noexcept {
  if (!shelf_.Opened()) {
    if (shelf_.ToBeMade() == BookShelf::Remake::kNo) {
      NotOpenedNote(NotOpened::kUnreadable, epub::BundleStatusName(shelf_.Bundle().Status()));
    } else if (!madeBook_) {
      BeginMaking();
    } else {
      NotOpenedNote(NotOpened::kNotPrepared, "the bundle made of it cannot be used");
    }
    return;
  }
  pictures_->Book(shelf_.Bundle(), shelf_.BundlePath());
  // What kind of face the book's text is mostly in decides which of the
  // image's kinds a run is set in, so the faces are chosen again.
  choices_.body = layout::BodyClassOf(shelf_.Bundle().Totals());
  fonts_.ReleaseFaces();
  static_cast<void>(Choose());
  finder_.Book(shelf_.Bundle(), shelf_.File(), shelf_.Language());
  finder_.Forget();
  LogLine line;
  line.Text("book: ")
      .Text(shelf_.Name())
      .Text(": ")
      .Count(shelf_.Chapters(), " chapter", " chapters")
      .Text(", its body ")
      .Text(layout::BodyClassName(choices_.body))
      .Text("; read in the ")
      .Text(KindName(choices_.kind))
      .Text(" at ")
      .Number(setting_.Size())
      .Text(" px");
  stream_.SendText(line.View());
  if (!tour_ && shelf_.ReadPlace()) {
    finder_.GoWhereLeft(shelf_.Left());
    phase_ = Phase::kSeeking;
    return;
  }
  Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
}

void BookViewer::KeepPlace() noexcept {
  // A page that could not be drawn as far as its first block is not known
  // well enough to be saved; nor is a page of nothing, nor a note, which is
  // no place in the book.
  if (tour_ || !hasPage_ || note_ != Note::kNone || !drawer_.SourceKnown() || !shelf_.Bundle().IsOpen()) {
    return;
  }
  shelf_.KeepPlace(chapter_, page_.first, drawer_.Source());
  saveAtUs_ = clock_.NowUs() + kSaveAfterUs;
}

void BookViewer::OnInput(const core::InputEvent& event) noexcept {
  if (state_ != State::kReady || sleepAsked_) {
    return;
  }
  const Action action = ActionOf(event);
  if (action == Action::kNone) {
    return;
  }
  if (waitingCount_ == kMostWaiting) {
    LogLine line;
    line.Text("book: a press is dropped: ").Number(kMostWaiting).Text(" presses already wait");
    stream_.SendText(line.View());
    return;
  }
  // The viewer decides what the press is for when it takes it: whether
  // the menu is open then, not now.
  waiting_[(waitingAt_ + waitingCount_) % kMostWaiting] = {.action = action,
                                                           .press = {.atUs = event.timeUs, .button = event.button}};
  ++waitingCount_;
  TakeWaiting();
}

BookViewer::Asked BookViewer::AskedOf(Action action) noexcept {
  switch (action) {
    case Action::kNext:
      return Asked::kNextPage;
    case Action::kPrevious:
      return Asked::kPreviousPage;
    case Action::kNextChapter:
      return Asked::kNextChapter;
    case Action::kPreviousChapter:
      return Asked::kPreviousChapter;
    case Action::kSelect:
    case Action::kMenu:
      return Asked::kMenu;
    case Action::kNone:
    case Action::kBack:
      // Back on a page has nowhere to go back to yet.
      break;
  }
  return Asked::kNothing;
}

BookViewer::Waiting BookViewer::PopWaiting() noexcept {
  const Waiting oldest = waiting_[waitingAt_];
  waitingAt_ = (waitingAt_ + 1) % kMostWaiting;
  --waitingCount_;
  return oldest;
}

void BookViewer::TakeWaiting() noexcept {
  // The menu takes its own presses (TakeMenuPresses()).
  while (asked_ == Asked::kNothing && waitingCount_ > 0 && !menu_.IsOpen()) {
    const Waiting oldest = PopWaiting();
    asked_ = AskedOf(oldest.action);
    if (asked_ != Asked::kNothing) {
      pressAsked_ = oldest.press;
    }
  }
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
  // What was drawn ahead is the page after the one shown, and is taken if
  // that is what was asked for; otherwise it is given up.
  const DrawnAhead drawn = drawnAhead_;
  drawnAhead_ = DrawnAhead::kNone;
  // Whether a page is on its way, which TakeOver() takes the press from.
  const bool onWay = phase_ != Phase::kIdle;
  // A page whose pictures are being made, or whose rows are being
  // written, is given up for a book.
  const bool writing = panel_.Writing() || phase_ == Phase::kPicturing;
  Goal goal;
  bool go = false;
  bool asShown = false;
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
        asShown = PreviousGoal(goal);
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
      if (!shelf_.Names().empty()) {
        if (writing) {
          panel_.GiveUp();
        }
        // The page last shown is where this book was left, if it was not
        // saved yet.
        shelf_.SavePlace();
        flight_ = asked;
        OpenBook(bookAsked_ % shelf_.Names().size());
        return true;
      }
      break;
    case Asked::kAgain:
    case Asked::kReturn:
      if (!hasPage_) {
        // With no books, the folder is listed again; otherwise the book had
        // nothing to show, and it is looked through again.
        if (shelf_.Names().empty()) {
          shelf_.List();
        }
        if (shelf_.Names().empty()) {
          ShowNoBooks();
          return true;
        }
        flight_ = Asked::kBook;
        OpenBook(shelf_.Names().size() > shelf_.Book() ? shelf_.Book() : 0);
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
  // A press taken while no page is on its way begins a new route from the
  // page shown; one taken from the page on its way goes past that page.
  // TakeOver() leaves a press waiting while the route is full.
  if (!onWay) {
    legs_ = 0;
  }
  if (legs_ < kMostLegs) {
    route_[legs_] = {.goal = goal, .asked = asked, .asShown = asShown};
    ++legs_;
  }
  BeginPage(goal, asked, asShown, drawn);
  return true;
}

void BookViewer::BeginPage(const Goal& goal, Asked asked, bool asShown, DrawnAhead drawn) noexcept {
  // A page that is being drawn, whose pictures are being made, or whose
  // rows are being written, is given up for the page asked for.
  const bool writing = panel_.Writing() || phase_ == Phase::kPicturing;
  const bool drawing = phase_ == Phase::kDrawing;
  if (writing) {
    panel_.GiveUp();
  }
  if (writing || drawing) {
    needsShow_ = true;
  }
  openUs_ = 0;
  pagedUs_ = 0;
  drawnUs_ = 0;
  finder_.ForgetCameAhead();
  cameDrawnAhead_ = false;
  cameMadeAhead_ = false;
  cameWrittenAhead_ = false;
  asShown_ = asShown;
  flight_ = asked;
  // The page after, and the page before, may have been set ahead; only the
  // page after is drawn ahead.
  if ((asked == Asked::kNextPage || asked == Asked::kPreviousPage) && finder_.CanTakeAhead(goal)) {
    const PageFinder::Found found = finder_.TakeAhead(goal);
    if (asked == Asked::kNextPage && found == PageFinder::Found::kPage && drawn != DrawnAhead::kNone) {
      TakeDrawnAhead(drawn);
      return;
    }
    Looked(found);
    return;
  }
  Go(goal);
}

bool BookViewer::PreviousGoal(Goal& goal) const noexcept {
  // The page shown before it, as it was shown, where there was one.
  if (ShownBefore(goal)) {
    return true;
  }
  // Otherwise: before a chapter's first line there is the chapter before;
  // before the first chapter there is none, which looking for it finds. A
  // chapter refused has its note at its start, and the note after a
  // chapter cut short is at its end, above which is its last page.
  goal = page_.first == ChapterPlace{}
             ? Goal{.chapter = chapter_ - 1, .entry = Entry::kEnd, .place = {}, .direction = -1}
             : Goal{.chapter = chapter_, .entry = Entry::kUp, .place = page_.first, .direction = -1};
  return false;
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
  return hasShown_ && shownBook_ == shelf_.Book() && flight_ != Asked::kBook;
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
  if (OtherWay(asked_, flight_)) {
    asked_ = Asked::kNothing;
    // Where the viewer went past pages on the way, the press takes it back
    // to the last of them, and times that page.
    press_ = pressAsked_;
    pressAsked_ = {};
    if (legs_ > 1) {
      stream_.SendText(
          "book: a press the other way abandons the pending page, and the viewer returns to the last page skipped");
      BackAlongRoute();
      return true;
    }
    BackToShown();
    // The page that stays is the one whose line was said last.
    stream_.SendText("book: a press the other way abandons the pending page");
    // If the panel shows an import's note in place of that page, as after
    // the viewer imported a chapter for the page on its way, the viewer
    // shows the page again.
    if (importNoteDrawn_ && !sleepAsked_) {
      ShowShownAgain();
    }
    return true;
  }
  // Any other press is taken from the page on its way, so that every press
  // counts. Where that page ends is known once it is set: the press waits
  // until then, and goes past the page at the turn that would have begun
  // drawing it. A press waits for the page to be shown while the route
  // holds as many pages as it can.
  if (phase_ == Phase::kSeeking || phase_ == Phase::kPaging || legs_ == kMostLegs) {
    return false;
  }
  return TakeAsked();
}

void BookViewer::BackAlongRoute() noexcept {
  --legs_;
  const Leg& leg = route_[legs_ - 1];
  BeginPage(leg.goal, leg.asked, leg.asShown, DrawnAhead::kNone);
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
  finder_.ForgetPage();
  press_ = {};
  flight_ = Asked::kNothing;
  legs_ = 0;
  phase_ = Phase::kIdle;
}

// ---- The pages shown, for the page before ----

void BookViewer::RememberShown() noexcept {
  // A note is no page of its chapter.
  if (!hasPage_ || note_ != Note::kNone) {
    return;
  }
  for (std::size_t i = 0; i < historyCount_; ++i) {
    const PageShown& shown = history_[i];
    if (shown.chapter == chapter_ && shown.first == page_.first && shown.next == page_.next) {
      return;
    }
  }
  // The chapter's end is the finder's while the chapter is open, which it
  // is while its page is shown.
  history_[historyAt_] = PageShown{.chapter = chapter_,
                                   .first = page_.first,
                                   .next = page_.next,
                                   .filledDown = page_.filledDown,
                                   .endsChapter = finder_.Chapter() == chapter_ && page_.next == finder_.End() &&
                                                  finder_.OpenRecord().state == epub::ChapterState::kWhole};
  historyAt_ = (historyAt_ + 1) % kPagesRemembered;
  historyCount_ = std::min(historyCount_ + 1, kPagesRemembered);
}

void BookViewer::ForgetShown() noexcept {
  historyCount_ = 0;
  historyAt_ = 0;
}

bool BookViewer::ShownBefore(Goal& goal) const noexcept {
  // From a chapter's start, only the chapter just before, and only where
  // its last page was shown and nothing of it was cut short: a note after
  // it, and chapters with nothing to show between, are come to as always.
  const bool atStart = page_.first == ChapterPlace{};
  for (std::size_t back = 1; back <= historyCount_; ++back) {
    const PageShown& shown = history_[(historyAt_ + kPagesRemembered - back) % kPagesRemembered];
    const bool before = atStart ? shown.endsChapter && shown.chapter + 1 == chapter_
                                : shown.chapter == chapter_ && shown.next == page_.first;
    if (before) {
      // Set again the way it was set, which sets the same lines.
      goal = shown.filledDown
                 ? Goal{.chapter = shown.chapter, .entry = Entry::kDown, .place = shown.first, .direction = -1}
                 : Goal{.chapter = shown.chapter, .entry = Entry::kUp, .place = shown.next, .direction = -1};
      return true;
    }
  }
  return false;
}

void BookViewer::ShowShownAgain() noexcept {
  // The panel shows the note that a chapter is being prepared, so the
  // viewer draws and shows the current page again.
  importNoteDrawn_ = false;
  asShown_ = false;
  if (shownNote_ != Note::kNone) {
    DrawAndShowNote();
    return;
  }
  Go({.chapter = chapter_, .entry = Entry::kDown, .place = page_.first, .direction = 0});
}

// ---- Setting the page after the one shown ahead ----

bool BookViewer::AheadWanted() const noexcept {
  // After a note is another chapter, which is not opened ahead.
  if (!finder_.CanSetAhead(chapter_) || !hasPage_ || note_ != Note::kNone || needsShow_ || sleepAsked_ ||
      (asked_ != Asked::kNothing && asked_ != Asked::kNextPage)) {
    return false;
  }
  switch (phase_) {
    case Phase::kIdle:
      return true;
    case Phase::kShowing:
      // Faces are given up only once the panel has let go of the page
      // shown, which may be drawn from them until then.
      return finder_.SettingAhead() || fonts_.Held() <= kKeptFaces;
    case Phase::kOpeningBook:
    case Phase::kSeeking:
    case Phase::kPaging:
    case Phase::kDrawing:
    case Phase::kPicturing:
    case Phase::kMenu:
    case Phase::kImporting:
      break;
  }
  return false;
}

// ---- Drawing the page after the one shown ahead ----

bool BookViewer::DrawAheadWanted() const noexcept {
  // After a note is another chapter, which is not set ahead.
  return drawAhead_ && drawnAhead_ != DrawnAhead::kDone && phase_ == Phase::kIdle && asked_ == Asked::kNothing &&
         hasPage_ && note_ == Note::kNone && !needsShow_ && !sleepAsked_ && finder_.AheadSet(chapter_, page_.next);
}

// ---- Setting the page before the one shown ahead ----

bool BookViewer::BeforeWanted(Goal& goal) const noexcept {
  // Only once the page after has been set, drawn and written ahead, or is
  // not to be. The finder gives up no face the page after was drawn in:
  // where more faces are held than it keeps, the page before is set at the
  // press.
  if (!drawAhead_ || phase_ != Phase::kIdle || asked_ != Asked::kNothing || waitingCount_ > 0 || !hasPage_ ||
      note_ != Note::kNone || needsShow_ || sleepAsked_ || fonts_.Held() > kKeptFaces || AheadWanted() ||
      DrawAheadWanted()) {
    return false;
  }
  // The finder sets it only in the chapter open: not the last page of the
  // chapter before.
  static_cast<void>(PreviousGoal(goal));
  return finder_.CanSetBefore(goal);
}

bool BookViewer::DrawAheadReady() const noexcept {
  if (!DrawAheadWanted()) {
    return false;
  }
  switch (drawnAhead_) {
    case DrawnAhead::kDrawn:
      return !display_.Busy();
    case DrawnAhead::kWriting:
      // Its last turn, once the panel has done, says so.
      return panel_.WorkWaiting() || !display_.Busy();
    case DrawnAhead::kNone:
    case DrawnAhead::kDrawing:
    case DrawnAhead::kPicturing:
    case DrawnAhead::kDone:
      break;
  }
  return drawnAhead_ != DrawnAhead::kDone;
}

void BookViewer::DrawAheadStep(std::uint64_t until) noexcept {
  const std::uint64_t began = clock_.NowUs();
  switch (drawnAhead_) {
    case DrawnAhead::kNone:
      // Into the list the page shown is done with, as a page asked for is.
      finder_.CopyAhead();
      drawnAheadUs_ = 0;
      madeAheadUs_ = 0;
      writtenAheadUs_ = 0;
      madeAhead_ = false;
      writtenAhead_ = false;
      drawer_.Begin(finder_.Reader(), chapter_, finder_.Lines(),
                    {.panel = panel_, .own = {letters_.get(), kLetterBytes}, .pictures = *pictures_}, margin_,
                    choices_.pageHeight);
      drawnAhead_ = DrawnAhead::kDrawing;
      [[fallthrough]];
    case DrawnAhead::kDrawing: {
      bool done = false;
      do {
        done = drawer_.Step();
      } while (!done && clock_.NowUs() < until);
      drawnAheadUs_ += clock_.NowUs() - began;
      if (done) {
        if (pictures_->Count() != 0) {
          pictures_->BeginMaking();
          madeAhead_ = true;
          drawnAhead_ = DrawnAhead::kPicturing;
        } else {
          drawnAhead_ = DrawnAhead::kDrawn;
        }
      }
      return;
    }
    case DrawnAhead::kPicturing: {
      bool more = true;
      do {
        more = pictures_->Step();
      } while (more && clock_.NowUs() < until);
      madeAheadUs_ += clock_.NowUs() - began;
      if (!more) {
        // Said once the page is taken: until then it may be given up.
        drawnAhead_ = DrawnAhead::kDrawn;
      }
      return;
    }
    case DrawnAhead::kDrawn:
      if (display_.Busy()) {
        return;
      }
      // Not by a page the cadence shows by a half refresh, which writes
      // both planes whatever went before.
      writtenAhead_ = panel_.Prepare();
      drawnAhead_ = writtenAhead_ ? DrawnAhead::kWriting : DrawnAhead::kDone;
      return;
    case DrawnAhead::kWriting:
      switch (panel_.Tick(until, false)) {
        case GlyphPanel::Turn::kFailed:
          Fail();
          return;
        case GlyphPanel::Turn::kIdle:
        case GlyphPanel::Turn::kShown:
          drawnAhead_ = DrawnAhead::kDone;
          break;
        case GlyphPanel::Turn::kWorking:
        case GlyphPanel::Turn::kWaiting:
          break;
      }
      writtenAheadUs_ += clock_.NowUs() - began;
      return;
    case DrawnAhead::kDone:
      return;
  }
}

void BookViewer::TakeDrawnAhead(DrawnAhead drawn) noexcept {
  page_ = finder_.Page();
  chapter_ = finder_.Chapter();
  note_ = Note::kNone;
  hasPage_ = true;
  picturedUs_ = 0;
  cameDrawnAhead_ = true;
  cameDrawnAheadUs_ = drawnAheadUs_;
  cameMadeAhead_ = madeAhead_;
  cameMadeAheadUs_ = madeAheadUs_;
  cameWrittenAhead_ = writtenAhead_;
  cameWrittenAheadUs_ = writtenAheadUs_;
  switch (drawn) {
    case DrawnAhead::kDrawing:
      // As a page drawn after the press is: the rest of it now.
      phase_ = Phase::kDrawing;
      return;
    case DrawnAhead::kPicturing:
      phase_ = Phase::kPicturing;
      return;
    case DrawnAhead::kNone:
    case DrawnAhead::kDrawn:
    case DrawnAhead::kWriting:
    case DrawnAhead::kDone:
      break;
  }
  // Drawn, its pictures made: shown, the panel going on from whatever of it
  // was written ahead.
  if (pictures_->Count() != 0) {
    SayPictures();
  }
  ShowDrawn();
}

bool BookViewer::WorkWaiting() const noexcept {
  if (state_ != State::kReady) {
    return false;
  }
  switch (phase_) {
    case Phase::kIdle: {
      Goal before;
      return asked_ != Asked::kNothing || waitingCount_ > 0 || AheadWanted() || DrawAheadReady() ||
             BeforeWanted(before) || (tourAsk_ != Asked::kNothing && !display_.Busy());
    }
    case Phase::kOpeningBook:
    case Phase::kSeeking:
    case Phase::kPaging:
    case Phase::kDrawing:
    case Phase::kPicturing:
    case Phase::kImporting:
      return true;
    case Phase::kShowing:
      return panel_.WorkWaiting() || AheadWanted();
    case Phase::kMenu:
      return panel_.WorkWaiting() || waitingCount_ > 0;
  }
  return false;
}

void BookViewer::Tick() noexcept {
  if (state_ != State::kReady) {
    return;
  }
  const std::uint64_t now = clock_.NowUs();
  const std::uint64_t until = now + kSliceUs;
  TakeWaiting();
  // A chapter being imported is given up for sleep, and for a press the
  // other way from a page shown, as a page on its way is; anything else
  // waits for the page.
  if (phase_ == Phase::kImporting && !importGivenUp_) {
    if (sleepAsked_) {
      stream_.SendText(making_ ? "book: the bundle being made is given up for sleep"
                               : "book: the chapter being imported is given up for sleep");
      legs_ = 0;
      GiveUpImport();
      return;
    }
    if (asked_ != Asked::kNothing && FromShown() && OtherWay(asked_, flight_)) {
      asked_ = Asked::kNothing;
      // Where the viewer went past a page on the way to the chapter, it
      // shows that page once the import is given up (AfterImport()), timed
      // from this press.
      press_ = pressAsked_;
      pressAsked_ = {};
      stream_.SendText("book: a press the other way cancels the chapter's import");
      GiveUpImport();
      return;
    }
  }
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
      if (!busy && sleepAsked_) {
        // Where the book was left, before the device sleeps.
        shelf_.SavePlace();
        // The voltages, if they are up, go off first.
        if (display_.Sleep()) {
          state_ = State::kAsleep;
        } else if (display_.Failed()) {
          Fail();
        }
        return;
      }
      // A page being written ahead does not keep what was asked waiting:
      // the panel goes on with it if it is the page asked for, and stops
      // once another is drawn.
      if ((!busy || panel_.WritingAhead()) && TakeAsked()) {
        return;
      }
      if (!busy && shelf_.PlaceKept() && now >= saveAtUs_) {
        shelf_.SavePlace();
      }
      Goal before;
      if (AheadWanted()) {
        finder_.AheadStep(chapter_, page_.next, clock_.NowUs() + kAheadSliceUs);
      } else if (DrawAheadWanted()) {
        DrawAheadStep(clock_.NowUs() + kAheadSliceUs);
      } else if (BeforeWanted(before)) {
        finder_.BeforeStep(before, clock_.NowUs() + kAheadSliceUs);
      } else if (tourAsk_ != Asked::kNothing && !busy) {
        // The page asked for is timed from now, as a page a button asks for
        // is from the press.
        asked_ = tourAsk_;
        tourAsk_ = Asked::kNothing;
        pressAsked_ = {.atUs = clock_.NowUs(), .asked = true};
      }
      return;
    }

    case Phase::kOpeningBook: {
      bool more = true;
      do {
        more = shelf_.OpenStep();
      } while (more && clock_.NowUs() < until);
      openUs_ += clock_.NowUs() - now;
      if (!more) {
        BookOpened();
      }
      return;
    }

    case Phase::kSeeking:
      do {
        Looked(finder_.SeekStep());
      } while (phase_ == Phase::kSeeking && clock_.NowUs() < until);
      openUs_ += clock_.NowUs() - now;
      return;

    case Phase::kPaging: {
      bool more = true;
      do {
        more = finder_.PageStep();
      } while (more && clock_.NowUs() < until);
      pagedUs_ += clock_.NowUs() - now;
      if (!more) {
        Looked(finder_.PagingDone());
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
            finder_.AheadStep(chapter_, page_.next, std::min(until, clock_.NowUs() + kAheadSliceUs));
          }
          return;
        case GlyphPanel::Turn::kIdle:
        case GlyphPanel::Turn::kWorking:
          return;
      }
      return;

    case Phase::kMenu: {
      if (!menuShown_) {
        switch (panel_.Tick(until, waitingCount_ > 0 || sleepAsked_)) {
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
        shelf_.SavePlace();
        if (display_.Sleep()) {
          state_ = State::kAsleep;
        } else if (display_.Failed()) {
          Fail();
        }
        return;
      }
      if (waitingCount_ > 0) {
        TakeMenuPresses();
      }
      return;
    }

    case Phase::kImporting:
      // The note that the chapter is being imported goes to the panel
      // between its steps.
      if (importNoteOn_) {
        switch (panel_.Tick(until, true)) {
          case GlyphPanel::Turn::kShown:
            importNoteOn_ = false;
            break;
          case GlyphPanel::Turn::kFailed:
            Fail();
            return;
          case GlyphPanel::Turn::kWorking:
            return;
          case GlyphPanel::Turn::kIdle:
          case GlyphPanel::Turn::kWaiting:
            break;
        }
      }
      // While the viewer waits for the panel to have the note, the loop
      // stops, and the panel writes the note in the turns after.
      do {
        ImportStep();
      } while (phase_ == Phase::kImporting && (import_ != Import::kRoom || !panel_.Writing()) &&
               clock_.NowUs() < until);
      // After the viewer frees its memory, the panel finishes the note's
      // refresh on its own, and this call ticks it.
      if (memoryOut_) {
        static_cast<void>(panel_.Busy(clock_.NowUs()));
      }
      if (phase_ == Phase::kImporting && !importNoteDrawn_ && !importGivenUp_ && import_ != Import::kReopening &&
          clock_.NowUs() - importBeganUs_ >= kImportNoteAfterUs) {
        ShowImportNote(false);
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
  finder_.Go(goal);
  phase_ = Phase::kSeeking;
}

void BookViewer::Looked(PageFinder::Found found) noexcept {
  switch (found) {
    case PageFinder::Found::kSeeking:
      phase_ = Phase::kSeeking;
      return;
    case PageFinder::Found::kPaging:
      phase_ = Phase::kPaging;
      return;
    case PageFinder::Found::kPage:
      PageFound();
      return;
    case PageFinder::Found::kRefused:
      ShowNote(Note::kRefused, finder_.Record());
      return;
    case PageFinder::Found::kCutShort:
      ShowNote(Note::kCutShort, finder_.OpenRecord());
      return;
    case PageFinder::Found::kNotImported:
      BeginImport();
      return;
    case PageFinder::Found::kNoChapter:
      Stay();
      return;
    case PageFinder::Found::kNotAgain:
      // The page that was shown cannot be made again.
      NotOpenedNote(NotOpened::kPageNotSet, "the page could not be set");
      return;
  }
}

void BookViewer::Stay() noexcept {
  if (!hasPage_) {
    NotOpenedNote(NotOpened::kNothingToShow, "no chapter of it has anything to show");
    return;
  }
  LogLine line;
  line.Text("book: nothing ")
      .Text(finder_.Wanted().direction < 0 ? "before" : "after")
      .Text(" chapter ")
      .Number(chapter_ + 1)
      .Text(" to show");
  stream_.SendText(line.View());
  if (needsShow_) {
    // The viewer gave up the page, or went past it, for what was asked. It
    // sets the page again as it was set, where the route has it. It calls
    // Go() and not BeginPage(), which calls this function through Looked().
    if (legs_ > 1) {
      --legs_;
      const Leg& leg = route_[legs_ - 1];
      flight_ = leg.asked;
      asShown_ = leg.asShown;
      Go(leg.goal);
      return;
    }
    // Otherwise it sets the page again from its first line, as asked for by
    // nothing.
    legs_ = 0;
    flight_ = Asked::kNothing;
    asShown_ = false;
    Go({.chapter = chapter_, .entry = Entry::kDown, .place = page_.first, .direction = 0});
    return;
  }
  legs_ = 0;
  phase_ = Phase::kIdle;
  if (tour_ && !tourDone_) {
    TourOn();
  }
}

void BookViewer::NotOpenedNote(NotOpened plain, std::string_view why) noexcept {
  LogLine line;
  line.Text("book: ").Text(shelf_.Name()).Text(": nothing to show (").Text(why).Text(")");
  stream_.SendText(line.View());
  whyNotOpened_ = plain;
  notOpenedWhy_ = why;
  // There is no page of the book: the buttons that go about one do nothing,
  // and closing the menu on the note tries again.
  note_ = Note::kBookNotOpened;
  noteReason_ = 0;
  page_ = layout::ChapterPage{};
  hasPage_ = false;
  needsShow_ = false;
  finder_.ForgetPage();
  NotOpenedWords(plain, noteTitle_, noteText_);
  DrawAndShowNote();
}

void BookViewer::ShowNoBooks() noexcept {
  note_ = Note::kNoBooks;
  noteReason_ = 0;
  page_ = layout::ChapterPage{};
  hasPage_ = false;
  needsShow_ = false;
  noteTitle_ = "No books";
  noteText_ = "Copy EPUB files to the ";
  noteText_ += kFolder.substr(1);
  noteText_ += " folder on the memory card.";
  DrawAndShowNote();
}

void BookViewer::ShowNote(Note note, const epub::BundleChapter& record) noexcept {
  note_ = note;
  noteReason_ = record.reason;
  chapter_ = finder_.Chapter();
  // A chapter refused has no lines, and its note is all of it; the note
  // after a chapter cut short stands at its end, after its last line. The
  // finder has no lines of it, and nothing set ahead.
  page_ = layout::ChapterPage{};
  page_.found = true;
  page_.first = note == Note::kCutShort ? finder_.End() : ChapterPlace{};
  page_.next = page_.first;
  hasPage_ = true;
  NoteWords(note, ReasonOf(record.reason), chapter_, shelf_.Chapters(), noteTitle_, noteText_);
  DrawAndShowNote();
}

void BookViewer::DrawAndShowNote() noexcept {
  // Nothing of the page before is kept on the panel, its pictures among it.
  pictures_->Clear();
  menuDrawer_.DrawNote(noteTitle_, noteText_, panel_, {letters_.get(), kLetterBytes}, margin_);
  ShowDrawn();
}

// ---- Importing a chapter not imported yet ----

void BookViewer::BeginImport() noexcept {
  importChapter_ = finder_.Wanted().chapter;
  importOf_ = shelf_.Bundle().Book();
  epubAt_ = 0;
  epubPath_.clear();
  importBeganUs_ = clock_.NowUs();
  importNoteOn_ = false;
  importNoteDrawn_ = false;
  importGivenUp_ = false;
  importFailed_ = false;
  import_ = Import::kLooking;
  phase_ = Phase::kImporting;
  LogLine line;
  line.Text("book: chapter ").Number(importChapter_ + 1).Text(" is not imported: importing it");
  stream_.SendText(line.View());
  if (!TakeImporterBeside()) {
    MakeRoom();
  }
}

void BookViewer::BeginMaking() noexcept {
  making_ = true;
  bundleBegun_ = false;
  epubAt_ = 0;
  epubPath_.clear();
  importBeganUs_ = clock_.NowUs();
  importNoteOn_ = false;
  importNoteDrawn_ = false;
  importGivenUp_ = false;
  importFailed_ = false;
  import_ = Import::kFinding;
  phase_ = Phase::kImporting;
  LogLine line;
  line.Text("book: ").Text(shelf_.Name()).Text(": ");
  switch (shelf_.ToBeMade()) {
    case BookShelf::Remake::kNoBundle:
      line.Text("no bundle yet");
      break;
    case BookShelf::Remake::kUnusable:
      line.Text("its bundle cannot be used (").Text(epub::BundleStatusName(shelf_.Unusable())).Text(")");
      break;
    case BookShelf::Remake::kOtherEpub:
      line.Text("the EPUB beside its bundle is not the one it was made of");
      break;
    case BookShelf::Remake::kNo:
      break;
  }
  line.Text(": making it from its EPUB");
  stream_.SendText(line.View());
}

void BookViewer::FindStep() noexcept {
  // The EPUB beside the bundle is the book, where there is one; otherwise
  // the first of the names a bundle's EPUB may have that is there.
  const std::string beside = shelf_.EpubBesidePath();
  bool more = false;
  if (beside.empty()) {
    more = NextEpubPath(shelf_.BundlePath(), epubAt_, epubPath_);
  } else {
    more = epubAt_++ == 0;
    epubPath_ = beside;
  }
  if (!more) {
    ImportFailed(NotImported::kNoEpub);
    return;
  }
  core::FileInfo info;
  if (storage_.Stat(epubPath_, info) != core::StorageStatus::kOk || info.isDirectory) {
    return;
  }
  epubModified_ = info.modified;
  LogLine line;
  line.Text("book: ").Text(shelf_.Name()).Text(": made from ").Text(epubPath_);
  stream_.SendText(line.View());
  if (!TakeImporterBeside()) {
    MakeRoom();
    return;
  }
  if (!importer_->OpenBook(epubPath_)) {
    ImportFailed(NotImported::kFailed);
    return;
  }
  import_ = Import::kReading;
}

bool BookViewer::TakeImporterBeside() noexcept {
  // On a device without the room, the allocation would fail every time,
  // so the viewer does not try it.
  if (giveUpMemory_) {
    return false;
  }
  importer_.reset(new (std::nothrow) BookImporter(storage_, budget_));
  if (importer_ && importer_->HasMemory()) {
    return true;
  }
  importer_.reset();
  return false;
}

void BookViewer::MakeRoom() noexcept {
  // Once the viewer frees its memory, it can draw nothing until the import
  // is over, so it shows the note first.
  ShowImportNote(true);
  import_ = Import::kRoom;
}

void BookViewer::RoomStep() noexcept {
  // The panel has the note once it has started the note's refresh, which
  // continues without the list.
  if (panel_.Writing()) {
    return;
  }
  GiveUpMemory();
  importer_.reset(new (std::nothrow) BookImporter(storage_, budget_));
  if (!importer_ || !importer_->HasMemory()) {
    importer_.reset();
    ImportFailed(NotImported::kNoMemory);
    return;
  }
  if (!making_) {
    import_ = Import::kLooking;
    return;
  }
  if (!importer_->OpenBook(epubPath_)) {
    ImportFailed(NotImported::kFailed);
    return;
  }
  import_ = Import::kReading;
}

void BookViewer::GiveUpMemory() noexcept {
  finder_.Stop();
  drawer_.Stop();
  pictures_->GiveBackMemory();
  panel_.GiveBackMemory();
  letters_.reset();
  importNoteOn_ = false;
  memoryOut_ = true;
  ++memoryGivenUp_;
  stream_.SendText(making_ ? "book: the viewer frees all the memory it can to make the book's bundle"
                           : "book: the viewer frees all the memory it can to import the chapter");
}

bool BookViewer::TakeMemoryBack() noexcept {
  memoryOut_ = false;
  // The letters and the list first, from what the importer left, as at
  // Start().
  letters_.reset(new (std::nothrow) std::uint8_t[kLetterBytes]);
  if (letters_) {
    panel_.UseOwnPictures({letters_.get(), kLetterBytes});
  }
  const bool panel = panel_.TakeMemoryBack();
  const bool finder = finder_.Start({hyphenators_.get(), hyphenatorCount_});
  const bool drawer = drawer_.Start();
  return letters_ && panel && finder && drawer;
}

void BookViewer::ImportStep() noexcept {
  switch (import_) {
    case Import::kLooking: {
      if (!NextEpubPath(shelf_.BundlePath(), epubAt_, epubPath_)) {
        ImportFailed(NotImported::kNoEpub);
        return;
      }
      core::FileInfo info;
      if (storage_.Stat(epubPath_, info) != core::StorageStatus::kOk || info.isDirectory ||
          info.size != importOf_.epubBytes) {
        return;
      }
      if (importer_->OpenBookOf(epubPath_, importOf_)) {
        import_ = Import::kOpening;
      }
      return;
    }

    case Import::kOpening: {
      if (importer_->Step()) {
        return;
      }
      if (importer_->CurrentState() != BookImporter::State::kBookOpen) {
        // Another book of the same name and length: the next name is
        // looked at. This one, which could not be read, is no good either.
        if (importer_->Failed() == BookImporter::Failure::kNotTheBook) {
          import_ = Import::kLooking;
          return;
        }
        ImportFailed(NotImported::kFailed);
        return;
      }
      LogLine line;
      line.Text("book: chapter ").Number(importChapter_ + 1).Text(" is imported from ").Text(epubPath_);
      stream_.SendText(line.View());
      // What reads the bundle lets go of it while the importer adds to it.
      finder_.Close();
      shelf_.CloseBundle();
      bundleClosed_ = true;
      if (!importer_->BeginAdding(shelf_.BundlePath())) {
        ImportFailed(NotImported::kFailed);
        return;
      }
      import_ = Import::kAdding;
      return;
    }

    case Import::kAdding:
      if (importer_->Step()) {
        return;
      }
      if (importer_->CurrentState() != BookImporter::State::kAdding || !importer_->BeginChapter(importChapter_)) {
        ImportFailed(NotImported::kFailed);
        return;
      }
      import_ = Import::kChapter;
      return;

    case Import::kChapter: {
      if (importer_->Step()) {
        return;
      }
      if (importer_->CurrentState() != BookImporter::State::kAdding) {
        ImportFailed(NotImported::kFailed);
        return;
      }
      ++imported_;
      const epub::BundleChapter& record = importer_->Record();
      LogLine line;
      line.Text("book: chapter ")
          .Number(importChapter_ + 1)
          .Text(" imported in ")
          .Number((clock_.NowUs() - importBeganUs_) / 1000)
          .Text(" ms: ")
          .Text(epub::ChapterStateName(record.state))
          .Text(", ")
          .Count(record.blocks, " block", " blocks");
      stream_.SendText(line.View());
      FinishImport();
      return;
    }

    case Import::kRoom:
      RoomStep();
      return;

    case Import::kReopening:
      if (shelf_.OpenStep()) {
        return;
      }
      bundleClosed_ = false;
      if (!shelf_.Opened()) {
        NotOpenedNote(NotOpened::kUnreadable, epub::BundleStatusName(shelf_.Bundle().Status()));
        return;
      }
      AfterImport();
      return;

    case Import::kFinding:
      FindStep();
      return;

    case Import::kReading:
      if (importer_->Step()) {
        return;
      }
      if (importer_->CurrentState() != BookImporter::State::kBookOpen) {
        ImportFailed(NotImported::kFailed);
        return;
      }
      // Whatever is at the bundle's path is made again from nothing, and is
      // taken away if it is not finished.
      bundleBegun_ = true;
      if (!importer_->BeginBundle(shelf_.BundlePath(), epubModified_, kMadeBy)) {
        bundleBegun_ = importer_->Failed() != BookImporter::Failure::kBundleNotCreated;
        ImportFailed(NotImported::kFailed);
        return;
      }
      import_ = Import::kMaking;
      return;

    case Import::kMaking: {
      if (importer_->Step()) {
        return;
      }
      if (importer_->CurrentState() != BookImporter::State::kBookOpen) {
        ImportFailed(NotImported::kFailed);
        return;
      }
      bundleBegun_ = false;
      ++booksMade_;
      LogLine line;
      line.Text("book: ")
          .Text(shelf_.Name())
          .Text(": its bundle made in ")
          .Number((clock_.NowUs() - importBeganUs_) / 1000)
          .Text(" ms, of ")
          .Count(importer_->Package().Spine().size(), " document", " documents")
          .Text(", none imported yet");
      stream_.SendText(line.View());
      FinishImport();
      return;
    }
  }
}

void BookViewer::ImportFailed(NotImported why) noexcept {
  importFailed_ = true;
  whyNot_ = why;
  LogLine line;
  if (making_) {
    line.Text("book: ").Text(shelf_.Name()).Text(": its bundle could not be made (");
  } else {
    line.Text("book: chapter ").Number(importChapter_ + 1).Text(" could not be imported (");
  }
  line.Text(NotImportedName(why));
  if (why == NotImported::kFailed && importer_) {
    line.Text(": ").Text(BookImporter::FailureName(importer_->Failed())).Text(", ").Text(importer_->FailedStatus());
  }
  line.Text(")");
  stream_.SendText(line.View());
  FinishImport();
}

void BookViewer::FinishImport() noexcept {
  importer_.reset();
  if (bundleBegun_) {
    // A bundle not finished is taken away, so as not to be taken for one.
    bundleBegun_ = false;
    const core::StorageStatus removed = storage_.Remove(shelf_.BundlePath());
    LogLine line;
    line.Text("book: ")
        .Text(shelf_.Name())
        .Text(": the bundle begun is taken away (")
        .Text(core::StorageStatusName(removed))
        .Text(")");
    stream_.SendText(line.View());
  }
  if (memoryOut_ && !TakeMemoryBack()) {
    stream_.SendText(making_ ? "book: no memory to set it in once its bundle was made"
                             : "book: no memory to set it in once the chapter was imported");
    Fail();
    return;
  }
  if (making_) {
    AfterMaking();
    return;
  }
  if (bundleClosed_) {
    if (const std::string_view why = shelf_.BeginReopen(); !why.empty()) {
      bundleClosed_ = false;
      NotOpenedNote(NotOpened::kUnreadable, why);
      return;
    }
    import_ = Import::kReopening;
    phase_ = Phase::kImporting;
    return;
  }
  AfterImport();
}

void BookViewer::AfterImport() noexcept {
  finder_.Book(shelf_.Bundle(), shelf_.File(), shelf_.Language());
  // The note that it was being imported, if it is still being written, is
  // given up for what follows.
  if (importNoteOn_ && panel_.Writing()) {
    panel_.GiveUp();
  }
  importNoteOn_ = false;
  if (importGivenUp_) {
    if (!FromShown()) {
      // No page of the book is on the panel to go back to.
      phase_ = Phase::kIdle;
      return;
    }
    // Where the viewer went past a page on the way to the chapter, it shows
    // that page, as it was set, in place of the note.
    if (legs_ > 1) {
      BackAlongRoute();
      return;
    }
    BackToShown();
    if (importNoteDrawn_ && !sleepAsked_) {
      ShowShownAgain();
    }
    return;
  }
  if (importFailed_) {
    ShowNotImported();
    return;
  }
  // The page looked for, found again in the chapter now imported.
  finder_.Again();
  phase_ = Phase::kSeeking;
}

void BookViewer::AfterMaking() noexcept {
  making_ = false;
  // The note that it was being made, if it is still being written, is given
  // up for what follows.
  if (importNoteOn_ && panel_.Writing()) {
    panel_.GiveUp();
  }
  importNoteOn_ = false;
  if (importGivenUp_) {
    // Only sleep gives it up, and there is no page of the book to go back to.
    phase_ = Phase::kIdle;
    return;
  }
  if (importFailed_) {
    // A file that is no bundle, with no EPUB of its name, is no book.
    if (whyNot_ == NotImported::kNoEpub && shelf_.Unusable() == epub::BundleStatus::kNotBundle) {
      NotOpenedNote(NotOpened::kNotABook, epub::BundleStatusName(epub::BundleStatus::kNotBundle));
      return;
    }
    ShowBookNotImported();
    return;
  }
  // Opened as any book is, and not made again if it still cannot be used.
  madeBook_ = true;
  if (const std::string_view why = shelf_.BeginReopen(); !why.empty()) {
    NotOpenedNote(NotOpened::kUnreadable, why);
    return;
  }
  phase_ = Phase::kOpeningBook;
}

void BookViewer::ShowBookNotImported() noexcept {
  note_ = Note::kBookNotImported;
  noteReason_ = 0;
  // There is no page of the book: the buttons that go about one do nothing,
  // and closing the menu on the note tries again.
  page_ = layout::ChapterPage{};
  hasPage_ = false;
  needsShow_ = false;
  finder_.ForgetPage();
  BookNotImportedWords(whyNot_, noteTitle_, noteText_);
  DrawAndShowNote();
}

void BookViewer::GiveUpImport() noexcept {
  importGivenUp_ = true;
  // Once it is being opened again, it is let finish that.
  if (import_ != Import::kReopening) {
    FinishImport();
  }
}

void BookViewer::ShowImportNote(bool atOnce) noexcept {
  std::string text;
  LogLine line;
  if (making_) {
    // The book's title, once its package has been read whole.
    const std::string_view title =
        importer_ && import_ == Import::kMaking ? importer_->Package().Title() : std::string_view();
    importTitle_ = title.empty() ? std::string("Preparing the book") : "Preparing " + std::string(title);
    text = "The book is being prepared for reading, and will open when it is ready.";
    line.Text("book: ")
        .Text(shelf_.Name())
        .Text(atOnce ? ": the viewer shows the note before it frees its memory to make the bundle"
                     : ": its bundle is taking a while to make: a note says it is");
  } else {
    importTitle_ =
        "Preparing chapter " + std::to_string(importChapter_ + 1) + " of " + std::to_string(importOf_.documents);
    text = "This chapter is being prepared for reading, and will open when it is ready.";
    line.Text("book: chapter ")
        .Number(importChapter_ + 1)
        .Text(atOnce ? ": the viewer shows the note before it frees its memory to import the chapter"
                     : " is taking a while to import: a note says it is being imported");
  }
  pictures_->Clear();
  menuDrawer_.DrawNote(importTitle_, text, panel_, {letters_.get(), kLetterBytes}, margin_);
  // When the viewer shows the note at once, before an import that may end
  // soon, it uses a fast refresh where the panel can, as for a page turn.
  // The viewer shows the page after the import anew in any case.
  panel_.Show(atOnce ? GlyphPanel::Change::kTurn : GlyphPanel::Change::kAnew);
  importNoteOn_ = true;
  importNoteDrawn_ = true;
  stream_.SendText(line.View());
}

void BookViewer::ShowNotImported() noexcept {
  note_ = Note::kNotImported;
  noteReason_ = 0;
  chapter_ = importChapter_;
  // Like a chapter refused, it is the note and nothing else.
  page_ = layout::ChapterPage{};
  page_.found = true;
  hasPage_ = true;
  NotImportedWords(whyNot_, chapter_, shelf_.Chapters(), noteTitle_, noteText_);
  DrawAndShowNote();
}

void BookViewer::PageFound() noexcept {
  page_ = finder_.Page();
  chapter_ = finder_.Chapter();
  note_ = Note::kNone;
  hasPage_ = true;
  // A press that waits for this page to be set goes past it before the
  // viewer draws any of it: the next turn begins with that press
  // (TakeOver()).
  BeginDrawing();
}

// ---- Drawing the page ----

void BookViewer::BeginDrawing() noexcept {
  picturedUs_ = 0;
  drawer_.Begin(finder_.Reader(), chapter_, finder_.Lines(),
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
  const bool turned = hasShown_ && shownBook_ == shelf_.Book() && shownChapter_ == chapter_;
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
  const std::uint32_t total = shelf_.Bundle().Book().pictures;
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
  if (cameMadeAhead_) {
    line.Text(" (made ahead in ").Number(cameMadeAheadUs_ / 1000).Text(" ms)");
  }
  stream_.SendText(line.View());
}

void BookViewer::Finished() noexcept {
  ++shown_;
  needsShow_ = false;
  LogLine line;
  if (note_ == Note::kBookNotImported || note_ == Note::kBookNotOpened || note_ == Note::kNoBooks) {
    if (note_ == Note::kNoBooks) {
      line.Text("book: the note that there are no books in ").Text(kFolder);
    } else if (note_ == Note::kBookNotOpened) {
      line.Text("book: ")
          .Text(shelf_.Name())
          .Text(": the note that it cannot be opened (")
          .Text(notOpenedWhy_)
          .Text(")");
    } else {
      line.Text("book: ")
          .Text(shelf_.Name())
          .Text(": the note that it could not be imported (")
          .Text(NotImportedName(whyNot_))
          .Text(")");
    }
    stream_.SendText(line.View());
    line.Clear();
    line.Text("book: the panel: planes ");
  } else if (note_ != Note::kNone) {
    line.Text("book: chapter ")
        .Number(chapter_ + 1)
        .Text(": the note that it is ")
        .Text(note_ == Note::kRefused    ? "refused"
              : note_ == Note::kCutShort ? "cut short"
                                         : "not imported")
        .Text(" (")
        .Text(note_ == Note::kNotImported ? NotImportedName(whyNot_) : epub::ImportReasonName(ReasonOf(noteReason_)))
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
    if (asShown_) {
      line.Text(" (as it was shown)");
    }
    if (finder_.CameAhead()) {
      line.Text(" (set ahead in ").Number(finder_.CameAheadUs() / 1000).Text(" ms)");
    }
    line.Text(", drawn ").Number(drawnUs_ / 1000).Text(" ms");
    if (cameDrawnAhead_) {
      line.Text(" (drawn ahead in ").Number(cameDrawnAheadUs_ / 1000).Text(" ms)");
    }
    // What the panel took has a line of its own: with it, a page's line
    // would be longer than a line of log text may be.
    stream_.SendText(line.View());
    line.Clear();
    line.Text("book: the panel: planes ");
  } else {
    line.Text("book: an empty page: planes ");
  }
  line.Number(panel_.PlanesUs() / 1000).Text(" ms");
  if (cameWrittenAhead_) {
    line.Text(" (written ahead in ").Number(cameWrittenAheadUs_ / 1000).Text(" ms)");
  }
  line.Text(", ").Text(panel_.RefreshName()).Text(" ").Number(panel_.RefreshUs() / 1000).Text(" ms");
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
    note(left.letters, " letter", " letters", " not drawn, no room left");
    note(left.markers, " marker", " markers", " not drawn, no room left");
    note(left.rules, " rule", " rules", " not drawn, no room left");
    note(left.lines, " line under or through text", " lines under or through text", " not drawn, no room left");
    note(left.pictures, " picture", " pictures", " not placed");
    stream_.SendText(notes.View());
  }
  if (press_.atUs != 0) {
    LogLine pressed;
    pressed.Text(press_.asked ? "book: from the tour's asking, " : "book: from the press, ")
        .Number(panel_.PressToRefreshUs() / 1000)
        .Text(" ms to the refresh and ")
        .Number(panel_.PressToShownUs() / 1000)
        .Text(" ms to the page");
    stream_.SendText(pressed.View());
  }
  hasShown_ = hasPage_;
  shownBook_ = shelf_.Book();
  shownChapter_ = chapter_;
  shownPage_ = page_;
  shownNote_ = note_;
  // The panel no longer shows a note that a chapter or a book is being
  // prepared.
  importNoteDrawn_ = false;
  RememberShown();
  asShown_ = false;
  press_ = {};
  flight_ = Asked::kNothing;
  legs_ = 0;
  finder_.ForgetCameAhead();
  cameDrawnAhead_ = false;
  cameMadeAhead_ = false;
  cameWrittenAhead_ = false;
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
      .Text(" in their block's own face with every number in use, ")
      .Number(setting_.RunsNotHeld())
      .Text(" with no room to hold their face");
  stream_.SendText(line.View());
}

void BookViewer::TourOn() noexcept {
  // The first page of a book is one of those gone forward through.
  ++tourSteps_;
  // Asked for once nothing is left to do ahead (Tick()).
  if (tourSteps_ < kTourForward) {
    tourAsk_ = Asked::kNextPage;
  } else if (tourSteps_ < kTourForward + kTourBack) {
    tourAsk_ = Asked::kPreviousPage;
  } else {
    tourSteps_ = 0;
    if (shelf_.Book() + 1 >= shelf_.Names().size()) {
      tourDone_ = true;
      stream_.SendText("book: the tour is done.");
      return;
    }
    tourAsk_ = Asked::kBook;
    bookAsked_ = shelf_.Book() + 1;
  }
}

// ---- The menu ----

void BookViewer::OpenMenu() noexcept {
  menu_.Open(kMenuTop);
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

void BookViewer::TakeMenuPresses() noexcept {
  // The menu is shown once after all the presses, timed from the last
  // press that changed it.
  bool changed = false;
  GlyphPanel::Press last;
  while (waitingCount_ > 0) {
    const Waiting oldest = PopWaiting();
    switch (menu_.Act(oldest.action)) {
      case Menu::Result::kNothing:
        break;
      case Menu::Result::kMoved:
      case Menu::Result::kEntered:
      case Menu::Result::kLeft:
      case Menu::Result::kChosen:
        changed = true;
        last = oldest.press;
        break;
      case Menu::Result::kClosed:
        // The press that closed the menu asks for the page again, and the
        // presses after it wait for that page.
        pressAsked_ = oldest.press;
        CloseMenu();
        return;
    }
  }
  if (changed) {
    press_ = last;
    ShowMenu();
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
      return "Alignment";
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
      return shelf_.Names().size();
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
        return std::string("Alignment: ") + (at < kJustificationNames.size() ? kJustificationNames[at] : "");
      }
      return "Books";
    case kMenuFont:
      return index == 0 ? "Size: " + size : std::string("Typeface: ") + KindName(choices_.kind);
    case kMenuSize:
      return index < setting_.Steps().size() ? std::to_string(setting_.Steps()[index]) + " px" : std::string();
    case kMenuTypeface: {
      // One the image has no face of is said to be so, and choosing it does
      // nothing.
      const std::string name = index == 0 ? "Serif" : "Sans";
      return HasRegular(fonts_, index == 0 ? draw::FaceRole::kSerif : draw::FaceRole::kSans)
                 ? name
                 : name + " (not available)";
    }
    case kMenuLines:
      return index < kJustificationLabels.size() ? kJustificationLabels[index] : "";
    case kMenuBooks:
      return index < shelf_.Names().size() ? shelf_.Names()[index] : std::string();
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
      return {.kind = MenuItem::Kind::kOption, .current = index == shelf_.Book()};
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
        finder_.Forget();
        ForgetShown();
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
  finder_.Forget();
  ForgetShown();
  menuChanged_ = true;
  LogLine line;
  line.Text("book: read in the ").Text(KindName(choices_.kind)).Text(" at ").Number(setting_.Size()).Text(" px");
  stream_.SendText(line.View());
  return true;
}

void BookViewer::Fail() noexcept {
  shelf_.File().Close();
  state_ = State::kFailed;
}

}  // namespace bn::reader
