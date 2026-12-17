#include "reader/book_viewer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/slot_file.h"
#include "core/storage.h"
#include "draw/font.h"
#include "epub/import_reason.h"
#include "hyphenation/built_in.h"
#include "layout/chapter_hyphenators.h"
#include "layout/hyphenator.h"
#include "layout/reading_choices.h"
#include "reader/card_paths.h"
#include "reader/log_line.h"
#include "reader/page_pictures.h"
#include "reader/settings_file.h"

namespace bn::reader {

namespace {

using layout::ChapterPlace;

// Whether the image has a regular face of `kind` at any size, which laying out
// text in that kind needs.
bool HasRegular(const draw::FontImage& fonts, draw::FaceRole kind) noexcept {
  for (std::size_t i = 0; i < fonts.Faces(); ++i) {
    const draw::Face face = fonts.FaceAt(i);
    if (face.Valid() && face.Role() == kind && face.Style() == 0) {
      return true;
    }
  }
  return false;
}

// The reason that a chapter's record states, as the importer defines it: kNone
// for a number that names no reason.
epub::ImportReason ReasonOf(std::uint8_t reason) noexcept {
  return reason < epub::kImportReasons ? static_cast<epub::ImportReason>(reason) : epub::ImportReason::kNone;
}

// The title of a note that the viewer cannot open the book whose file is
// named `file`: the book's name, so that the reader knows which book it is.
std::string CannotOpenTitle(std::string_view file) {
  const std::string_view label = BookMenu::BookLabel(file);
  return label.empty() ? std::string("This book cannot be opened") : std::string(label) + " cannot be opened";
}

// The words of a note: which chapter, and why, in words that someone reading
// the book can understand without knowing how a book is imported. The note
// calls importing "preparing", and states what the person reading can do where
// there is something to do.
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

// The words of the note that the viewer could not import a chapter now.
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
    case BookViewer::NotImported::kCardFailed:
      text =
          "The device could not read the book's EPUB file from the memory card. Open and close the menu to try "
          "again.";
      return;
    case BookViewer::NotImported::kCardFull:
      text = "The memory card is full. To open this chapter, delete files that you no longer need from the card.";
      return;
    case BookViewer::NotImported::kTooLarge:
      text = "This book is too large for this device to prepare its chapters.";
      return;
    case BookViewer::NotImported::kFailed:
      break;
  }
  text = "Something went wrong while preparing it from the book's EPUB file.";
}

// The words of the note that the viewer could not make the bundle of the
// book whose file is named `file` now.
void BookNotImportedWords(BookViewer::NotImported why, std::string_view file, std::string& title, std::string& text) {
  title = CannotOpenTitle(file);
  switch (why) {
    case BookViewer::NotImported::kNoEpub:
      text =
          "To open this book, the device needs to prepare it again from its EPUB file, which is not on the memory "
          "card. Copy it back to the card to read this book.";
      return;
    case BookViewer::NotImported::kNoMemory:
      text = "The device does not have enough free memory to prepare it right now.";
      return;
    case BookViewer::NotImported::kCardFull:
      text = "The memory card is full. To open this book, delete files that you no longer need from the card.";
      return;
    case BookViewer::NotImported::kTooLarge:
      text = "This book is too large for this device to open.";
      return;
    case BookViewer::NotImported::kFailed:
    case BookViewer::NotImported::kCardFailed:  // Only a chapter's import ends this way.
      break;
  }
  text = "Something went wrong while preparing it from its EPUB file.";
}

// The words of the note that the viewer cannot open the book whose file is
// named `file`, or show its page.
void NotOpenedWords(BookViewer::NotOpened why, std::string_view file, std::string& title, std::string& text) {
  title = CannotOpenTitle(file);
  switch (why) {
    case BookViewer::NotOpened::kNotABook:
      text = "This file is not a book the device can read.";
      return;
    case BookViewer::NotOpened::kNameTooLong:
      text = "The name of its file on the memory card is too long. Give the file a shorter name to read this book.";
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
    case BookViewer::NotOpened::kPageNotRead:
      title = "This page cannot be shown";
      text = "The device could not read the book from the memory card. Open and close the menu to try again.";
      return;
  }
  text = "The device could not read it from the memory card.";
}

// What the viewer logs where it could not draw the page shown again to put
// the band over it.
constexpr std::string_view kBandNotRedrawn =
    "book: asleep: the page shown could not be drawn again, so the screen shows a plain page";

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
      importer_(storage, clock, stream, shelf_, budget) {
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
    line.Text("book: the fonts image is not valid (").Text(draw::FontStatusName(status)).Text(").");
    stream_.SendText(line.View());
    Fail();
    return;
  }
  const std::span<const hyphenation::Patterns> tables = hyphenation::BuiltIn();
  hyphenators_.reset(new (std::nothrow) layout::Hyphenator[tables.size()]);
  hyphenatorCount_ = hyphenators_ ? tables.size() : 0;
  for (std::size_t i = 0; i < hyphenatorCount_; ++i) {
    if (hyphenators_[i].Open(tables[i].table) != layout::HyphenStatus::kOk) {
      stream_.SendText("book: the viewer cannot open a built-in hyphenation table.");
    }
  }
  if (!panel_.Start()) {
    stream_.SendText("book: the panel did not start, or the viewer cannot allocate the memory for a page");
    Fail();
    return;
  }
  if (!memory_.Allocate(panel_, finder_, drawer_, {hyphenators_.get(), hyphenatorCount_}, storage_, clock_,
                        kPictureCache, std::max<std::uint32_t>(display_.Levels(), 2))) {
    stream_.SendText("book: the viewer cannot allocate the memory to set the text");
    Fail();
    return;
  }

  choices_.kind = draw::FaceRole::kSerif;
  choices_.size = kFirstSize;
  const std::optional<ReaderSettings> kept = ReadSettings();
  margin_ = std::min(margin_, MostMargin(panel_.PageWidth(), panel_.PageHeight()));
  choices_.pageWidth = static_cast<std::uint16_t>(std::max<std::int32_t>(panel_.PageWidth() - (2 * margin_), 1));
  choices_.pageHeight = static_cast<std::uint16_t>(std::max<std::int32_t>(panel_.PageHeight() - (2 * margin_), 1));
  choices_.pageMargin = margin_;
  if (!ChooseKept(kept)) {
    stream_.SendText("book: the fonts image has no regular serif or sans face.");
    Fail();
    return;
  }
  state_ = State::kReady;
  const core::StorageStatus listed = shelf_.List();
  if (shelf_.Names().empty()) {
    ShowNoBooks(listed);
    if (tour_) {
      tourDone_ = true;
      stream_.SendText("book: the tour is done.");
    }
    return;
  }
  OpenBook(KeptBook(kept));
}

std::optional<ReaderSettings> BookViewer::ReadSettings() noexcept {
  if (tour_) {
    return std::nullopt;
  }
  const std::expected<ReaderSettings, core::SlotStatus> read = settingsFile_.Read(kSettingsPath);
  if (!read) {
    if (read.error() == core::SlotStatus::kStoreFailed) {
      LogLine line;
      line.Text("book: the viewer could not read its settings (")
          .Text(core::StorageStatusName(settingsFile_.StoreStatus()))
          .Text(")");
      stream_.SendText(line.View());
    } else {
      // The card has no settings, so there are none to keep.
      settingsKnown_ = true;
    }
    return std::nullopt;
  }
  settingsKnown_ = true;
  settingsSaved_ = *read;
  choices_.kind = read->kind;
  sleepScreen_ = read->sleepScreen;
  // The settings keep the light's position even on a device without a
  // light, for a card that moves between devices.
  lightKept_ = read->light;
  if (lightKept_ && light_ != nullptr) {
    light_->Set(core::LightAt(*lightKept_));
  }
  if (!justificationGiven_) {
    choices_.justification = read->justification;
  }
  LogLine line;
  line.Text("book: its settings are read: size ")
      .Number(std::size_t{read->sizeStep} + 1)
      .Text(" of the image's, the ")
      .Text(BookMenu::KindName(read->kind))
      .Text(", ")
      .Text(layout::JustificationName(read->justification))
      .Text("; asleep, ")
      .Text(SleepScreenName(read->sleepScreen));
  if (read->light) {
    line.Text("; the light at ").Number(*read->light);
  }
  stream_.SendText(line.View());
  return *read;
}

bool BookViewer::ChooseKept(const std::optional<ReaderSettings>& kept) noexcept {
  if (!Choose()) {
    choices_.kind = choices_.kind == draw::FaceRole::kSerif ? draw::FaceRole::kSans : draw::FaceRole::kSerif;
    if (!Choose()) {
      return false;
    }
  }
  if (kept) {
    // The kept size's position, among the sizes this image has.
    const std::span<const std::uint16_t> steps = setting_.Steps();
    if (!steps.empty()) {
      choices_.size = steps[std::min<std::size_t>(kept->sizeStep, steps.size() - 1)];
      if (!Choose()) {
        choices_.size = kFirstSize;
        (void)Choose();
      }
    }
  }
  return true;
}

std::size_t BookViewer::KeptBook(const std::optional<ReaderSettings>& kept) const {
  if (!kept || kept->Book().empty()) {
    return 0;
  }
  const std::vector<std::string>& names = shelf_.Names();
  for (std::size_t i = 0; i < names.size(); ++i) {
    std::string path(BookShelf::kFolder);
    path += '/';
    path += names[i];
    if (path == kept->Book()) {
      return i;
    }
  }
  stream_.SendText("book: the book it had open is not on the card: it opens the first");
  return 0;
}

ReaderSettings BookViewer::Settings() const {
  ReaderSettings settings;
  const std::span<const std::uint16_t> steps = setting_.Steps();
  const auto step = static_cast<std::size_t>(std::find(steps.begin(), steps.end(), setting_.Size()) - steps.begin());
  settings.sizeStep = static_cast<std::uint8_t>(std::min<std::size_t>(step < steps.size() ? step : 0, 255));
  settings.kind = choices_.kind;
  settings.justification = choices_.justification;
  if (justificationGiven_) {
    // An alignment that Justify() chose is for this run: the settings keep
    // their own, or left where they had none.
    settings.justification = settingsSaved_ ? settingsSaved_->justification : layout::Justification::kRagged;
  }
  settings.sleepScreen = sleepScreen_;
  settings.light = lightKept_;
  if (shelf_.Book() < shelf_.Names().size()) {
    (void)settings.SetBook(shelf_.EpubPath());
  }
  return settings;
}

void BookViewer::SaveSettings() noexcept {
  settingsDue_ = false;
  // On a tour, and with no book listed, the viewer keeps the settings as
  // they are: with no card, the settings would name no book. Nor does it
  // save the first book and size over settings that it could not read.
  if (tour_ || state_ == State::kNotStarted || shelf_.Names().empty() || !settingsKnown_) {
    return;
  }
  const ReaderSettings settings = Settings();
  if (settingsSaved_ && *settingsSaved_ == settings) {
    return;
  }
  const std::uint64_t began = clock_.NowUs();
  if (!settingsFolderMade_) {
    const core::StorageStatus made = core::MakeDirectories(storage_, kReaderFolder);
    settingsFolderMade_ = made == core::StorageStatus::kOk || made == core::StorageStatus::kExists;
  }
  const core::SlotStatus status = settingsFile_.Write(kSettingsPath, settings);
  LogLine line;
  if (status != core::SlotStatus::kOk) {
    // The viewer tries again when it next saves.
    settingsFolderMade_ = false;
    line.Text("book: the viewer could not save its settings (")
        .Text(core::SlotStatusName(status))
        .Text(", ")
        .Text(core::StorageStatusName(settingsFile_.StoreStatus()))
        .Text(")");
    stream_.SendText(line.View());
    return;
  }
  settingsSaved_ = settings;
  line.Text("book: its settings are saved, in ").Number((clock_.NowUs() - began) / 1000).Text(" ms");
  stream_.SendText(line.View());
}

void BookViewer::SaveWhereLeft() noexcept {
  shelf_.SavePlace();
  SaveSettings();
}

bool BookViewer::Choose() noexcept {
  // Pages laid out with other choices have other places.
  count_.Reset();
  if (!setting_.Choose(choices_)) {
    return false;
  }
  // The lines above and below the page take their room from the page's
  // text, unless they would leave it less than half the panel.
  const std::int32_t full = panel_.PageHeight() - (2 * margin_);
  const std::int32_t room = pageLines_ ? menuDrawer_.PageLineRoom() : 0;
  const bool lines = room > 0 && full - (2 * room) >= panel_.PageHeight() / 2;
  lineRoom_ = lines ? static_cast<std::uint16_t>(room) : 0;
  choices_.pageHeight = static_cast<std::uint16_t>(std::max<std::int32_t>(full - (2 * lineRoom_), 1));
  return setting_.Choose(choices_);
}

void BookViewer::OpenBook(std::size_t index) noexcept {
  if (aheadImport_ == AheadImport::kImporting) {
    stream_.SendText("book: another book abandons the import ahead");
  }
  DropImportAhead();
  // The shelf opens the other book's bundle, in place of opening this one's
  // again.
  aheadImport_ = AheadImport::kNone;
  ForgetShown();
  contents_.Forget();
  entryShown_.reset();
  bookPending_ = true;
  legs_ = 0;
  drawnAhead_ = DrawnAhead::kNone;
  count_.Reset();
  memory_.Pictures().NoBook();
  epubSaid_ = false;
  finder_.Close();
  hasPage_ = false;
  note_ = Note::kNone;
  needsShow_ = false;
  BeginTimes();
  madeBook_ = false;
  if (const std::string_view why = shelf_.BeginOpen(index); !why.empty()) {
    if (shelf_.ToBeMade() != BookShelf::Remake::kNo) {
      BeginMaking();
      return;
    }
    // A name that is too long has its own note, which asks the person reading
    // to give the file a shorter name.
    NotOpenedNote(shelf_.NameTooLong() ? NotOpened::kNameTooLong : NotOpened::kUnreadable, why);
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
      NotOpenedNote(NotOpened::kNotPrepared, "the viewer cannot open the bundle it made");
    }
    return;
  }
  memory_.Pictures().Book(shelf_.Bundle(), shelf_.EpubPath());
  titles_.Forget();
  aheadChooser_.BookOpened();
  bookTitle_ = {};
  if (shelf_.Bundle().ReadString(epub::BundleString::kTitle, bookTitleRoom_, bookTitle_) != epub::BundleStatus::kOk) {
    bookTitle_ = {};
  }
  // The kind of face that most of the book's text is in decides which of the
  // image's kinds a run is laid out in, so the viewer chooses the faces again.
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
      .Text("; laid out in the ")
      .Text(BookMenu::KindName(choices_.kind))
      .Text(" at ")
      .Number(setting_.Size())
      .Text(" px");
  stream_.SendText(line.View());
  if (!tour_ && shelf_.ReadPlace()) {
    finder_.GoWhereLeft(shelf_.Left());
    fromWhereLeft_ = true;
    phase_ = Phase::kSeeking;
    return;
  }
  Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
}

void BookViewer::KeepPlace() noexcept {
  // The viewer does not save a page that the drawer could not draw as far as
  // its first block, because its place is not known well enough. Nor does it
  // save a page with nothing on it, or a note, which is not a place in the
  // book.
  if (tour_ || !hasPage_ || note_ != Note::kNone || !drawer_.SourceKnown() || !shelf_.Bundle().IsOpen()) {
    return;
  }
  shelf_.KeepPlace(chapter_, page_.first, drawer_.Source());
  saveAtUs_ = clock_.NowUs() + kSaveAfterUs;
  // The page may be the first of another book, or laid out in another size,
  // typeface or alignment.
  settingsDue_ = true;
}

void BookViewer::OnInput(const core::InputEvent& event) noexcept {
  if (state_ != State::kReady || sleepAsked_) {
    edgeFinger_ = EdgeFinger::kNone;
    return;
  }
  if (TakeEdgeFinger(event)) {
    return;
  }
  // A page of controls in the menu takes each event as it comes, once the panel
  // has shown the page and no press waits, so that a slider follows a finger
  // while the panel refreshes.
  if (menu_.TakesEvents() && phase_ == Phase::kMenu && waitingCount_ == 0 && !panelDown_) {
    restSinceUs_ = clock_.NowUs();
    menu_.TakeEvent(event);
    return;
  }
  const bool touch = event.kind == core::InputEventKind::kTouch;
  const Action action = ActionOf(event);
  if (action == Action::kNone && !touch) {
    return;
  }
  if (touch) {
    menu_.NoteTouch();
  }
  const Waiting waiting = {.action = action,
                           .press = {.atUs = event.timeUs, .button = event.button},
                           .touch = touch,
                           .across = event.across,
                           .down = event.down};
  // A touch on the top edge of a page may be the start of a swipe down, so
  // it waits for the finger's moves and its lift. A touch on the menu acts
  // where it lands, and a touch while the panel is down starts it again at
  // once (AddWaiting()).
  if (touch && !panelDown_ && !menu_.IsOpen() && OnSwipeEdge(event.down, swipe_)) {
    restSinceUs_ = clock_.NowUs();
    edgeFinger_ = EdgeFinger::kLanded;
    edgeTouch_ = waiting;
    return;
  }
  AddWaiting(waiting);
}

bool BookViewer::TakeEdgeFinger(const core::InputEvent& event) noexcept {
  if (edgeFinger_ == EdgeFinger::kNone || !core::IsFinger(event.kind)) {
    return false;
  }
  if (event.kind == core::InputEventKind::kTouch) {
    // Another finger landed, and the panel never reported that the one on
    // the edge lifted: that one was a touch.
    if (edgeFinger_ == EdgeFinger::kLanded) {
      AddWaiting(edgeTouch_);
    }
    edgeFinger_ = EdgeFinger::kNone;
    return false;
  }
  if (edgeFinger_ == EdgeFinger::kSwiped) {
    if (event.kind == core::InputEventKind::kTouchLift) {
      edgeFinger_ = EdgeFinger::kNone;
    }
    return true;
  }
  if (SwipedDown(edgeTouch_.across, edgeTouch_.down, event.across, event.down, swipe_)) {
    Waiting swiped = edgeTouch_;
    swiped.action = Action::kMenu;
    swiped.swipe = true;
    edgeFinger_ = event.kind == core::InputEventKind::kTouchLift ? EdgeFinger::kNone : EdgeFinger::kSwiped;
    AddWaiting(swiped);
    return true;
  }
  if (event.kind == core::InputEventKind::kTouchLift) {
    edgeFinger_ = EdgeFinger::kNone;
    AddWaiting(edgeTouch_);
  }
  return true;
}

void BookViewer::AddWaiting(const Waiting& waiting) noexcept {
  if (panelDown_) {
    // Whatever the press was for, the person reading cannot see it done: it
    // starts the panel again (StartPanelAgain()). So does a touch on the top
    // edge of a page whose finger lifts or swipes after the panel failed.
    restartAsked_ = true;
    restartPress_ = waiting.press;
    return;
  }
  // The viewer imports nothing ahead until no press has come for a while.
  restSinceUs_ = clock_.NowUs();
  if (waitingCount_ == kMostWaiting) {
    LogLine line;
    line.Text("book: the viewer drops a press: ").Number(kMostWaiting).Text(" presses already wait");
    stream_.SendText(line.View());
    return;
  }
  // The viewer decides what the press is for when it handles it: whether
  // the menu is open then, not now.
  waiting_[(waitingAt_ + waitingCount_) % kMostWaiting] = waiting;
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

std::string_view BookViewer::IdOf(Asked asked) const noexcept {
  return asked == Asked::kEntry ? std::string_view(entryId_) : std::string_view();
}

BookViewer::Waiting BookViewer::PopWaiting() noexcept {
  const Waiting oldest = waiting_[waitingAt_];
  waitingAt_ = (waitingAt_ + 1) % kMostWaiting;
  --waitingCount_;
  return oldest;
}

void BookViewer::TakeWaiting() noexcept {
  // The menu handles its own presses (TakeMenuPresses()).
  while (asked_ == Asked::kNothing && waitingCount_ > 0 && !menu_.IsOpen()) {
    const Waiting oldest = PopWaiting();
    Action action = oldest.action;
    if (oldest.touch) {
      if (!oldest.swipe) {
        action = PageTouchAction(oldest.across, oldest.down);
      }
      LogTouch(stream_, oldest, "on the page", ActionName(action));
    }
    asked_ = AskedOf(action);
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
  // Its press requested the page it leads to, if any.
  press_ = pressAsked_;
  pressAsked_ = {};
  // What the viewer drew ahead is the page after the one shown. The viewer
  // uses it if that is what the press requested, and discards it otherwise.
  const DrawnAhead drawn = drawnAhead_;
  listStale_ = listStale_ || drawn != DrawnAhead::kNone;
  drawnAhead_ = DrawnAhead::kNone;
  // Whether a page is pending, from which TakeOver() handles the press.
  const bool onWay = phase_ != Phase::kIdle;
  // The viewer abandons a page whose pictures it is making, or whose rows the
  // panel is writing, for a book.
  const bool writing = panel_.Writing() || phase_ == Phase::kPicturing;
  Goal goal;
  bool go = false;
  bool asShown = false;
  switch (asked) {
    case Asked::kNothing:
      break;
    case Asked::kNextPage:
      if (hasPage_) {
        // After a chapter's last line there is no page, which the finder finds,
        // and it moves on to the next chapter. After a note, which is the
        // chapter's last page, the goal is the next chapter at once.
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
    case Asked::kEntry:
      if (hasPage_) {
        // The page about the id, which the finder finds in the chapter.
        goal = Goal{.chapter = entryChapter_,
                    .entry = entryId_.empty() ? Entry::kStart : Entry::kAbout,
                    .place = {},
                    .direction = 1};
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
        // The page last shown is where this book was left, if the shelf has not
        // saved it yet.
        SaveWhereLeft();
        flight_ = asked;
        OpenBook(bookAsked_ % shelf_.Names().size());
        return true;
      }
      break;
    case Asked::kAgain:
    case Asked::kReturn:
      if (!hasPage_) {
        // With no books, the shelf lists the folder again. Otherwise the book
        // had nothing to show, and the viewer opens it again. Either way, the
        // viewer first looks for the card again, since someone may have put
        // one in, or taken the card out to copy books to it and put it back.
        LookForCard();
        core::StorageStatus listed = core::StorageStatus::kOk;
        if (shelf_.Names().empty()) {
          listed = shelf_.List();
        }
        if (shelf_.Names().empty()) {
          ShowNoBooks(listed);
          return true;
        }
        std::size_t book = shelf_.Names().size() > shelf_.Book() ? shelf_.Book() : 0;
        if (!settingsKnown_) {
          // The viewer could not read its settings as it started, as when
          // the card was out: it reads them now, and opens the book they
          // name in their size, typeface and alignment.
          const std::optional<ReaderSettings> kept = ReadSettings();
          if (kept) {
            // The panel is at rest, and every face held is of the size and
            // typeface the viewer started in.
            fonts_.ReleaseFaces();
            // The image had a face when the viewer started, so it has one
            // in the typeface kept or in the other.
            (void)ChooseKept(kept);
            finder_.Forget();
            book = KeptBook(kept);
          }
        }
        flight_ = Asked::kBook;
        OpenBook(book);
        return true;
      }
      // The page that begins where the page shown began, or, where how pages
      // are laid out has changed, the page about that place.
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
  // A press that the viewer handles while no page is pending begins a new route
  // from the page shown. A press that the viewer handles from the pending page
  // skips that page.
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
  // The viewer abandons a page that the drawer is drawing, whose pictures the
  // viewer is making, or whose rows the panel is writing, for the requested
  // page.
  const bool writing = panel_.Writing() || phase_ == Phase::kPicturing;
  const bool drawing = phase_ == Phase::kDrawing;
  if (writing) {
    panel_.GiveUp();
  }
  if (writing || drawing) {
    needsShow_ = true;
  }
  BeginTimes();
  asShown_ = asShown;
  flight_ = asked;
  numbering_ = false;
  // The finder may have laid out the page after or the page before ahead; the
  // viewer draws only the page after ahead.
  if ((asked == Asked::kNextPage || asked == Asked::kPreviousPage) && finder_.CanTakeAhead(goal)) {
    const PageFinder::Found found = finder_.TakeAhead(goal);
    if (asked == Asked::kNextPage && found == PageFinder::Found::kPage && drawn != DrawnAhead::kNone) {
      TakeDrawnAhead(drawn);
      return;
    }
    Looked(found);
    return;
  }
  Go(goal, IdOf(asked));
}

void BookViewer::BeginTimes() noexcept {
  times_ = {};
  finder_.ForgetCameAhead();
}

bool BookViewer::PreviousGoal(Goal& goal) const noexcept {
  // The page shown before it, as it was shown, where there was one.
  if (ShownBefore(goal)) {
    return true;
  }
  // Otherwise, before a chapter's first line there is the chapter before.
  // Before the first chapter there is none, which the finder finds. A refused
  // chapter has its note at its start, and the note after a chapter that was
  // cut short is at its end, above which is its last page.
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
  // The viewer requested a book's first page from no page of the book, even
  // where the book is the one that was on the panel before the menu. That
  // holds until the viewer has shown a page of the book, whatever the presses
  // since have requested from the pending page.
  return hasShown_ && shownBook_ == shelf_.Book() && flight_ != Asked::kBook && !bookPending_;
}

bool BookViewer::TakeOver() noexcept {
  // The viewer opens the menu from the page once the page is on the panel.
  if (asked_ == Asked::kMenu) {
    return false;
  }
  // Drawn, and the viewer is making its pictures or the panel is writing its
  // rows.
  const bool drawn = phase_ == Phase::kPicturing || phase_ == Phase::kShowing;
  if (!FromShown()) {
    // There is no page of the book to return to: the viewer does what the press
    // requested from the pending page once that page is drawn.
    return drawn && TakeAsked();
  }
  if (OtherWay(asked_, flight_)) {
    asked_ = Asked::kNothing;
    // Where the viewer skipped pages on the way, the press returns the viewer
    // to the last of them, and the viewer times that page from this press.
    press_ = pressAsked_;
    pressAsked_ = {};
    if (legs_ > 1) {
      stream_.SendText(
          "book: a press the other way abandons the pending page, and the viewer returns to the last page skipped");
      BackAlongRoute();
      return true;
    }
    BackToShown();
    // The page that stays is the one whose line the viewer logged last.
    stream_.SendText("book: a press the other way abandons the pending page");
    // If the panel shows an import's note or the menu in place of that page, as
    // after the viewer imported a chapter for the pending page, the viewer
    // shows the page again.
    if ((importNoteOnPanel_ || menuOnPanel_) && !sleepAsked_) {
      ShowShownAgain();
    }
    return true;
  }
  // The viewer handles any other press from the pending page, so that every
  // press counts. Where that page ends is known once the pager has laid it out:
  // the press waits until then, and skips the page at the turn that would have
  // begun drawing it. A press waits for the page to be shown while the route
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
  // None of it is on the panel. The list may hold some of it, and the pictures
  // of the page shown are no longer there to draw.
  panel_.GiveUp();
  memory_.Pictures().Clear();
  listStale_ = true;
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
  // A note is not a page of its chapter.
  if (!hasPage_ || note_ != Note::kNone) {
    return;
  }
  for (std::size_t i = 0; i < historyCount_; ++i) {
    const PageShown& shown = history_[i];
    if (shown.chapter == chapter_ && shown.first == page_.first && shown.next == page_.next) {
      return;
    }
  }
  // The finder knows the chapter's end while the chapter is open, which it is
  // while its page is shown. Without PSRAM, the finder closes the chapter while
  // the viewer imports ahead, and the viewer keeps that end.
  const bool endsChapter =
      finder_.HasOpen(chapter_)
          ? page_.next == finder_.End() && finder_.OpenRecord().state == epub::ChapterState::kWhole
          : aheadRun_ && chapter_ == aheadChooser_.From() && aheadWhole_ && page_.next == aheadEnd_;
  history_[historyAt_] = PageShown{.chapter = chapter_,
                                   .first = page_.first,
                                   .next = page_.next,
                                   .filledDown = page_.filledDown,
                                   .endsChapter = endsChapter};
  historyAt_ = (historyAt_ + 1) % kPagesRemembered;
  historyCount_ = std::min(historyCount_ + 1, kPagesRemembered);
}

void BookViewer::ForgetShown() noexcept {
  historyCount_ = 0;
  historyAt_ = 0;
}

bool BookViewer::ShownBefore(Goal& goal) const noexcept {
  // From a chapter's start, only the chapter just before, and only where its
  // last page was shown and none of it was cut short. Paging reaches a note
  // after it, and chapters with nothing to show in between, as usual.
  const bool atStart = page_.first == ChapterPlace{};
  for (std::size_t back = 1; back <= historyCount_; ++back) {
    const PageShown& shown = history_[(historyAt_ + kPagesRemembered - back) % kPagesRemembered];
    const bool before = atStart ? shown.endsChapter && shown.chapter + 1 == chapter_
                                : shown.chapter == chapter_ && shown.next == page_.first;
    if (before) {
      // Laid out again the way it was laid out, which produces the same lines.
      goal = shown.filledDown
                 ? Goal{.chapter = shown.chapter, .entry = Entry::kDown, .place = shown.first, .direction = -1}
                 : Goal{.chapter = shown.chapter, .entry = Entry::kUp, .place = shown.next, .direction = -1};
      return true;
    }
  }
  return false;
}

void BookViewer::ShowShownAgain() noexcept {
  // The panel shows the note that a chapter is being prepared, or the menu, so
  // the viewer draws and shows the current page again.
  BeginTimes();
  asShown_ = false;
  if (shownNote_ != Note::kNone) {
    DrawAndShowNote();
    return;
  }
  Go(ShownAgain());
}

BookViewer::Goal BookViewer::ShownAgain() const noexcept {
  return {
      .chapter = chapter_, .entry = menuChanged_ ? Entry::kAbout : Entry::kDown, .place = page_.first, .direction = 0};
}

// ---- What the viewer does ahead of a press ----

BookViewer::AheadWork BookViewer::NextAheadWork(Goal& before) const noexcept {
  if (AheadWanted()) {
    return AheadWork::kLayOutAfter;
  }
  if (DrawAheadWanted()) {
    return AheadWork::kDrawAfter;
  }
  if (CountWanted()) {
    return AheadWork::kCount;
  }
  if (BeforeWanted(before)) {
    return AheadWork::kLayOutBefore;
  }
  return AheadWork::kNone;
}

// ---- Laying out the page after the one shown ahead ----

bool BookViewer::AheadWanted() const noexcept {
  // After a note comes another chapter, which the finder does not open ahead.
  if (!finder_.CanSetAhead(chapter_) || !hasPage_ || note_ != Note::kNone || needsShow_ || sleepAsked_ ||
      (asked_ != Asked::kNothing && asked_ != Asked::kNextPage)) {
    return false;
  }
  switch (phase_) {
    case Phase::kIdle:
      return true;
    case Phase::kShowing:
      // The finder releases faces only once the panel has released the page
      // shown, which the panel may draw from them until then.
      return finder_.SettingAhead() || fonts_.Held() <= kKeptFaces;
    case Phase::kOpeningBook:
    case Phase::kSeeking:
    case Phase::kPaging:
    case Phase::kDrawing:
    case Phase::kPicturing:
    case Phase::kMenu:
    case Phase::kImporting:
    case Phase::kSleepScreen:
      break;
  }
  return false;
}

// ---- Drawing the page after the one shown ahead ----

bool BookViewer::DrawAheadWanted() const noexcept {
  // After a note comes another chapter, which the finder does not lay out
  // ahead.
  return drawAhead_ && drawnAhead_ != DrawnAhead::kDone && phase_ == Phase::kIdle && asked_ == Asked::kNothing &&
         hasPage_ && note_ == Note::kNone && !needsShow_ && !sleepAsked_ && finder_.AheadSet(chapter_, page_.next);
}

// ---- Laying out the page before the one shown ahead ----

bool BookViewer::BeforeWanted(Goal& goal) const noexcept {
  // Only where the viewer draws the page after ahead: NextAheadWork() asks
  // for the page before once the page after is laid out, drawn and written.
  // The finder releases no face that the page after was drawn in: where more
  // faces are held than it keeps, the finder lays out the page before at the
  // press.
  if (!drawAhead_ || phase_ != Phase::kIdle || asked_ != Asked::kNothing || waitingCount_ > 0 || !hasPage_ ||
      note_ != Note::kNone || needsShow_ || sleepAsked_ || fonts_.Held() > kKeptFaces) {
    return false;
  }
  // The finder lays it out only in the open chapter: not the last page of the
  // chapter before.
  static_cast<void>(PreviousGoal(goal));
  return finder_.CanSetBefore(goal);
}

// ---- Counting the chapter's pages ----

bool BookViewer::CountWanted() const noexcept {
  // Only for the line below a page, and where the viewer draws the page after
  // ahead: NextAheadWork() asks for the count once that page is laid out,
  // drawn and written, as for the page before.
  if (lineRoom_ == 0 || !drawAhead_ || phase_ != Phase::kIdle || asked_ != Asked::kNothing || waitingCount_ > 0 ||
      !hasPage_ || note_ != Note::kNone || needsShow_ || sleepAsked_) {
    return false;
  }
  if (count_.Chapter() == chapter_ && count_.Over()) {
    return false;
  }
  return finder_.CanCount(chapter_);
}

void BookViewer::CountStep(std::uint64_t until) noexcept {
  const std::uint64_t began = clock_.NowUs();
  if (count_.Chapter() != chapter_) {
    count_.Begin(chapter_);
    countUs_ = 0;
  }
  // The count releases no face, so it holds every face that the chapter uses,
  // where a page that Down shows begins with at most kKeptFaces held. Where the
  // image cannot hold one more, the setting lays a run out in another face, and
  // the lines may break where they do not on the page shown. The viewer then
  // gives the count up, rather than number the pages wrongly.
  const std::uint32_t notHeld = setting_.RunsNotHeld();
  const PageFinder::Counted counted = finder_.CountStep(count_.Next(), until);
  countUs_ += clock_.NowUs() - began;
  const bool unheld = setting_.RunsNotHeld() != notHeld;
  if (unheld) {
    count_.Fail();
  } else {
    switch (counted) {
      case PageFinder::Counted::kMore:
        return;
      case PageFinder::Counted::kPage:
        count_.Add(finder_.CountedPage(), finder_.End());
        break;
      case PageFinder::Counted::kFailed:
        count_.Fail();
        break;
    }
  }
  if (!count_.Over()) {
    return;
  }
  LogLine line;
  line.Text("book: chapter ").Number(chapter_ + 1);
  if (count_.Done()) {
    line.Text(": ").Count(count_.Pages(), " page", " pages").Text(", counted in ").Number(countUs_ / 1000).Text(" ms");
  } else if (count_.TooLong()) {
    line.Text(": its pages are not counted, since it has more than ").Number(PageCount::kMostPages).Text(" pages");
  } else if (unheld) {
    line.Text(": its pages are not counted, since the fonts image could not hold all of its faces at once");
  } else {
    line.Text(": its pages are not counted, since the viewer could not lay out page ").Number(count_.Pages() + 1);
  }
  stream_.SendText(line.View());
  // The viewer drew the page after ahead without its number, so it draws that
  // page again. Until then, the list holds that page and not the page shown.
  if (count_.Done() && drawnAhead_ != DrawnAhead::kNone) {
    listStale_ = true;
    drawnAhead_ = DrawnAhead::kNone;
  }
  if (count_.Done() && !shownNumbered_) {
    NumberShown();
  }
}

void BookViewer::NumberShown() noexcept {
  // The count runs only while the page shown is the current page.
  if (!hasShown_ || shownBook_ != shelf_.Book() || shownChapter_ != chapter_ || shownNote_ != Note::kNone ||
      shownPage_.first != page_.first || shownPage_.next != page_.next) {
    return;
  }
  LogLine line;
  line.Text("book: chapter ").Number(chapter_ + 1).Text(": the page shown again, with its number");
  stream_.SendText(line.View());
  // Laid out again the way it was laid out, which produces the same lines, as
  // for the page before (ShownBefore()). The panel shows it as a page turned.
  BeginTimes();
  asShown_ = false;
  Go(page_.filledDown ? Goal{.chapter = chapter_, .entry = Entry::kDown, .place = page_.first, .direction = 0}
                      : Goal{.chapter = chapter_, .entry = Entry::kUp, .place = page_.next, .direction = 0});
  numbering_ = true;
}

void BookViewer::NotNumbered(std::string_view why) noexcept {
  numbering_ = false;
  BackToShown();
  LogLine line;
  line.Text("book: ").Text(why).Text(": the page shown stays, without its number");
  stream_.SendText(line.View());
}

bool BookViewer::DrawAheadReady() const noexcept {
  if (!DrawAheadWanted()) {
    return false;
  }
  switch (drawnAhead_) {
    case DrawnAhead::kDrawn:
      return !display_.Busy();
    case DrawnAhead::kWriting:
      // Its last turn, once the panel has finished, marks it done.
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
      // Into the list that the page shown no longer needs, as a requested page
      // is drawn.
      listStale_ = false;
      finder_.CopyAhead();
      ahead_ = {};
      drawer_.Begin(finder_.Reader(), chapter_, finder_.Lines(),
                    {.panel = panel_, .own = memory_.Letters(), .pictures = memory_.Pictures()}, margin_,
                    static_cast<std::uint16_t>(margin_ + lineRoom_), choices_.pageHeight);
      BeginTitles(page_.next);
      drawnAhead_ = DrawnAhead::kDrawing;
      [[fallthrough]];
    case DrawnAhead::kDrawing: {
      bool done = false;
      do {
        done = DrawStep(page_.next);
      } while (!done && clock_.NowUs() < until);
      ahead_.drawnUs += clock_.NowUs() - began;
      if (done) {
        if (memory_.Pictures().Count() != 0) {
          memory_.Pictures().BeginMaking();
          ahead_.made = true;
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
        more = memory_.Pictures().Step();
      } while (more && clock_.NowUs() < until);
      ahead_.madeUs += clock_.NowUs() - began;
      if (!more) {
        // The viewer logs the pictures once it uses the page: until then, it
        // may discard the page.
        drawnAhead_ = DrawnAhead::kDrawn;
      }
      return;
    }
    case DrawnAhead::kDrawn:
      if (display_.Busy()) {
        return;
      }
      // Not for a page that the cadence shows with a half refresh, which writes
      // both planes whatever they held before.
      ahead_.written = panel_.Prepare();
      drawnAhead_ = ahead_.written ? DrawnAhead::kWriting : DrawnAhead::kDone;
      return;
    case DrawnAhead::kWriting:
      switch (panel_.Tick(until, false)) {
        case GlyphPanel::Turn::kFailed:
          PanelFailed();
          return;
        case GlyphPanel::Turn::kIdle:
        case GlyphPanel::Turn::kShown:
          drawnAhead_ = DrawnAhead::kDone;
          break;
        case GlyphPanel::Turn::kWorking:
        case GlyphPanel::Turn::kWaiting:
          break;
      }
      ahead_.writtenUs += clock_.NowUs() - began;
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
  times_.ahead = ahead_;
  switch (drawn) {
    case DrawnAhead::kDrawing:
      // As the viewer draws a page after the press: the rest of it now.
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
  // Drawn, with its pictures made: the viewer shows it, and the panel continues
  // from whatever of it was written ahead.
  if (memory_.Pictures().Count() != 0) {
    SayPictures();
  }
  ShowDrawn();
}

bool BookViewer::WorkWaiting() const noexcept {
  if (state_ != State::kReady) {
    return false;
  }
  if (panelDown_ && phase_ == Phase::kIdle) {
    return restartAsked_ || sleepAsked_;
  }
  switch (phase_) {
    case Phase::kIdle: {
      // Drawing the page after ahead leaves a turn nothing to do while it waits
      // for the panel.
      Goal before;
      const AheadWork ahead = NextAheadWork(before);
      const bool aheadNow = ahead == AheadWork::kDrawAfter ? DrawAheadReady() : ahead != AheadWork::kNone;
      return asked_ != Asked::kNothing || waitingCount_ > 0 || aheadNow || ImportAheadHolds() ||
             ImportAheadWanted(clock_.NowUs(), display_.Busy()) || (tourAsk_ != Asked::kNothing && !display_.Busy());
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
      // The presses that wait go to the menu once the panel has finished showing
      // it (Tick()). Until then they leave the turns nothing to do, and the end
      // of the refresh ends the loop's pause (hw::WaitForTurn()).
      return panel_.WorkWaiting() || contents_.Reading() || (menuShown_ && (waitingCount_ > 0 || menu_.RedrawDue()));
    case Phase::kSleepScreen:
      // Finding and making the cover, and the panel's strips of the screen.
      // While the panel refreshes, the end of the refresh ends the loop's
      // pause.
      return sleepStage_ == SleepStage::kDrawingCover || sleepStage_ == SleepStage::kSleeping || panel_.WorkWaiting();
  }
  return false;
}

bool BookViewer::Idle() const noexcept {
  if (state_ == State::kFailed || state_ == State::kAsleep) {
    return true;  // Nothing will ever be done.
  }
  if (state_ != State::kReady || panelDown_ || sleepAsked_ || needsShow_ || display_.Busy() || !panel_.Idle() ||
      WorkWaiting()) {
    return false;
  }
  // A page or a note, or the menu once it is shown.
  const bool waits = phase_ == Phase::kIdle || (phase_ == Phase::kMenu && menuShown_);
  if (!waits) {
    return false;
  }
  // Work that the viewer does ahead of a press, and the saves that it makes
  // half a second after a page is shown, keep the device awake until done.
  Goal before;
  return NextAheadWork(before) == AheadWork::kNone && tourAsk_ == Asked::kNothing && !shelf_.PlaceKept() &&
         !settingsDue_;
}

void BookViewer::Tick() noexcept {
  if (state_ != State::kReady) {
    return;
  }
  const std::uint64_t now = clock_.NowUs();
  const std::uint64_t until = now + kSliceUs;
  // Nothing reads the bundle while the import ahead commits a chapter to it,
  // or while the shelf opens it again after a commit that failed: a press waits
  // for either, which takes a few steps.
  if (ImportAheadHolds()) {
    TakeWaiting();
    ImportAheadStep(clock_.NowUs() + kAheadSliceUs);
    return;
  }
  // With the panel down, the viewer waits for a press; an import continues.
  if (panelDown_ && phase_ == Phase::kIdle) {
    StartPanelAgain();
    return;
  }
  TakeWaiting();
  // The viewer cancels a chapter's import for sleep, and for a press the other
  // way from a page shown, as it abandons a pending page; any other request
  // waits for the page.
  if (phase_ == Phase::kImporting && !importGivenUp_) {
    if (sleepAsked_) {
      stream_.SendText(making_ ? "book: sleep cancels the bundle being made"
                               : "book: sleep cancels the chapter's import");
      legs_ = 0;
      GiveUpImport();
      return;
    }
    if (asked_ != Asked::kNothing && FromShown() && OtherWay(asked_, flight_)) {
      asked_ = Asked::kNothing;
      // Where the viewer skipped a page on the way to the chapter, it shows
      // that page once the import is canceled (AfterImport()), timed from this
      // press.
      press_ = pressAsked_;
      pressAsked_ = {};
      stream_.SendText("book: a press the other way cancels the chapter's import");
      GiveUpImport();
      return;
    }
  }
  // The viewer handles a press made while a page is pending at once, where it
  // can.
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
        PanelFailed();
        return;
      }
      if (!busy && sleepAsked_) {
        BeginSleep();
        return;
      }
      // A page that the panel is writing ahead does not keep a request waiting:
      // the panel continues with it if it is the requested page, and stops once
      // the viewer draws another. A press during the import ahead pauses it,
      // continues it, or abandons it first.
      if ((!busy || panel_.WritingAhead()) && (TakeAskedAhead() || TakeAsked())) {
        return;
      }
      if (!busy && (shelf_.PlaceKept() || settingsDue_) && now >= saveAtUs_) {
        SaveWhereLeft();
      }
      Goal before;
      switch (NextAheadWork(before)) {
        case AheadWork::kLayOutAfter:
          finder_.AheadStep(chapter_, page_.next, clock_.NowUs() + kAheadSliceUs);
          return;
        case AheadWork::kDrawAfter:
          DrawAheadStep(clock_.NowUs() + kAheadSliceUs);
          return;
        case AheadWork::kCount:
          CountStep(clock_.NowUs() + kAheadSliceUs);
          return;
        case AheadWork::kLayOutBefore:
          finder_.BeforeStep(before, clock_.NowUs() + kAheadSliceUs);
          return;
        case AheadWork::kNone:
          break;
      }
      if (ImportAheadWanted(clock_.NowUs(), busy)) {
        ImportAheadStep(clock_.NowUs() + kAheadSliceUs);
      } else if (tourAsk_ != Asked::kNothing && !busy) {
        // The viewer times the requested page from now, as it times a page that
        // a button requests from the press.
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
      times_.openUs += clock_.NowUs() - now;
      if (!more) {
        BookOpened();
      }
      return;
    }

    case Phase::kSeeking:
      do {
        Looked(finder_.SeekStep());
      } while (phase_ == Phase::kSeeking && clock_.NowUs() < until);
      times_.openUs += clock_.NowUs() - now;
      return;

    case Phase::kPaging: {
      bool more = true;
      do {
        more = finder_.PageStep();
      } while (more && clock_.NowUs() < until);
      times_.pagedUs += clock_.NowUs() - now;
      if (!more) {
        Looked(finder_.PagingDone());
      }
      return;
    }

    case Phase::kDrawing: {
      bool done = false;
      do {
        done = DrawStep(page_.first);
      } while (!done && clock_.NowUs() < until);
      const std::uint64_t after = clock_.NowUs();
      times_.drawnUs += after - now;
      if (done) {
        Drawn();
      }
      return;
    }

    case Phase::kPicturing: {
      bool more = true;
      do {
        more = memory_.Pictures().Step();
      } while (more && clock_.NowUs() < until);
      const std::uint64_t after = clock_.NowUs();
      times_.picturedUs += after - now;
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
          PanelFailed();
          return;
        case GlyphPanel::Turn::kWaiting:
          // The panel is busy and has nothing to write now: meanwhile, the
          // finder lays out the page after ahead.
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
        switch (panel_.Tick(until, waitingCount_ > 0 || sleepAsked_ || menu_.Dirty())) {
          case GlyphPanel::Turn::kShown:
            menuShown_ = true;
            menu_.PanelShowed();
            return;
          case GlyphPanel::Turn::kFailed:
            PanelFailed();
            return;
          case GlyphPanel::Turn::kWaiting:
            // The panel is busy and has nothing to write now.
            ContentsStep(until);
            return;
          case GlyphPanel::Turn::kIdle:
          case GlyphPanel::Turn::kWorking:
            return;
        }
        return;
      }
      // The viewer carries out an action, or puts the device to sleep, once the
      // panel is at rest.
      const bool busy = panel_.Busy(now);
      if (busy && panel_.Failed()) {
        PanelFailed();
        return;
      }
      if (busy) {
        return;
      }
      if (sleepAsked_) {
        BeginSleep();
        return;
      }
      if (contents_.Reading()) {
        // A press may open Contents, so every press waits for its entries.
        ContentsStep(until);
      } else if (waitingCount_ > 0) {
        TakeMenuPresses();
      } else if (menu_.RedrawDue()) {
        ShowMenu();
      }
      return;
    }

    case Phase::kSleepScreen:
      SleepStep(until);
      return;

    case Phase::kImporting:
      // The viewer passes the note that it is importing the chapter to the
      // panel between the import's steps.
      if (importNoteOn_) {
        switch (panel_.Tick(until, true)) {
          case GlyphPanel::Turn::kShown:
            importNoteOn_ = false;
            break;
          case GlyphPanel::Turn::kFailed:
            PanelFailed();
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
      if (memory_.Out()) {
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

// ---- The screen that the device shows while it sleeps ----

void BookViewer::BeginSleep() noexcept {
  // Sleep abandons an import ahead, and the viewer begins it again after
  // waking. Without PSRAM, the viewer takes back the memory it freed for it,
  // which the screen for sleep may need.
  if (aheadImport_ == AheadImport::kImporting) {
    stream_.SendText("book: sleep abandons the import ahead");
  }
  DropImportAhead();
  // Where the book was left, and what the reader last chose on the menu's Text
  // page, before the device sleeps.
  menu_.Apply();
  SaveWhereLeft();
  menu_.Close();
  // The device sleeps on the page shown. A press that still waits does nothing,
  // or it would take the place of that page while the viewer draws the page
  // again for the band.
  waitingCount_ = 0;
  asked_ = Asked::kNothing;
  pressAsked_ = {};
  switch (sleepScreen_) {
    case SleepScreen::kBand:
      if (bandRedrawing_) {
        // The viewer began drawing the page shown again for the band, and
        // that ended without reaching ShowDrawn(). It does not try again, so
        // that the device does sleep.
        bandRedrawing_ = false;
        stream_.SendText(kBandNotRedrawn);
        break;
      }
      if (!hasPage_ || note_ != Note::kNone) {
        // The band goes over a page of the book, and not over a note.
        stream_.SendText(
            "book: asleep: no page of the book is shown to put the band over, so the screen shows a plain page");
        break;
      }
      // The list holds the page shown, unless the panel shows the menu or an
      // import's note in its place, the viewer drew the page after it ahead
      // into the list, or the viewer abandoned another page (BackToShown()).
      // Where the image holds so many faces that the band's own may not fit
      // beside them, the viewer draws the page again too: drawing it releases
      // the faces, which the page that the list holds still needs.
      if (hasShown_ && !menuOnPanel_ && !importNoteOnPanel_ && drawnAhead_ == DrawnAhead::kNone && !listStale_ &&
          fonts_.Held() <= kKeptFaces) {
        ShowBand();
        return;
      }
      // The page shown, drawn again; ShowDrawn() then draws the band over it.
      bandRedrawing_ = true;
      BeginTimes();
      Go(ShownAgain());
      return;
    case SleepScreen::kCover:
      if (sleepDrawer_.BeginCover(shelf_.Bundle())) {
        finder_.MakeRoomForScreen();
        phase_ = Phase::kSleepScreen;
        sleepStage_ = SleepStage::kDrawingCover;
        return;
      }
      break;
    case SleepScreen::kPlain:
      break;
  }
  ShowPlainSleep();
}

void BookViewer::SleepStep(std::uint64_t until) noexcept {
  switch (sleepStage_) {
    case SleepStage::kDrawingCover:
      switch (sleepDrawer_.Step(SleepPage(), until)) {
        case SleepDrawer::Drawn::kWorking:
          return;
        case SleepDrawer::Drawn::kMade:
          SayPictures();
          ShowSleepScreen(sleepDrawer_.PlaceCover(SleepPage()) ? SleepScreen::kCover : SleepScreen::kPlain);
          return;
        case SleepDrawer::Drawn::kPlain:
          ShowSleepScreen(SleepScreen::kPlain);
          return;
      }
      return;
    case SleepStage::kShowing:
      // With its grays: the screen stays on the panel while the device
      // sleeps, and nothing else is wanted.
      switch (panel_.Tick(until, false)) {
        case GlyphPanel::Turn::kShown:
          sleepStage_ = SleepStage::kSleeping;
          GoToSleep();
          return;
        case GlyphPanel::Turn::kFailed:
          PanelFailed();
          return;
        case GlyphPanel::Turn::kIdle:
        case GlyphPanel::Turn::kWorking:
        case GlyphPanel::Turn::kWaiting:
          return;
      }
      return;
    case SleepStage::kSleeping:
      GoToSleep();
      return;
  }
}

SleepDrawer::Page BookViewer::SleepPage() noexcept {
  return {.bundle = shelf_.Bundle(),
          .chapter = hasPage_ ? std::optional(chapter_) : std::nullopt,
          .pictures = memory_.Pictures(),
          .margin = margin_};
}

void BookViewer::ShowPlainSleep() noexcept {
  finder_.MakeRoomForScreen();
  sleepDrawer_.DrawPlain(SleepPage());
  ShowSleepScreen(SleepScreen::kPlain);
}

void BookViewer::ShowBand() noexcept {
  sleepDrawer_.DrawBand(margin_);
  ShowSleepScreen(SleepScreen::kBand);
}

void BookViewer::ShowSleepScreen(SleepScreen screen) noexcept {
  LogLine line;
  line.Text("book: asleep, the screen shows ").Text(SleepScreenName(screen));
  stream_.SendText(line.View());
  // The band goes over the page that the panel shows.
  panel_.Show(screen == SleepScreen::kBand ? GlyphPanel::Change::kTurn : GlyphPanel::Change::kAnew);
  phase_ = Phase::kSleepScreen;
  sleepStage_ = SleepStage::kShowing;
}

void BookViewer::GoToSleep() noexcept {
  // The panel switches the voltages off first, if they are on.
  if (display_.Sleep()) {
    state_ = State::kAsleep;
  } else if (display_.Failed()) {
    PanelFailed();
  }
}

// ---- Finding a page ----

void BookViewer::Go(const Goal& goal, std::string_view id) noexcept {
  // The search replaces whatever the work ahead had the finder do, and the
  // viewer reads the records for the chapter to import ahead again at the next
  // rest. Between two chapters imported ahead, it keeps the importer.
  if ((aheadImport_ == AheadImport::kChecking && !aheadRun_) || aheadImport_ == AheadImport::kReseating) {
    aheadImport_ = AheadImport::kNone;
  }
  finder_.Go(goal, id);
  numbering_ = false;
  fromWhereLeft_ = false;
  cardRetried_ = false;
  phase_ = Phase::kSeeking;
}

void BookViewer::Looked(PageFinder::Found found) noexcept {
  if (found != PageFinder::Found::kSeeking && found != PageFinder::Found::kPaging &&
      found != PageFinder::Found::kCardFailed) {
    // The search ended, so the next search begins with its first attempt.
    cardRetried_ = false;
  }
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
      // The finder cannot lay out again the page that was shown.
      if (numbering_) {
        NotNumbered("the finder could not lay out the page again");
        return;
      }
      NotOpenedNote(NotOpened::kPageNotSet, "the finder could not lay out the page again");
      return;
    case PageFinder::Found::kCardFailed:
      CardFailed();
      return;
  }
}

void BookViewer::CardFailed() noexcept {
  if (!cardRetried_) {
    // A card can fail one read and succeed at the next, so the viewer
    // searches for the same page once more.
    cardRetried_ = true;
    stream_.SendText("book: the viewer could not read the card: it searches for the page once more");
    finder_.Again();
    phase_ = Phase::kSeeking;
    return;
  }
  cardRetried_ = false;
  if (numbering_) {
    // The panel still shows the page, which the viewer keeps.
    NotNumbered("the viewer could not read the card");
    return;
  }
  if (!FromShown()) {
    // The panel shows no page of the book that the viewer could keep.
    NotOpenedNote(NotOpened::kUnreadable, "the viewer could not read the card");
    return;
  }
  if (finder_.Wanted().direction == 0 || importNoteOnPanel_ || menuOnPanel_) {
    // The panel shows the menu or a note in place of the page that was shown.
    // Drawing that page needs the card.
    NotOpenedNote(NotOpened::kPageNotRead, "the viewer could not read the card");
    return;
  }
  // The page on the panel stays, and so does the place where the book was
  // left. The viewer shows no page of another chapter in its place: the next
  // press searches again.
  BackToShown();
  stream_.SendText("book: the viewer could not read the card: it keeps the page shown");
  if (tour_ && !tourDone_) {
    TourOn();
  }
}

void BookViewer::Stay() noexcept {
  if (!hasPage_ && fromWhereLeft_) {
    // The search began where the book was left, and goes forward only. The
    // chapter it was left in and every chapter after it may have nothing to
    // show now, in a book that has been made again, while the chapters
    // before them do. So the viewer opens the book at its start.
    stream_.SendText("book: nothing to show from where it was left: the viewer opens it at its start");
    Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
    return;
  }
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
  if (needsShow_ || importNoteOnPanel_ || menuOnPanel_) {
    // The viewer abandoned the page, or skipped it, for what was requested, or
    // the panel shows an import's note or the menu in its place. The viewer
    // lays the page out again as it was laid out, where the route has it. It
    // calls Go() and not BeginPage(), which calls this function through
    // Looked().
    if (legs_ > 1) {
      --legs_;
      const Leg& leg = route_[legs_ - 1];
      flight_ = leg.asked;
      asShown_ = leg.asShown;
      Go(leg.goal, IdOf(leg.asked));
      return;
    }
    // Otherwise it lays out the page again, as a page that no press requested.
    BeginTimes();
    legs_ = 0;
    flight_ = Asked::kNothing;
    asShown_ = false;
    Go(ShownAgain());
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
  // There is no page of the book: the buttons that move through a book do
  // nothing, and closing the menu on the note tries again.
  note_ = Note::kBookNotOpened;
  noteReason_ = 0;
  page_ = layout::ChapterPage{};
  hasPage_ = false;
  needsShow_ = false;
  finder_.ForgetPage();
  NotOpenedWords(plain, shelf_.Name(), noteTitle_, noteText_);
  DrawAndShowNote();
}

void BookViewer::ShowNoBooks(core::StorageStatus listed) noexcept {
  LogLine line;
  const bool noCard = listed == core::StorageStatus::kAbsent;
  if (noCard) {
    line.Text("book: there is no memory card");
  } else {
    line.Text("book: ").Text(kFolder).Text(" holds no book");
    if (listed != core::StorageStatus::kOk) {
      line.Text(" (").Text(core::StorageStatusName(listed)).Text(")");
    }
  }
  stream_.SendText(line.View());
  note_ = noCard ? Note::kNoCard : Note::kNoBooks;
  noteReason_ = 0;
  page_ = layout::ChapterPage{};
  hasPage_ = false;
  needsShow_ = false;
  noteTitle_ = noCard ? "No memory card" : "No books";
  noteText_ = noCard ? "Put in a memory card with EPUB files in its " : "Copy EPUB files to the ";
  noteText_ += kFolder.substr(1);
  noteText_ += noCard ? " folder" : " folder on the memory card";
  noteText_ += ", then open and close the menu.";
  DrawAndShowNote();
}

void BookViewer::LookForCard() noexcept {
  const core::StorageStatus found = storage_.Start();
  if (found != core::StorageStatus::kOk) {
    LogLine line;
    line.Text("book: found no memory card (").Text(core::StorageStatusName(found)).Text(")");
    stream_.SendText(line.View());
  }
}

void BookViewer::ShowNote(Note note, const epub::BundleChapter& record) noexcept {
  note_ = note;
  noteReason_ = record.reason;
  chapter_ = finder_.Chapter();
  // A refused chapter has no lines, and its note is all of it. The note after a
  // chapter that was cut short stands at its end, after its last line. The
  // finder has no lines of the note, and nothing laid out ahead.
  page_ = layout::ChapterPage{};
  page_.found = true;
  page_.first = note == Note::kCutShort ? finder_.End() : ChapterPlace{};
  page_.next = page_.first;
  hasPage_ = true;
  NoteWords(note, ReasonOf(record.reason), chapter_, shelf_.Chapters(), noteTitle_, noteText_);
  DrawAndShowNote();
}

void BookViewer::DrawAndShowNote() noexcept {
  // The panel keeps none of the page before, including its pictures.
  memory_.Pictures().Clear();
  finder_.MakeRoomForScreen();
  menuDrawer_.DrawNote(noteTitle_, noteText_, panel_, margin_);
  ShowDrawn();
}

// ---- Importing a chapter that has not been imported yet ----

void BookViewer::BeginImport() noexcept {
  const std::size_t chapter = finder_.Wanted().chapter;
  if (aheadImport_ == AheadImport::kImporting && importer_.Chapter() == chapter) {
    // The search reached the chapter that the viewer is importing ahead: the
    // import goes on, and the reader waits only for the rest of it.
    GoOnAtPress();
    return;
  }
  if (aheadRun_) {
    // The viewer has one importer.
    if (aheadImport_ == AheadImport::kImporting) {
      LogLine line;
      line.Text("book: chapter ")
          .Number(chapter + 1)
          .Text(" has not been imported either: the viewer abandons the import ahead of chapter ")
          .Number(importer_.Chapter() + 1);
      stream_.SendText(line.View());
    }
    DropImportAhead();
  }
  // Where the shelf was to open the bundle again, the import below does so
  // once it is over (FinishImport()).
  aheadImport_ = AheadImport::kNone;
  importBeganUs_ = clock_.NowUs();
  importer_.BeginChapter(chapter, importBeganUs_);
  importNoteOn_ = false;
  importNoteDrawn_ = false;
  importGivenUp_ = false;
  importFailed_ = false;
  import_ = Import::kImporting;
  phase_ = Phase::kImporting;
  LogLine line;
  line.Text("book: chapter ").Number(importer_.Chapter() + 1).Text(" has not been imported: the viewer imports it");
  stream_.SendText(line.View());
  if (!TakeImporterBeside()) {
    MakeRoom();
  }
}

void BookViewer::BeginMaking() noexcept {
  making_ = true;
  importBeganUs_ = clock_.NowUs();
  importer_.BeginBundle(kMadeBy, importBeganUs_);
  importNoteOn_ = false;
  importNoteDrawn_ = false;
  importGivenUp_ = false;
  importFailed_ = false;
  import_ = Import::kImporting;
  phase_ = Phase::kImporting;
  LogLine line;
  line.Text("book: ").Text(shelf_.Name()).Text(": ");
  switch (shelf_.ToBeMade()) {
    case BookShelf::Remake::kNoBundle:
      line.Text("no bundle yet");
      break;
    case BookShelf::Remake::kUnusable:
      line.Text("the viewer cannot use its bundle (").Text(epub::BundleStatusName(shelf_.Unusable())).Text(")");
      break;
    case BookShelf::Remake::kOtherEpub:
      line.Text("its EPUB has changed since its bundle was made");
      break;
    case BookShelf::Remake::kNo:
      break;
  }
  line.Text(": the viewer makes a bundle from its EPUB");
  stream_.SendText(line.View());
}

bool BookViewer::TakeImporterBeside() noexcept {
  // On a device without PSRAM, the importer does not fit beside all of the
  // viewer's memory, but it can fit beside the panel's memory and the
  // letters, which the viewer keeps so that it can still draw the note. The
  // pictures of the page shown are in the memory that the viewer frees, so
  // it does not free it while the panel may still read them.
  if (memory_.GivesUp()) {
    if (panel_.Busy(clock_.NowUs())) {
      return false;
    }
    GivePagesUp();
  }
  return importer_.Allocate();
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
  if (!importer_.Allocate()) {
    importer_.Fail(NotImported::kNoMemory);
    ImportFailed();
    return;
  }
  import_ = Import::kImporting;
  // To make a bundle, the importer has found the EPUB, and opens it at once.
  if (making_) {
    AfterStep(importer_.Step());
  }
}

void BookViewer::GivePagesUp() noexcept {
  memory_.GivePagesUp(finder_, drawer_);
  stream_.SendText(making_ ? "book: the viewer frees its pages' memory to make the book's bundle"
                           : "book: the viewer frees its pages' memory to import the chapter");
}

void BookViewer::GiveUpMemory() noexcept {
  memory_.GiveUpAll(panel_, finder_, drawer_);
  importNoteOn_ = false;
  stream_.SendText(making_ ? "book: the viewer frees all the memory it can to make the book's bundle"
                           : "book: the viewer frees all the memory it can to import the chapter");
}

bool BookViewer::TakeMemoryBack() noexcept { return memory_.TakeBack(panel_, finder_, drawer_); }

void BookViewer::ImportStep() noexcept {
  switch (import_) {
    case Import::kImporting: {
      ShelfImporter::Result result = importer_.Step();
      if (result == ShelfImporter::Result::kNeedsImporter) {
        // To make a bundle, the viewer allocates the importer once the EPUB
        // has been found, and the importer opens it at once.
        if (!TakeImporterBeside()) {
          MakeRoom();
          return;
        }
        result = importer_.Step();
      } else if (result == ShelfImporter::Result::kLending) {
        // The importer adds the chapter to the shelf's bundle through the
        // shelf's file, which the shelf opens for update, so that neither
        // reads the bundle again: the finder stops reading it first, and the
        // shelf lends the file at once.
        finder_.Close();
        result = importer_.Step();
      }
      AfterStep(result);
      return;
    }

    case Import::kRoom:
      RoomStep();
      return;

    case Import::kReopening:
      if (shelf_.OpenStep()) {
        return;
      }
      if (!shelf_.Opened()) {
        NotOpenedNote(NotOpened::kUnreadable, epub::BundleStatusName(shelf_.Bundle().Status()));
        return;
      }
      AfterImport();
      return;
  }
}

void BookViewer::AfterStep(ShelfImporter::Result result) noexcept {
  switch (result) {
    case ShelfImporter::Result::kWorking:
    case ShelfImporter::Result::kNeedsImporter:
    case ShelfImporter::Result::kLending:
      return;
    case ShelfImporter::Result::kDone:
      FinishImport();
      return;
    case ShelfImporter::Result::kFailed:
      ImportFailed();
      return;
  }
}

void BookViewer::ImportFailed() noexcept {
  // The shelf importer has logged why (ShelfImporter::Why()).
  importFailed_ = true;
  if (!making_) {
    aheadChooser_.Failed(importer_.Chapter(), importer_.Why());
  }
  FinishImport();
}

void BookViewer::FinishImport() noexcept {
  // The importer gives the shelf its bundle's file back, or has the shelf close
  // the bundle where it may not be as the shelf read it (ShelfImporter::End()).
  const bool closed = importer_.End();
  if (memory_.Out() && !TakeMemoryBack()) {
    stream_.SendText(making_
                         ? "book: the viewer cannot allocate the memory to set the text after making the bundle"
                         : "book: the viewer cannot allocate the memory to set the text after importing the chapter");
    Fail();
    return;
  }
  if (making_) {
    AfterMaking();
    return;
  }
  if (closed) {
    if (const std::string_view why = shelf_.BeginReopen(); !why.empty()) {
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
  titles_.Forget();
  finder_.Book(shelf_.Bundle(), shelf_.File(), shelf_.Language());
  // The panel abandons the note that the chapter was being imported, if it is
  // still writing the note, for what follows.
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
    // Where the viewer skipped a page on the way to the chapter, it shows that
    // page, as the finder laid it out, in place of the note.
    if (legs_ > 1) {
      BackAlongRoute();
      return;
    }
    BackToShown();
    if ((importNoteOnPanel_ || menuOnPanel_) && !sleepAsked_) {
      ShowShownAgain();
    }
    return;
  }
  if (importFailed_) {
    ShowNotImported();
    return;
  }
  // The finder looks for the page again, in the chapter that is now imported.
  finder_.Again();
  phase_ = Phase::kSeeking;
}

void BookViewer::AfterMaking() noexcept {
  making_ = false;
  // The panel abandons the note that the bundle was being made, if it is still
  // writing the note, for what follows.
  if (importNoteOn_ && panel_.Writing()) {
    panel_.GiveUp();
  }
  importNoteOn_ = false;
  if (importGivenUp_) {
    // Only sleep cancels it, and there is no page of the book to return to.
    phase_ = Phase::kIdle;
    return;
  }
  if (importFailed_) {
    // A file named as an EPUB that is not even a ZIP file is not a book.
    if (importer_.NotZip()) {
      NotOpenedNote(NotOpened::kNotABook, BookImporter::FailureName(BookImporter::Failure::kNotZip));
      return;
    }
    ShowBookNotImported();
    return;
  }
  // The viewer opens the book as it opens any book, and does not make the
  // bundle again if it still cannot use it.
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
  // There is no page of the book: the buttons that move through a book do
  // nothing, and closing the menu on the note tries again.
  page_ = layout::ChapterPage{};
  hasPage_ = false;
  needsShow_ = false;
  finder_.ForgetPage();
  BookNotImportedWords(importer_.Why(), shelf_.Name(), noteTitle_, noteText_);
  DrawAndShowNote();
}

void BookViewer::GiveUpImport() noexcept {
  importGivenUp_ = true;
  // Once the viewer is opening the book again, it lets that finish.
  if (import_ != Import::kReopening) {
    FinishImport();
  }
}

void BookViewer::ShowImportNote(bool atOnce) noexcept {
  std::string text;
  LogLine line;
  if (making_) {
    // The book's title, once its package has been read whole.
    const std::string_view title = importer_.Title();
    importTitle_ = title.empty() ? std::string("Preparing the book") : "Preparing " + std::string(title);
    text = "The book is being prepared for reading, and will open when it is ready.";
    line.Text("book: ")
        .Text(shelf_.Name())
        .Text(atOnce ? ": the viewer shows the note before it frees its memory to make the bundle"
                     : ": making its bundle is taking a while: the viewer shows the note that it is being made");
  } else {
    importTitle_ =
        "Preparing chapter " + std::to_string(importer_.Chapter() + 1) + " of " + std::to_string(importer_.Documents());
    text = "This chapter is being prepared for reading, and will open when it is ready.";
    line.Text("book: chapter ")
        .Number(importer_.Chapter() + 1)
        .Text(atOnce ? ": the viewer shows the note before it frees its memory to import the chapter"
                     : ": importing it is taking a while: the viewer shows the note that it is being imported");
  }
  memory_.Pictures().Clear();
  finder_.MakeRoomForScreen();
  menuDrawer_.DrawNote(importTitle_, text, panel_, margin_);
  // When the viewer shows the note at once, before an import that may end
  // soon, it uses a fast refresh where the panel can, as for a page turn.
  // The viewer shows the page after the import anew in any case.
  panel_.Show(atOnce ? GlyphPanel::Change::kTurn : GlyphPanel::Change::kAnew);
  importNoteOn_ = true;
  importNoteDrawn_ = true;
  importNoteOnPanel_ = true;
  stream_.SendText(line.View());
}

void BookViewer::ShowNotImported() noexcept {
  note_ = Note::kNotImported;
  noteReason_ = 0;
  chapter_ = importer_.Chapter();
  // Like a refused chapter, it is the note and nothing else.
  page_ = layout::ChapterPage{};
  page_.found = true;
  hasPage_ = true;
  NotImportedWords(importer_.Why(), chapter_, shelf_.Chapters(), noteTitle_, noteText_);
  DrawAndShowNote();
}

// ---- Importing ahead ----

bool BookViewer::ImportAheadWanted(std::uint64_t now, bool busy) const noexcept {
  if (phase_ != Phase::kIdle || asked_ != Asked::kNothing || waitingCount_ > 0 || sleepAsked_ || panelDown_ || busy) {
    return false;
  }
  // After the import, the finder opens the chapter shown again at once.
  if (aheadImport_ == AheadImport::kReseating) {
    return true;
  }
  // From a page of the book, or from a chapter's note, while a chapter that
  // the viewer may import ahead has not been imported.
  if (!aheadChooser_.MayImport() || !hasPage_ || needsShow_ || making_ || !shelf_.Bundle().IsOpen() ||
      (note_ != Note::kNone && note_ != Note::kRefused && note_ != Note::kCutShort) ||
      (!aheadRun_ && (aheadChooser_.FinishedFrom(chapter_) || shelf_.Bundle().Totals().notImported == 0))) {
    return false;
  }
  // Once nothing else is left to do ahead for the page shown.
  Goal before;
  if (NextAheadWork(before) != AheadWork::kNone) {
    return false;
  }
  return now >= restSinceUs_ + (tour_ && !tourDone_ ? 0 : kImportAheadAfterUs);
}

bool BookViewer::ImportAheadHolds() const noexcept {
  return aheadImport_ == AheadImport::kReopening || (aheadImport_ == AheadImport::kImporting && importer_.Committing());
}

void BookViewer::ImportAheadStep(std::uint64_t until) noexcept {
  switch (aheadImport_) {
    case AheadImport::kNone:
    case AheadImport::kChecking:
      CheckAheadStep(until);
      return;
    case AheadImport::kImporting:
      aheadPaused_ = false;
      do {
        AheadStep();
      } while (aheadImport_ == AheadImport::kImporting && clock_.NowUs() < until);
      return;
    case AheadImport::kReopening: {
      bool more = true;
      do {
        more = shelf_.OpenStep();
      } while (more && clock_.NowUs() < until);
      if (more) {
        return;
      }
      aheadImport_ = AheadImport::kNone;
      if (!shelf_.Opened()) {
        NotOpenedNote(NotOpened::kUnreadable, epub::BundleStatusName(shelf_.Bundle().Status()));
        return;
      }
      AfterImportAhead();
      return;
    }
    case AheadImport::kReseating:
      ReseatStep(until);
      return;
  }
}

void BookViewer::CheckAheadStep(std::uint64_t until) noexcept {
  // The viewer reads the records from the chapter shown again once that
  // chapter changes.
  if (aheadImport_ != AheadImport::kChecking || aheadChooser_.From() != chapter_) {
    aheadImport_ = AheadImport::kChecking;
    aheadChooser_.Begin(chapter_, shelf_.Bundle().Book().documents);
  }
  while (const std::optional<std::size_t> chapter = aheadChooser_.Next()) {
    epub::BundleChapter record;
    if (shelf_.Bundle().ReadChapter(*chapter, record) != epub::BundleStatus::kOk) {
      break;
    }
    const ImportAheadChooser::Finding finding = aheadChooser_.Add(PageFinder::HoldsOf(record));
    if (finding == ImportAheadChooser::Finding::kImport) {
      ImportAheadOf(*chapter);
      return;
    }
    if (finding == ImportAheadChooser::Finding::kNothing) {
      break;
    }
    if (clock_.NowUs() >= until) {
      return;
    }
  }
  // The viewer imports nothing ahead from this chapter.
  aheadChooser_.Finish();
  if (aheadRun_) {
    EndImportAhead();
    return;
  }
  aheadImport_ = AheadImport::kNone;
}

void BookViewer::ImportAheadOf(std::size_t chapter) noexcept {
  // Without PSRAM, once Down has shown the page written ahead, the viewer frees
  // the importer before the next chapter, so that it can lay out the pages
  // around the page shown ahead again. It imports the chapter at the next rest.
  if (aheadRun_ && aheadMoved_) {
    EndImportAhead();
    return;
  }
  LogLine line;
  line.Text("book: chapter ").Number(chapter + 1).Text(" has not been imported: the viewer imports it ahead");
  stream_.SendText(line.View());
  if (!aheadRun_) {
    BeginImportAhead(chapter);
    return;
  }
  // With the EPUB that the importer has open.
  if (!importer_.ImportNext(chapter, clock_.NowUs())) {
    EndImportAhead();
    return;
  }
  aheadImport_ = AheadImport::kImporting;
}

void BookViewer::BeginImportAhead(std::size_t chapter) noexcept {
  aheadImport_ = AheadImport::kImporting;
  aheadRun_ = true;
  aheadPaused_ = false;
  aheadMoved_ = false;
  // Where the chapter shown ends, and whether it is whole, so that the viewer
  // knows whether Down from the page shown reaches the chapter being imported
  // without the finder, which it may stop.
  aheadEnd_ = {};
  aheadWhole_ = false;
  if (note_ == Note::kNone && finder_.HasOpen(chapter_)) {
    aheadEnd_ = finder_.End();
    aheadWhole_ = finder_.OpenRecord().state == epub::ChapterState::kWhole;
  }
  // Without PSRAM, the viewer keeps the page after, which the panel wrote into
  // its spare plane: Down shows it during the import. The panel draws a page
  // with a picture from the memory that the viewer frees, so not such a page.
  keptAhead_ = memory_.GivesUp() && drawnAhead_ == DrawnAhead::kDone && ahead_.written &&
               memory_.Pictures().Count() == 0 && finder_.AheadSet(chapter_, page_.next);
  if (keptAhead_) {
    keptPage_ = finder_.AheadPage();
  }
  importer_.BeginChapter(chapter, clock_.NowUs());
  const bool beside = TakeImporterBeside();
  if (memory_.Out()) {
    // The finder has stopped, and forgotten what it laid out ahead, whether
    // the importer then fitted or not.
    listStale_ = listStale_ || drawnAhead_ != DrawnAhead::kNone;
    drawnAhead_ = DrawnAhead::kNone;
  }
  if (!beside) {
    // The viewer shows no note ahead: the reader is reading the page shown.
    importer_.Fail(NotImported::kNoMemory);
    ImportAheadFailed();
  }
}

void BookViewer::AheadStep() noexcept {
  ShelfImporter::Result result = importer_.Step();
  if (result == ShelfImporter::Result::kLending) {
    // The finder goes on reading the chapter shown through the file that the
    // shelf lends the importer: the importer writes the chapter after
    // everything committed, and nothing reads the bundle while the importer
    // commits it (ImportAheadHolds()).
    result = importer_.Step();
  }
  switch (result) {
    case ShelfImporter::Result::kWorking:
    case ShelfImporter::Result::kNeedsImporter:
    case ShelfImporter::Result::kLending:
      return;
    case ShelfImporter::Result::kDone:
      // The next chapter, with the importer kept.
      ++importedAhead_;
      aheadImport_ = AheadImport::kChecking;
      return;
    case ShelfImporter::Result::kFailed:
      ImportAheadFailed();
      return;
  }
}

bool BookViewer::TakeAskedAhead() noexcept {
  if (asked_ == Asked::kNothing) {
    return false;
  }
  switch (aheadImport_) {
    case AheadImport::kNone:
      return false;
    case AheadImport::kReseating:
      // The press's search replaces this work.
      aheadImport_ = AheadImport::kNone;
      return false;
    case AheadImport::kChecking:
      if (!aheadRun_) {
        // The press's search replaces this work, which the viewer does again
        // at the next rest.
        aheadImport_ = AheadImport::kNone;
        return false;
      }
      break;
    case AheadImport::kReopening:
      // The press waits until the shelf has opened the bundle (Tick()).
      return true;
    case AheadImport::kImporting:
      break;
  }
  if (!memory_.Out()) {
    // The importer has memory of its own, beside the viewer's: the press
    // pauses the import, which goes on at the next rest. A search that reaches
    // the chapter goes on with it (BeginImport()), and another book, sleep or
    // another chapter to import abandons it.
    if (!aheadPaused_ && aheadImport_ == AheadImport::kImporting) {
      aheadPaused_ = true;
      LogLine line;
      line.Text("book: chapter ").Number(importer_.Chapter() + 1).Text(": a press pauses its import ahead");
      stream_.SendText(line.View());
    }
    return false;
  }
  // Without PSRAM, the viewer can show the page after, from the panel's spare
  // plane, without the memory that the importer has.
  if (asked_ == Asked::kNextPage && keptAhead_ && note_ == Note::kNone) {
    ShowKeptAhead();
    return true;
  }
  // A press that needs the chapter being imported goes on with the import.
  if (aheadImport_ == AheadImport::kImporting && chapter_ == aheadChooser_.From() &&
      aheadChooser_.DownTo() == importer_.Chapter() &&
      (asked_ == Asked::kNextChapter || (asked_ == Asked::kNextPage && DownReachesAhead()))) {
    ContinueAheadAtPress();
    return true;
  }
  // Any other press needs the memory that the importer has.
  LogLine line;
  if (aheadImport_ == AheadImport::kImporting) {
    line.Text("book: chapter ").Number(importer_.Chapter() + 1).Text(": a press abandons its import ahead");
  } else {
    line.Text("book: a press ends the import ahead between two chapters");
  }
  stream_.SendText(line.View());
  DropImportAhead();
  return aheadImport_ == AheadImport::kReopening;
}

bool BookViewer::DownReachesAhead() const noexcept {
  // After a chapter's note comes the next chapter, and so does the page after
  // a whole chapter's last page; after a chapter that was cut short comes its
  // note.
  return note_ != Note::kNone || (aheadWhole_ && page_.next == aheadEnd_);
}

void BookViewer::ShowKeptAhead() noexcept {
  asked_ = Asked::kNothing;
  press_ = pressAsked_;
  pressAsked_ = {};
  route_[0] = {.goal = {.chapter = chapter_, .entry = Entry::kDown, .place = page_.next, .direction = 1},
               .asked = Asked::kNextPage,
               .asShown = false};
  legs_ = 1;
  flight_ = Asked::kNextPage;
  asShown_ = false;
  BeginTimes();
  // The viewer keeps only a page with no pictures.
  times_.ahead = WorkAhead{.drawnUs = ahead_.drawnUs, .writtenUs = ahead_.writtenUs, .written = ahead_.written};
  page_ = keptPage_;
  note_ = Note::kNone;
  hasPage_ = true;
  keptAhead_ = false;
  aheadMoved_ = true;
  stream_.SendText("book: Down shows the page written ahead, and the import ahead waits");
  ShowDrawn();
}

void BookViewer::ContinueAheadAtPress() noexcept {
  const Asked asked = asked_;
  asked_ = Asked::kNothing;
  press_ = pressAsked_;
  pressAsked_ = {};
  // The page the press requests: the first page of the chapter being
  // imported, which the finder, stopped now, looks for once the import is over
  // (AfterImport()).
  const Goal goal{.chapter = importer_.Chapter(), .entry = Entry::kStart, .place = {}, .direction = 1};
  route_[0] = {.goal = goal, .asked = asked, .asShown = false};
  legs_ = 1;
  flight_ = asked;
  asShown_ = false;
  BeginTimes();
  drawnAhead_ = DrawnAhead::kNone;
  finder_.Go(goal);
  numbering_ = false;
  fromWhereLeft_ = false;
  cardRetried_ = false;
  GoOnAtPress();
}

void BookViewer::GoOnAtPress() noexcept {
  LogLine line;
  line.Text("book: chapter ").Number(importer_.Chapter() + 1).Text(": the viewer goes on with its import ahead");
  stream_.SendText(line.View());
  aheadImport_ = AheadImport::kNone;
  aheadRun_ = false;
  keptAhead_ = false;
  aheadPaused_ = false;
  // The reader waits for the rest of the import, and sees the note once the
  // wait has lasted kImportNoteAfterUs.
  importBeganUs_ = clock_.NowUs();
  importNoteOn_ = false;
  importNoteDrawn_ = false;
  importGivenUp_ = false;
  importFailed_ = false;
  import_ = Import::kImporting;
  phase_ = Phase::kImporting;
}

void BookViewer::ImportAheadFailed() noexcept {
  // The shelf importer has logged why. The viewer shows nothing: the reader is
  // reading the page shown. It imports the chapter when the reader reaches it,
  // and shows the note there if that import fails too.
  aheadChooser_.Failed(importer_.Chapter(), importer_.Why());
  EndImportAhead();
}

void BookViewer::DropImportAhead() noexcept {
  switch (aheadImport_) {
    case AheadImport::kNone:
    case AheadImport::kReopening:
      return;
    case AheadImport::kReseating:
      aheadImport_ = AheadImport::kNone;
      return;
    case AheadImport::kChecking:
      if (!aheadRun_) {
        aheadImport_ = AheadImport::kNone;
        return;
      }
      break;
    case AheadImport::kImporting:
      ++aheadAbandoned_;
      break;
  }
  EndImportAhead();
}

void BookViewer::EndImportAhead() noexcept {
  // The shelf importer gives the shelf its bundle's file back, or has the
  // shelf close the bundle after a commit that failed (ShelfImporter::End()).
  const bool closed = importer_.End();
  aheadImport_ = AheadImport::kNone;
  aheadRun_ = false;
  keptAhead_ = false;
  aheadPaused_ = false;
  if (memory_.Out() && !TakeMemoryBack()) {
    stream_.SendText("book: the viewer cannot allocate the memory to set the text after the import ahead");
    Fail();
    return;
  }
  if (closed) {
    titles_.Forget();
    if (const std::string_view why = shelf_.BeginReopen(); !why.empty()) {
      NotOpenedNote(NotOpened::kUnreadable, why);
      return;
    }
    aheadImport_ = AheadImport::kReopening;
    return;
  }
  AfterImportAhead();
}

void BookViewer::AfterImportAhead() noexcept {
  finder_.Book(shelf_.Bundle(), shelf_.File(), shelf_.Language());
  // Without PSRAM, the finder closed the chapter shown to free its memory. It
  // opens the chapter again, and lays out the page shown again, so that it can
  // lay out the pages around it ahead. A press does this with its own search,
  // and neither sleep nor another book needs it.
  if (hasPage_ && note_ == Note::kNone && !finder_.HasOpen(chapter_) && phase_ == Phase::kIdle &&
      asked_ == Asked::kNothing && !sleepAsked_ && !panelDown_) {
    listStale_ = listStale_ || drawnAhead_ != DrawnAhead::kNone;
    drawnAhead_ = DrawnAhead::kNone;
    reseatPaging_ = false;
    finder_.Go({.chapter = chapter_, .entry = Entry::kDown, .place = page_.first, .direction = 0});
    aheadImport_ = AheadImport::kReseating;
  }
}

void BookViewer::ReseatStep(std::uint64_t until) noexcept {
  for (;;) {
    PageFinder::Found found = PageFinder::Found::kSeeking;
    if (reseatPaging_) {
      if (!finder_.PageStep()) {
        reseatPaging_ = false;
        found = finder_.PagingDone();
      } else {
        found = PageFinder::Found::kPaging;
      }
    } else {
      found = finder_.SeekStep();
    }
    if (found == PageFinder::Found::kPaging) {
      reseatPaging_ = true;
    } else if (found != PageFinder::Found::kSeeking) {
      aheadImport_ = AheadImport::kNone;
      if (found != PageFinder::Found::kPage) {
        // The finder lays out nothing ahead, and the next press searches for
        // its page as usual.
        LogLine line;
        line.Text("book: chapter ")
            .Number(chapter_ + 1)
            .Text(": the finder could not open it again after the import ahead");
        stream_.SendText(line.View());
      }
      return;
    }
    if (clock_.NowUs() >= until) {
      return;
    }
  }
}

void BookViewer::PageFound() noexcept {
  page_ = finder_.Page();
  chapter_ = finder_.Chapter();
  note_ = Note::kNone;
  hasPage_ = true;
  // A press that waits for the pager to lay out this page skips it before the
  // viewer draws any of it: the next turn begins with that press (TakeOver()).
  BeginDrawing();
}

// ---- Drawing the page ----

void BookViewer::BeginDrawing() noexcept {
  times_.picturedUs = 0;
  drawer_.Begin(finder_.Reader(), chapter_, finder_.Lines(),
                {.panel = panel_, .own = memory_.Letters(), .pictures = memory_.Pictures()}, margin_,
                static_cast<std::uint16_t>(margin_ + lineRoom_), choices_.pageHeight);
  BeginTitles(page_.first);
  phase_ = Phase::kDrawing;
}

void BookViewer::BeginTitles(layout::ChapterPlace first) noexcept {
  if (lineRoom_ == 0 || titles_.Serves(chapter_, first) || !shelf_.Bundle().IsOpen()) {
    return;
  }
  titles_.Begin(shelf_.Bundle(), shelf_.File(), chapter_, finder_.OpenRecord(), first);
}

bool BookViewer::DrawStep(layout::ChapterPlace first) noexcept {
  if (titles_.Step() || !drawer_.Step()) {
    return false;
  }
  PlacePageLines(first);
  return true;
}

void BookViewer::PlacePageLines(layout::ChapterPlace first) noexcept {
  entryDrawn_ = titles_.EntryAt(first);
  if (lineRoom_ == 0) {
    return;
  }
  std::array<char, 8> battery{};
  std::string_view level;
  if (battery_ != nullptr) {
    if (const std::optional<std::uint8_t> percent = battery_->Percent()) {
      const int written = std::snprintf(battery.data(), battery.size(), "%u%%", unsigned{*percent});
      level = {battery.data(),
               static_cast<std::size_t>(std::clamp<int>(written, 0, static_cast<int>(battery.size()) - 1))};
    }
  }
  std::array<char, 24> number{};
  const std::string_view page = PageCount::Write(count_.NumberOf(chapter_, first), number);
  menuDrawer_.DrawPageLines({.head = bookTitle_, .page = page, .chapter = titles_.TitleAt(first), .battery = level},
                            panel_, margin_);
}

void BookViewer::Drawn() noexcept {
  if (memory_.Pictures().Count() != 0) {
    memory_.Pictures().BeginMaking();
    phase_ = Phase::kPicturing;
    return;
  }
  ShowDrawn();
}

void BookViewer::ShowDrawn() noexcept {
  if (bandRedrawing_) {
    // The page shown, drawn again so that the band goes over it as the device
    // sleeps (BeginSleep()); or, where the viewer could not draw it again, a
    // note in its place, for which it shows the plain page.
    bandRedrawing_ = false;
    if (note_ != Note::kNone) {
      stream_.SendText(kBandNotRedrawn);
      ShowPlainSleep();
      return;
    }
    ShowBand();
    return;
  }
  listStale_ = false;
  // The viewer turns to a page of the chapter on the panel, and shows a page of
  // another chapter or book anew.
  const bool turned = hasShown_ && shownBook_ == shelf_.Book() && shownChapter_ == chapter_;
  panel_.Show(turned ? GlyphPanel::Change::kTurn : GlyphPanel::Change::kAnew, press_);
  phase_ = Phase::kShowing;
}

void BookViewer::SayPictures() noexcept {
  if (memory_.Pictures().EpubFound() && !epubSaid_) {
    epubSaid_ = true;
    LogLine line;
    line.Text("book: the viewer reads its pictures from ").Text(memory_.Pictures().EpubPath());
    stream_.SendText(line.View());
  }
  const std::uint32_t total = shelf_.Bundle().Book().pictures;
  for (std::uint32_t i = 0; i < memory_.Pictures().Count(); ++i) {
    LogLine line;
    line.Text("book: picture ")
        .Number(memory_.Pictures().Number(i) + 1U)
        .Text(" of ")
        .Number(total)
        .Text(", ")
        .Number(memory_.Pictures().Width(i))
        .Text("x")
        .Number(memory_.Pictures().Height(i))
        .Text(": ");
    switch (memory_.Pictures().StateOf(i)) {
      case PagePictures::State::kKept:
        if (!memory_.Pictures().Made(i)) {
          line.Text("from the cache");
          break;
        }
        {
          const draw::PictureMaker::Times& times = memory_.Pictures().Timing(i);
          line.Text("made from a ")
              .Text(memory_.Pictures().FileName(i))
              .Text(", ")
              .Text(memory_.Pictures().KindName(i))
              .Text(", read at ")
              .Number(memory_.Pictures().ReadWidth(i))
              .Text("x")
              .Number(memory_.Pictures().ReadHeight(i))
              .Text(" in ")
              .Number(memory_.Pictures().MakingUs(i) / 1000)
              .Text(" ms: reading ")
              .Number(times.reading / 1000)
              .Text(" ms, scaling ")
              .Number(times.scaling / 1000)
              .Text(" ms, dithering ")
              .Number(times.dithering / 1000)
              .Text(" ms, caching ")
              .Number(memory_.Pictures().KeepingUs(i) / 1000)
              .Text(" ms");
        }
        break;
      case PagePictures::State::kWaiting:
        line.Text("not shown, the viewer abandoned the page");
        break;
      case PagePictures::State::kNotShown:
        line.Text("not shown, ").Text(memory_.Pictures().Note(i) != nullptr ? memory_.Pictures().Note(i) : "?");
        break;
    }
    stream_.SendText(line.View());
  }
  LogLine line;
  line.Text("book: ")
      .Count(memory_.Pictures().Count(), " picture", " pictures")
      .Text(" on the page, ready in ")
      .Number(times_.picturedUs / 1000)
      .Text(" ms");
  if (times_.ahead && times_.ahead->made) {
    line.Text(" (made ahead in ").Number(times_.ahead->madeUs / 1000).Text(" ms)");
  }
  stream_.SendText(line.View());
}

void BookViewer::Finished() noexcept {
  ++shown_;
  needsShow_ = false;
  LogLine line;
  if (note_ == Note::kBookNotImported || note_ == Note::kBookNotOpened || note_ == Note::kNoBooks ||
      note_ == Note::kNoCard) {
    if (note_ == Note::kNoBooks) {
      line.Text("book: the note that there are no books in ").Text(kFolder);
    } else if (note_ == Note::kNoCard) {
      line.Text("book: the note that there is no memory card");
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
          .Text(ShelfImporter::NotImportedName(importer_.Why()))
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
        .Text(note_ == Note::kNotImported ? ShelfImporter::NotImportedName(importer_.Why())
                                          : epub::ImportReasonName(ReasonOf(noteReason_)))
        .Text("), made in ")
        .Number(times_.openUs / 1000)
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
        .Number(times_.openUs / 1000)
        .Text(" ms, paged ")
        .Number(times_.pagedUs / 1000)
        .Text(" ms");
    if (asShown_) {
      line.Text(" (as it was shown)");
    }
    if (finder_.CameAhead()) {
      line.Text(" (laid out ahead in ").Number(finder_.CameAheadUs() / 1000).Text(" ms)");
    }
    line.Text(", drawn ").Number(times_.drawnUs / 1000).Text(" ms");
    if (times_.ahead) {
      line.Text(" (drawn ahead in ").Number(times_.ahead->drawnUs / 1000).Text(" ms)");
    }
    // The panel's figures go on a separate line: with them, a page's line
    // would be longer than a line of log text can be.
    stream_.SendText(line.View());
    line.Clear();
    line.Text("book: the panel: planes ");
  } else {
    line.Text("book: an empty page: planes ");
  }
  line.Number(panel_.PlanesUs() / 1000).Text(" ms");
  if (times_.ahead && times_.ahead->written) {
    line.Text(" (written ahead in ").Number(times_.ahead->writtenUs / 1000).Text(" ms)");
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
  // What did not fit goes on a separate line, which the figures above leave no
  // room for. The page drawer did not draw a note, so its counts belong to
  // another page.
  const PageDrawer::LeftOut left = note_ == Note::kNone ? drawer_.Left() : PageDrawer::LeftOut{};
  if (panel_.LeftOut() > 0 || left.letters > 0 || left.markers > 0 || left.pictures > 0) {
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
    note(left.pictures, " picture", " pictures", " not placed");
    stream_.SendText(notes.View());
  }
  if (press_.atUs != 0) {
    LogLine pressed;
    pressed.Text(press_.asked ? "book: from the tour's request, " : "book: from the press, ")
        .Number(panel_.PressToRefreshUs() / 1000)
        .Text(" ms to the refresh and ")
        .Number(panel_.PressToShownUs() / 1000)
        .Text(" ms to the page");
    stream_.SendText(pressed.View());
  }
  bookPending_ = false;
  hasShown_ = hasPage_;
  shownBook_ = shelf_.Book();
  shownChapter_ = chapter_;
  shownPage_ = page_;
  shownNote_ = note_;
  // The panel no longer shows a note that a chapter or a book is being
  // prepared.
  importNoteOnPanel_ = false;
  menuOnPanel_ = false;
  menuChanged_ = false;
  entryShown_ = note_ == Note::kNone ? entryDrawn_ : std::nullopt;
  restSinceUs_ = clock_.NowUs();
  RememberShown();
  asShown_ = false;
  press_ = {};
  flight_ = Asked::kNothing;
  legs_ = 0;
  finder_.ForgetCameAhead();
  times_.ahead.reset();
  // Drawn while the count was not done, it has no number; a note, or a page
  // with no line below it, has none to have.
  shownNumbered_ =
      !hasPage_ || note_ != Note::kNone || lineRoom_ == 0 || count_.NumberOf(chapter_, page_.first).has_value();
  SayFaces();
  // The page shown again with its number is at the place already kept, and is
  // not a step of the tour, which requested its next page when it was first
  // shown.
  const bool renumbered = numbering_;
  numbering_ = false;
  if (!renumbered) {
    KeepPlace();
  }
  phase_ = Phase::kIdle;
  if (tour_ && !tourDone_ && !renumbered) {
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
  // The first page of a book counts as one of the pages turned forward.
  ++tourSteps_;
  // Tick() requests it once nothing is left to do ahead.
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
  // An entry of the contents goes from a page of the book to another, so a
  // book with no page to show has none to choose.
  if (hasPage_ && shelf_.Bundle().IsOpen()) {
    contents_.Begin(shelf_.Bundle(), chapter_);
  } else {
    contents_.Forget();
  }
  menu_.Open();
  menuChanged_ = false;
  ShowMenu();
}

void BookViewer::ContentsStep(std::uint64_t until) noexcept {
  if (!contents_.Reading()) {
    return;
  }
  while (contents_.Step() && clock_.NowUs() < until) {
  }
  if (!contents_.Reading() && contents_.Status() != epub::BundleStatus::kOk) {
    LogLine line;
    line.Text("book: the menu has ")
        .Number(contents_.Count())
        .Text(" of the ")
        .Number(shelf_.Bundle().Book().contents)
        .Text(" entries of the contents (")
        .Text(epub::BundleStatusName(contents_.Status()))
        .Text(")");
    stream_.SendText(line.View());
  }
}

void BookViewer::ShowMenu() noexcept {
  // The panel keeps none of the page, including its pictures.
  memory_.Pictures().Clear();
  finder_.MakeRoomForScreen();
  ScreenText::PageSetter page;
  if (menu_.TextOpen()) {
    // For the page's sample, which is laid out as a book's page is.
    const std::span<layout::Hyphenator> tables(hyphenators_.get(), hyphenatorCount_);
    page = {.setter = finder_.LendSetter(),
            .hyphenator = layout::ChapterHyphenators(tables, BookMenu::kSampleLanguage, BookMenu::kSampleLanguage,
                                                     std::span<const std::string_view>())
                              .For(0)};
  }
  menu_.Draw(menuDrawer_, panel_, margin_, page);
  panel_.Show(GlyphPanel::Change::kTurn, press_);
  press_ = {};
  menuShown_ = false;
  menuOnPanel_ = true;
  phase_ = Phase::kMenu;
  menu_.LogShown();
}

void BookViewer::TakeMenuPresses() noexcept {
  // The viewer shows the menu once after all the presses, timed from the last
  // press that changed it.
  bool changed = false;
  GlyphPanel::Press last;
  while (waitingCount_ > 0) {
    // A touch lands on the menu that the panel shows, so it waits while
    // presses before it have changed the menu, until the panel shows it.
    if (changed && waiting_[waitingAt_].touch) {
      break;
    }
    const Waiting oldest = PopWaiting();
    switch (menu_.Take(oldest)) {
      case BookMenu::Took::kNothing:
        break;
      case BookMenu::Took::kChanged:
        changed = true;
        last = oldest.press;
        break;
      case BookMenu::Took::kClosed:
        // The press that closed the menu requests the page again, and the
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
  menu_.ClosePage();
  stream_.SendText("book: the menu is closed");
  // The viewer opens a chosen book, or goes to a chosen entry of the contents.
  // Otherwise the press that closed the menu requests the page shown before the
  // menu again.
  if (asked_ != Asked::kBook && asked_ != Asked::kEntry) {
    asked_ = menuChanged_ ? Asked::kAgain : Asked::kReturn;
  }
}

// What the menu shows, and what choosing in it does (BookMenu::Owner).

BookMenu::Chosen BookViewer::MenuChosen() const noexcept {
  return {.kind = choices_.kind,
          .size = setting_.Size(),
          .sizes = setting_.Steps(),
          .justification = choices_.justification,
          .sleepScreen = sleepScreen_,
          .books = shelf_.Names(),
          .book = shelf_.Book(),
          .entries = contents_.Reading() ? shelf_.Bundle().Book().contents : contents_.Count(),
          .entry = entryShown_ ? *entryShown_ : contents_.Nearest()};
}

bool BookViewer::MenuHasKind(draw::FaceRole kind) const noexcept { return HasRegular(fonts_, kind); }

void BookViewer::MenuChooseSize(std::uint16_t size) noexcept {
  if (size != setting_.Size()) {
    choices_.size = size;
    static_cast<void>(ChooseSetting());
  }
  // What the reader chooses is kept, even over settings that the viewer
  // could not read.
  settingsKnown_ = true;
}

bool BookViewer::MenuChooseKind(draw::FaceRole kind) noexcept {
  const draw::FaceRole was = choices_.kind;
  choices_.kind = kind;
  if (choices_.kind != was && !ChooseSetting()) {
    // The image has no face of that kind to lay out text in: the viewer
    // restores the face setting as it was, and the Text page shows the
    // typeface in force again (BookMenu::Apply()).
    choices_.kind = was;
    static_cast<void>(Choose());
    LogLine line;
    line.Text("book: the fonts image has no ").Text(BookMenu::KindName(kind));
    stream_.SendText(line.View());
    return false;
  }
  settingsKnown_ = true;
  return true;
}

void BookViewer::MenuChooseJustification(layout::Justification justification) noexcept {
  // The settings keep the alignment that the reader chooses, in place of
  // their own, even where Justify() chose one.
  settingsKnown_ = true;
  justificationGiven_ = false;
  if (justification != choices_.justification) {
    // Where lines break is the same however they are justified.
    choices_.justification = justification;
    static_cast<void>(Choose());
    finder_.Forget();
    ForgetShown();
    menuChanged_ = true;
    LogLine line;
    line.Text("book: lines justified: ").Text(layout::JustificationName(choices_.justification));
    stream_.SendText(line.View());
  }
}

void BookViewer::MenuChooseSleepScreen(SleepScreen screen) noexcept {
  settingsKnown_ = true;
  if (screen != sleepScreen_) {
    sleepScreen_ = screen;
    // Nothing on the page changes, so the viewer saves the choice with the
    // page that it shows again as the menu closes.
    LogLine line;
    line.Text("book: sleep screen chosen: ").Text(SleepScreenName(sleepScreen_));
    stream_.SendText(line.View());
  }
}

void BookViewer::MenuChooseBook(std::size_t index) noexcept {
  settingsKnown_ = true;
  asked_ = Asked::kBook;
  bookAsked_ = index;
}

std::string BookViewer::MenuEntryLabel(std::size_t index) noexcept {
  const std::expected<epub::ContentsEntry, epub::BundleStatus> entry = contents_.Read(index);
  if (!entry) {
    return {};
  }
  std::array<char, MenuDrawer::kLinePartRoom> room{};
  return std::string(contents_.ReadLabel(*entry, room).value_or(std::string_view()));
}

std::size_t BookViewer::MenuEntryDepth(std::size_t index) noexcept {
  return contents_.Read(index).value_or(epub::ContentsEntry{}).depth;
}

bool BookViewer::MenuChooseEntry(std::size_t index) noexcept {
  LogLine line;
  line.Text("book: entry ").Number(index + 1).Text(" of the contents: ");
  std::expected<epub::ContentsEntry, epub::BundleStatus> entry = contents_.Read(index);
  if (entry && entry->document >= shelf_.Chapters()) {
    // A heading with no page of its own leads to the first page of the entries
    // under it. The viewer looks at the first few of them.
    const std::uint8_t depth = entry->depth;
    for (std::size_t under = index + 1; under <= index + kMostUnderHeading && under < contents_.Count(); ++under) {
      const std::expected<epub::ContentsEntry, epub::BundleStatus> next = contents_.Read(under);
      if (!next) {
        // The viewer logs that it could not read an entry under the heading,
        // as it does for the entry chosen.
        entry = next;
        break;
      }
      if (next->depth <= depth) {
        break;
      }
      if (next->document < shelf_.Chapters()) {
        entry = next;
        break;
      }
    }
  }
  std::array<char, UINT8_MAX> room{};
  const std::expected<std::string_view, epub::BundleStatus> id =
      entry ? contents_.ReadId(*entry, room) : std::unexpected(entry.error());
  if (!id) {
    line.Text("the viewer could not read it (").Text(epub::BundleStatusName(id.error())).Text(")");
    stream_.SendText(line.View());
    return false;
  }
  if (entry->document >= shelf_.Chapters()) {
    line.Text("it leads to no chapter");
    stream_.SendText(line.View());
    return false;
  }
  line.Text("chapter ").Number(entry->document + 1).Text(id->empty() ? "" : ", at an id");
  stream_.SendText(line.View());
  entryChapter_ = entry->document;
  entryId_ = *id;
  asked_ = Asked::kEntry;
  return true;
}

void BookViewer::MenuKeepLight(std::uint8_t position) noexcept {
  // The settings keep where the reader left the light, even over settings
  // that the viewer could not read.
  lightKept_ = position;
  settingsKnown_ = true;
}

bool BookViewer::ChooseSetting() noexcept {
  // Every face held is of the previous size or kind: the panel is at rest, so
  // the viewer releases them.
  fonts_.ReleaseFaces();
  if (!Choose()) {
    return false;
  }
  finder_.Forget();
  ForgetShown();
  menuChanged_ = true;
  LogLine line;
  line.Text("book: laid out in the ")
      .Text(BookMenu::KindName(choices_.kind))
      .Text(" at ")
      .Number(setting_.Size())
      .Text(" px");
  stream_.SendText(line.View());
  return true;
}

void BookViewer::Fail() noexcept {
  shelf_.File().Close();
  state_ = State::kFailed;
}

void BookViewer::PanelFailed() noexcept {
  if (!panelDown_) {
    stream_.SendText("book: the panel failed: the next press starts it again");
  }
  // A press that waited, or one taken while the page was on its way, came
  // while the panel was failing, when the person reading saw nothing happen:
  // it asks for the panel to start again. A tour's request does not.
  if (waitingCount_ > 0 || (asked_ != Asked::kNothing && !pressAsked_.asked)) {
    restartAsked_ = true;
    restartPress_ = {};
  }
  // The menu closes as Back closes it, which requests the page again, laid
  // out again where the menu changed how pages are laid out (CloseMenu()).
  // As Back does, it first passes on what the reader chose on the Text page
  // while the panel refreshed (BookMenu::Apply()). The panel draws nothing
  // now, so the viewer may release the faces of the previous choice.
  if (menu_.IsOpen()) {
    menu_.Apply();
    menu_.Close();
    CloseMenu();
  }
  // What the press that starts the panel again shows: the book or the entry of
  // the contents chosen in the menu, the page laid out again, or otherwise the
  // page again, as closing the menu shows it. A second failure before the panel
  // starts again keeps what the first decided.
  const Asked after =
      asked_ == Asked::kBook || asked_ == Asked::kEntry || asked_ == Asked::kAgain ? asked_ : Asked::kReturn;
  if (!panelDown_ || after != Asked::kReturn) {
    afterRestart_ = after;
  }
  panelDown_ = true;
  asked_ = Asked::kNothing;
  pressAsked_ = {};
  waitingAt_ = 0;
  waitingCount_ = 0;
  tourAsk_ = Asked::kNothing;
  drawnAhead_ = DrawnAhead::kNone;
  ahead_.written = false;
  importNoteOn_ = false;
  menuShown_ = false;
  if (phase_ == Phase::kImporting) {
    // The import continues, and the page it leads to fails to show at once.
    return;
  }
  legs_ = 0;
  flight_ = Asked::kNothing;
  press_ = {};
  asShown_ = false;
  needsShow_ = false;
  phase_ = Phase::kIdle;
}

void BookViewer::StartPanelAgain() noexcept {
  if (sleepAsked_) {
    // The panel stopped its controller when it failed, so the device can
    // sleep as it is.
    SaveWhereLeft();
    DropImportAhead();
    stream_.SendText("book: the panel is down: the device sleeps without it");
    state_ = State::kAsleep;
    return;
  }
  if (!restartAsked_) {
    // The place of the page shown is saved when it is due, as at any other time.
    if (shelf_.PlaceKept() && clock_.NowUs() >= saveAtUs_) {
      SaveWhereLeft();
    }
    return;
  }
  restartAsked_ = false;
  if (!panel_.StartAgain()) {
    stream_.SendText("book: the panel did not start again: the next press tries again");
    return;
  }
  panelDown_ = false;
  stream_.SendText("book: the panel started again");
  asked_ = afterRestart_;
  pressAsked_ = restartPress_;
  afterRestart_ = Asked::kReturn;
  restartPress_ = {};
}

}  // namespace bn::reader
