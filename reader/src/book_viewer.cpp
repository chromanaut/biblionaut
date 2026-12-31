#include "reader/book_viewer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "books/book_notes.h"
#include "books/contents_places.h"
#include "books/trace_ids.h"
#include "books/work_policy.h"
#include "core/log_line.h"
#include "core/storage.h"
#include "core/trace.h"
#include "core/work_slice.h"
#include "draw/font.h"
#include "epub/import_reason.h"
#include "hyphenation/built_in.h"
#include "layout/chapter_hyphenators.h"
#include "layout/hyphenator.h"
#include "layout/reading_choices.h"
#include "settings/reader_settings.h"

namespace bn::reader {

namespace {

using layout::ChapterPlace;

// The viewer passes the labels that MenuContents reads to the menu's drawer,
// which ends a label that the room cut short with an ellipsis.
static_assert(MenuContents::kMostLabelBytes == ui::MenuDrawer::kLinePartRoom,
              "MenuContents must read as much of a label as the menu's drawer asks for");

// The reason that a chapter's record states, as the importer defines it: kNone
// for a number that names no reason.
epub::ImportReason ReasonOf(std::uint8_t reason) noexcept {
  return reason < epub::kImportReasons ? static_cast<epub::ImportReason>(reason) : epub::ImportReason::kNone;
}

}  // namespace

BookViewer::BookViewer(ui::Desk& desk, BookShelf& shelf, SettingsSession& settings, core::Clock& clock,
                       core::Storage& storage, core::TraceStream& stream, std::string_view defaultLanguage,
                       std::uint16_t margin, const epub::MemoryBudget& budget)
    : desk_(desk),
      display_(desk.display),
      clock_(clock),
      storage_(storage),
      stream_(stream),
      defaultLanguage_(defaultLanguage),
      defaultMargin_(margin),
      settings_(settings),
      fonts_(desk.fonts),
      measure_(desk.measure),
      setting_(desk.setting),
      shelf_(shelf),
      finder_(clock, stream, fonts_, measure_, setting_, choices_, defaultLanguage),
      panel_(desk.panel),
      drawer_(clock, stream, setting_, measure_),
      menuDrawer_(desk.drawer),
      importer_(storage, clock, stream, shelf_, budget, &chrome_.Progress()) {
  choices_.justification = layout::Justification::kRagged;
  choices_.pageMargin = margin;
  settings_.Device().ListenForClockChanges(this);
}

BookViewer::~BookViewer() { settings_.Device().ListenForClockChanges(nullptr); }

void BookViewer::Start() noexcept {
  if (state_ != State::kNotStarted) {
    return;
  }
  // The hyphenators before the panel, which frees and allocates its memory
  // around an import on a device without PSRAM (reader/page_memory.h): a block
  // between the two would split the memory that it frees.
  const std::span<const hyphenation::Patterns> tables = hyphenation::BuiltIn();
  hyphenators_.reset(new (std::nothrow) layout::Hyphenator[tables.size()]);
  hyphenatorCount_ = hyphenators_ ? tables.size() : 0;
  for (std::size_t i = 0; i < hyphenatorCount_; ++i) {
    if (hyphenators_[i].Open(tables[i].table) != layout::HyphenStatus::kOk) {
      stream_.SendText("book: the viewer cannot open a built-in hyphenation table.");
    }
  }
  if (!desk_.Start(stream_, "book")) {
    Fail();
    return;
  }
  if (CardBlocked()) {
    // The warning needs only the panel and the firmware fonts.
    state_ = State::kReady;
    return;
  }
  diagnostics_.SampleMemory("before_allocate");
  if (!memory_.Allocate(panel_, finder_, drawer_, {hyphenators_.get(), hyphenatorCount_}, storage_, clock_, kPictures,
                        std::max<std::uint32_t>(display_.Levels(), 2), shelf_.Workspace())) {
    diagnostics_.SampleMemory("allocate_failed");
    stream_.SendText("book: the viewer cannot allocate the memory to set the text");
    Fail();
    return;
  }

#ifdef BN_PICTURE_JOBS
  if (jobs_) {
    memory_.Pictures().UseJobs(*jobs_);
  }
#endif
  diagnostics_.SampleMemory("allocated");
  defaultMargin_ = std::min(defaultMargin_, MostMargin(panel_.PageWidth(), panel_.PageHeight()));
  StartCard();
}

void BookViewer::StartCard() noexcept {
  choices_.kind = draw::FaceRole::kSerif;
  choices_.size = kFirstSize;
  choices_.pageMargin = defaultMargin_;
  if (!tour_.On()) {
    settings_.Read();
    if (auto* clock = settings_.Device().Clock()) {
      if (const auto local = clock->Read()) {
        stats_.StartCalendar(*local, clock_.NowUs());
      }
    }
  }
  if (!ChooseKept()) {
    stream_.SendText("book: the fonts image has no regular serif or sans face.");
    Fail();
    return;
  }
  state_ = State::kReady;
}

void BookViewer::RetryCard() noexcept {
  // A failed library listing can interrupt a book. Its return request and
  // file handles belong to the previous card, even if the same names recur.
  asked_ = Asked::kNothing;
  pressAsked_ = {};
  displayed_.ForgetCard();
  page_ = BookPage::None(page_.Chapter());
  progress_.ForgetCard();
  stats_ = {};
  finder_.Close();
  contents_.Forget();
  memory_.Pictures().NoBook();
  if (auto* shaper = measure_.Shaper()) {
    shaper->OpenBook({});
  }
  shelf_.ForgetCard();
  settings_.ForgetCard();
  LookForCard();
  ReclaimDesk();
  StartCard();
}

bool BookViewer::ChooseKept() noexcept {
  settings_.ApplyText(choices_, MostMargin(panel_.PageWidth(), panel_.PageHeight()));
  choices_.family = setting_.Catalog().Preferred(choices_.kind, settings_.SavedFamily()).number;
  if (!Choose()) {
    choices_.family = 0;
    choices_.kind = choices_.kind == draw::FaceRole::kSerif ? draw::FaceRole::kSans : draw::FaceRole::kSerif;
    if (!Choose()) {
      return false;
    }
  }
  return true;
}

void BookViewer::SaveWhereLeft(bool force) noexcept {
  if (!tour_.On() && state_ != State::kNotStarted) {
    BN_TRACE_PROFILE_SCOPE(kSpanViewerSave);
    progress_.Save(setting_, choices_);
    shelf_.SaveStats(stats_, force);
  }
}

bool BookViewer::SaveWhenDue(std::uint64_t now) noexcept {
  // Nothing else writes to the card while the importer commits a chapter.
  if (progress_.Due(now) && !tour_.On() && (recovery_.Down() || !display_.Busy()) && !importer_.Committing()) {
    SaveWhereLeft(false);
    return true;
  }
  return false;
}

bool BookViewer::Choose() noexcept {
  // Pages laid out with other choices have other places.
  preparation_.LeaveCount();
  const std::int32_t full = panel_.PageHeight() - (2 * Margin());
  choices_.pageWidth = static_cast<std::uint16_t>(std::max<std::int32_t>(panel_.PageWidth() - (2 * Margin()), 1));
  choices_.pageHeight = static_cast<std::uint16_t>(std::max<std::int32_t>(full, 1));
  if (!setting_.Choose(choices_)) {
    return false;
  }
  const std::int32_t room = chrome_.TakeRoom(full, panel_.PageHeight());
  choices_.pageHeight = static_cast<std::uint16_t>(std::max<std::int32_t>(full - (2 * room), 1));
  return setting_.Choose(choices_);
}

bool BookViewer::RetrySettings() noexcept {
  if (tour_.On() || settings_.Known() || !settings_.Read()) {
    return false;
  }
  // The panel is at rest. Release the startup faces before selecting the
  // saved typeface or the fallback that worked at startup.
  fonts_.ReleaseFaces();
  (void)ChooseKept();
  finder_.Forget();
  return true;
}

void BookViewer::OpenBook(std::string_view name, bool fastSelection) noexcept {
  if (background_.InChapter()) {
    stream_.SendText("book: another book abandons the import ahead");
  }
  DropImportAhead();
  if (state_ != State::kReady) {
    return;
  }
  // The shelf opens the other book's bundle, in place of opening this one's
  // again.
  background_.HandOver();
  route_.ForgetHistory();
  contents_.Forget();
  if (!tour_.On() && !shelf_.Name().empty()) {
    shelf_.SaveStats(stats_, true);
  }
  stats_.CloseBook(clock_.NowUs());
  displayed_.OpeningBook();
  footnotes_.clear();
  fastSelectionPending_ = fastSelection;
  route_.Clear();
  preparation_.LeaveBook();
  memory_.Pictures().NoBook();
  diagnostics_.SampleMemory("open_book");
  diagnostics_.NewBook();
  finder_.Close();
  page_ = BookPage::None(page_.Chapter());
  needsShow_ = false;
  BeginTimes();
  madeBook_ = false;
  if (const std::string_view why = shelf_.BeginOpen(name); !why.empty()) {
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

void BookViewer::BookOpened(std::uint64_t until) noexcept {
  auto* shaper = measure_.Shaper();
  const bool continuing = shaper != nullptr && shaper->Opening();
  if (!continuing && !shelf_.Opened()) {
    if (shelf_.ToBeMade() == BookShelf::Remake::kNo) {
      NotOpenedNote(NotOpened::kUnreadable, epub::BundleStatusName(shelf_.Bundle().Status()));
    } else if (!madeBook_) {
      BeginMaking();
    } else {
      NotOpenedNote(NotOpened::kNotPrepared, "the viewer cannot open the bundle it made");
    }
    return;
  }
  if (shaper) {
    if (!continuing) {
      shaper->OpenBook(shelf_.EpubPath());
    }
    if (shaper->Opening() && core::RunSlice({clock_, until}, true, [shaper] { return shaper->StepOpen(); })) {
      return;
    }
  }
  memory_.Pictures().Book(shelf_.Bundle(), shelf_.EpubPath());
  // Closes the file of saved places, if it is open, before the statistics open
  // theirs.
  chrome_.ForgetTitles();
  if (!tour_.On()) {
    stats_.OpenBook(shelf_.Name(), shelf_.Bundle().Book());
    shelf_.ReadStats(stats_);
  }
  background_.BookOpened();
  chrome_.BookOpened();
  estimatedAhead_ = false;
  BeginAttempts();
  // The kind of face that most of the book's text is in decides which of the
  // image's kinds a run is laid out in, so the viewer chooses the faces again.
  choices_.body = layout::BodyClassOf(shelf_.Bundle().Totals());
  fonts_.ReleaseFaces();
  static_cast<void>(Choose());
  finder_.Book(shelf_.Bundle(), shelf_.File(), shelf_.Language());
  finder_.Forget();
  core::LogLine line;
  line.Text("book: ")
      .Text(shelf_.Name())
      .Text(": ")
      .Count(shelf_.Chapters(), " chapter", " chapters")
      .Text(", its body ")
      .Text(layout::BodyClassName(choices_.body))
      .Text("; laid out in the ")
      .Text(FaceKindName(choices_.kind))
      .Text(" at ")
      .Number(setting_.Size())
      .Text(" px");
  stream_.SendText(line.View());
  if (!tour_.On() && shelf_.ReadPlace()) {
    finder_.GoWhereLeft(shelf_.Left());
    fromWhereLeft_ = true;
    phase_ = Phase::kSeeking;
    return;
  }
  Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
}

void BookViewer::OnInput(const core::InputEvent& event) noexcept {
  if (state_ != State::kReady || sleep_.Requested()) {
    input_.CancelEdge();
    return;
  }
  const auto edge = input_.FollowEdge(event);
  if (edge.press) {
    AddWaiting(*edge.press);
  }
  if (edge.consumed) {
    return;
  }
  const auto gesture = input_.FollowMenu(event, menu_.Gestures());
  if (!gesture) {
    if (event.kind == core::InputEventKind::kTouch) {
      restSinceUs_ = clock_.NowUs();
      menu_.NoteTouch();
    }
    return;
  }
  // A page of controls in the menu takes each event as it comes, once the panel
  // has shown the page and no press waits, so that a slider follows a finger
  // while the panel refreshes.
  // A tap resolved on lift is already complete. Queue it like a swipe
  // so it cannot start a drag that would wait forever for another lift.
  if (menu_.TakesEvents() && phase_ == Phase::kMenu && input_.Empty() && !recovery_.Down() &&
      gesture->event.kind == event.kind) {
    restSinceUs_ = clock_.NowUs();
    menu_.TakeEvent(event);
    return;
  }
  const bool touch = event.kind == core::InputEventKind::kTouch;
  if (touch || (event.kind == core::InputEventKind::kBezelTap && !menu_.IsOpen())) {
    menu_.NoteTouch();
  }
  if (const auto press = input_.Read(gesture->event, !recovery_.Down() && !menu_.IsOpen(), gesture->swipe)) {
    AddWaiting(*press);
  } else if (touch) {
    // A possible swipe delays an import from the moment the finger lands.
    restSinceUs_ = clock_.NowUs();
  }
}

void BookViewer::AddWaiting(const ui::ScreenPress& waiting) noexcept {
  if (recovery_.Down()) {
    // Whatever the press was for, the person reading cannot see it done: it
    // starts the panel again (StartPanelAgain()). So does a touch on the top
    // edge of a page whose finger lifts or swipes after the panel failed.
    recovery_.Request(waiting.press);
    return;
  }
  // The viewer imports nothing ahead until no press has come for a while.
  restSinceUs_ = clock_.NowUs();
  if (!input_.Push(waiting)) {
    core::LogLine line;
    line.Text("book: the viewer drops a press: ").Number(kMostWaiting).Text(" presses already wait");
    stream_.SendText(line.View());
    return;
  }
  TakeWaiting();
}

BookViewer::Asked BookViewer::AskedOf(ui::Action action) noexcept {
  switch (action) {
    case ui::Action::kNext:
      return Asked::kNextPage;
    case ui::Action::kPrevious:
      return Asked::kPreviousPage;
    case ui::Action::kNextChapter:
      return Asked::kNextChapter;
    case ui::Action::kPreviousChapter:
      return Asked::kPreviousChapter;
    case ui::Action::kSelect:
    case ui::Action::kMenu:
      return Asked::kMenu;
    case ui::Action::kNone:
    case ui::Action::kBack:
      // Only the menu and footnotes take Back.
      break;
  }
  return Asked::kNothing;
}

std::string_view BookViewer::IdOf(Asked asked) const noexcept {
  return asked == Asked::kEntry ? std::string_view(entryAsked_.id) : std::string_view();
}

void BookViewer::TakeWaiting() noexcept {
  // A footnote takes presses once the panel has shown it.
  if (!previews_.empty()) {
    return;
  }
  // The menu handles its own presses (TakeMenuPresses()).
  while (asked_ == Asked::kNothing && !input_.Empty() && !menu_.IsOpen()) {
    // After Back, keep the tap until we know when the page appeared.
    if (input_.WaitingForPage() && input_.TouchNext()) {
      return;
    }
    if (input_.DiscardEarlyTap()) {
      continue;
    }
    const ui::ScreenPress oldest = input_.PopForPage(stream_, "book");
    asked_ = AskedOf(oldest.action);
    if (asked_ == Asked::kMenu && oldest.swipe == ui::Swipe::kDown) {
      input_.SwipedTo(ui::ScreenInput::Destination::kList);
    }
    if (asked_ != Asked::kNothing) {
      pressAsked_ = oldest.press;
      stats_.Pause(pressAsked_.atUs);
    }
  }
}

bool BookViewer::TakeAsked() noexcept {
  Asked asked = asked_;
  if (asked == Asked::kNothing) {
    return false;
  }
  // Even before the book's first page reaches the panel, a request that
  // leads nowhere needs the last page skipped. Leave the press waiting
  // until there is room to remember its goal. TakeOver handles reversals
  // before we get here, since they need no new leg.
  if (phase_ == Phase::kIdle) {
    route_.Clear();
  } else if (route_.Full()) {
    return false;
  }
  asked_ = Asked::kNothing;
  // Its press requested the page it leads to, if any.
  press_ = pressAsked_;
  pressAsked_ = {};
  // What the viewer drew ahead is the page after the one shown. The viewer
  // uses it if that is what the press requested, and discards it otherwise.
  preparation_.CancelLoad(asked == Asked::kNextPage || asked == Asked::kPreviousPage);
  const DrawnAhead drawn = preparation_.Take();
  // The viewer abandons a page whose pictures it is making, or whose rows the
  // panel is writing, for a book.
  const bool writing = panel_.Writing() || phase_ == Phase::kPicturing;
  if (asked == Asked::kMenu) {
    OpenMenu();
    return true;
  }
  if (asked == Asked::kBook) {
    if (writing) {
      panel_.GiveUp();
    }
    SaveWhereLeft();
    tour_.AskForBook();
    return true;
  }
  if (!page_.Exists() && (asked == Asked::kAgain || asked == Asked::kReturn)) {
    // The selected book failed to open. A new card can name another book.
    LookForCard();
    const std::optional<std::string_view> saved =
        RetrySettings() ? shelf_.FindBook(settings_.SavedBook()) : std::nullopt;
    OpenBook(saved.value_or(std::string_view(shelf_.Name())));
    return true;
  }
  if (CanChangeBody(asked)) {
    SetBodyClass(layout::BodyClassOf(shelf_.Bundle().Totals()));
    if (asked == Asked::kReturn && setting_.Choices().body != choices_.body) {
      asked = Asked::kAgain;
    }
  }
  const Leg* leg =
      page_.Exists() ? route_.Append(asked, CurrentPage(), entryAsked_.chapter, !entryAsked_.id.empty()) : nullptr;
  if (leg == nullptr) {
    tour_.MoveOn();
    return false;
  }
  BeginPage(*leg, drawn);
  return true;
}

void BookViewer::BeginPage(const Leg& leg, DrawnAhead drawn) noexcept {
  const Goal goal = CountedGoal(leg);
  const Asked asked = leg.asked;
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
  asShown_ = leg.asShown;
  // The finder may have laid out the page after or the page before ahead; the
  // viewer draws only the page after ahead.
  if ((asked == Asked::kNextPage || asked == Asked::kPreviousPage) && finder_.CanTakeAhead(goal)) {
    BeginAttempts();
    const PageFinder::Found found = finder_.TakeAhead(goal);
    if (asked == Asked::kNextPage && found == PageFinder::Found::kPage && drawn != DrawnAhead::kNone) {
      TakeDrawnAhead(drawn);
      return;
    }
    Looked(found);
    return;
  }
  if (asked == Asked::kEntry && !entryAsked_.id.empty()) {
    auto& bundle = shelf_.Bundle();
    if (const std::expected<epub::BundleChapter, epub::BundleStatus> record = bundle.ReadChapter(goal.chapter);
        record && record->blocks != 0) {
      ContentsPlaces hints(storage_, shelf_, false);
      if (!hints.More(entryAsked_.entry)) {
        if (const auto place = hints.Place(ContentsPlaces::Key(bundle, goal.chapter, *record), record->blocks)) {
          Goal resolved = goal;
          resolved.place = *place;
          Go(resolved, {});
          return;
        }
      }
    }
  }
  Go(goal, IdOf(asked));
}

void BookViewer::BeginTimes() noexcept {
  times_ = {};
  finder_.ForgetCameAhead();
}

bool BookViewer::TakeOver() noexcept {
  if (auto* shaper = measure_.Shaper(); shaper && shaper->Opening()) {
    return false;
  }
  using Progress = PageRoute::Progress;
  using Decision = PageRoute::Decision;
  const Progress progress = phase_ == Phase::kPicturing || phase_ == Phase::kShowing ? Progress::kDrawn
                            : phase_ == Phase::kSeeking || phase_ == Phase::kPaging  ? Progress::kFinding
                                                                                     : Progress::kDrawing;
  switch (route_.Pending(asked_, progress, displayed_.CanReturn(shelf_.Book()))) {
    case Decision::kWait:
      return false;
    case Decision::kAdvance:
      return TakeAsked();
    case Decision::kReverse:
      break;
  }
  preparation_.CancelLoad();
  asked_ = Asked::kNothing;
  // Where the viewer skipped pages on the way, the press returns the viewer
  // to the last of them, and the viewer times that page from this press.
  press_ = pressAsked_;
  pressAsked_ = {};
  if (const Leg* leg = route_.Back()) {
    stream_.SendText(
        "book: a press the other way abandons the pending page, and the viewer returns to the last page skipped");
    BeginPage(*leg, DrawnAhead::kNone);
    return true;
  }
  BackToShown();
  // The page that stays is the one whose line the viewer logged last.
  stream_.SendText("book: a press the other way abandons the pending page");
  // If the panel shows an import's note or the menu in place of that page, as
  // after the viewer imported a chapter for the pending page, the viewer
  // shows the page again.
  if (displayed_.Covered() && !sleep_.Requested()) {
    ShowShownAgain();
  }
  return true;
}

void BookViewer::BackToShown() noexcept {
  // None of it is on the panel. The list may hold some of it, and the pictures
  // of the page shown are no longer there to draw.
  panel_.GiveUp();
  memory_.Pictures().Clear();
  preparation_.AbandonList();
  SetBodyClass(displayedBody_);
  AcceptBodyClass();
  page_ = displayed_.Page();
  needsShow_ = false;
  finder_.ForgetPage();
  press_ = {};
  route_.Clear();
  phase_ = Phase::kIdle;
  if (displayed_.Visible()) {
    stats_.Resume(clock_.NowUs());
  }
}

// ---- The pages shown, for the page before ----

void BookViewer::RememberShown() noexcept {
  // A note is not a page of its chapter.
  if (!page_.HasText()) {
    return;
  }
  // The finder knows the chapter's end while the chapter is open, which it is
  // when its page has just been shown. Without PSRAM, the finder closes the
  // chapter while the viewer imports ahead, and the viewer keeps that end.
  const bool endsChapter =
      finder_.HasOpen(page_.Chapter())
          ? page_.Next() == finder_.End() && finder_.OpenRecord().state == epub::ChapterState::kWhole
          : ImportingAhead() && background_.From(page_.Chapter()) && page_.Next() == aheadEnd_;
  route_.Remember(page_.Chapter(), page_.Layout(), endsChapter);
  preparation_.Remember(page_.Chapter(), page_.Layout());
}

void BookViewer::ShowShownAgain() noexcept {
  // The panel shows the note that a chapter is being prepared, or the menu, so
  // the viewer draws and shows the current page again.
  BeginTimes();
  asShown_ = false;
  if (displayed_.Page().Note() != Note::kNone) {
    DrawAndShowNote();
    return;
  }
  Go(ShownAgain());
}

BookViewer::Goal BookViewer::ShownAgain() const noexcept { return PageRoute::ReturnTo(CurrentPage(), menuChanged_); }

// ---- What the viewer does ahead of a press ----

BookViewer::RestWork BookViewer::NextRestWork(Goal& before, bool busy) const noexcept {
  const RestWork page = NextPageWork(before);
  if (page != RestWork::kNone) {
    return page;
  }
  if (ImportAheadWanted(clock_.NowUs(), busy)) {
    return RestWork::kImport;
  }
  return !busy && tour_.Waiting() ? RestWork::kTour : RestWork::kNone;
}

BookViewer::RestWork BookViewer::NextPageWork(Goal& before) const noexcept {
  if (AheadWanted()) {
    return RestWork::kLayOutAfter;
  }
  if (DrawAheadWanted()) {
    return RestWork::kDrawAfter;
  }
  if (preparation_.Saving()) {
    return RestWork::kSaveCount;
  }
  if (CountWanted()) {
    return RestWork::kCount;
  }
  if (NextChapterWanted()) {
    return RestWork::kFindNextChapter;
  }
  if (BeforeWanted(before)) {
    return RestWork::kLayOutBefore;
  }
  return RestWork::kNone;
}

// ---- Laying out the page after the one shown ahead ----

bool BookViewer::AheadWanted() const noexcept {
  // After a note comes another chapter, which the finder does not look for
  // ahead.
  if (!previews_.empty() || !finder_.CanSetAhead(page_.Chapter()) || !page_.HasText() || needsShow_ ||
      sleep_.Requested() || (asked_ != Asked::kNothing && asked_ != Asked::kNextPage)) {
    return false;
  }
  switch (phase_) {
    case Phase::kIdle:
      return true;
    case Phase::kShowing:
      // The finder releases faces only once the panel has released the page
      // shown, which the panel may draw from them until then.
      return (layoutDuringRefresh_ == nullptr || layoutDuringRefresh_()) &&
             (finder_.SettingAhead() || fonts_.Held() <= kKeptFaces);
    case Phase::kOpeningBook:
    case Phase::kSeeking:
    case Phase::kPaging:
    case Phase::kNoteRange:
    case Phase::kDrawing:
    case Phase::kPicturing:
    case Phase::kFootnote:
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
  return drawAhead_ && phase_ == Phase::kIdle && asked_ == Asked::kNothing && page_.HasText() && !needsShow_ &&
         !sleep_.Requested() && preparation_.NeedsDrawing(page_.Chapter(), page_.Next());
}

// ---- Laying out the page before the one shown ahead ----

bool BookViewer::BeforeWanted(Goal& goal) const noexcept {
  // Only where the viewer draws the page after ahead: NextPageWork() asks
  // for the page before once the page after is laid out, drawn and written.
  // The finder releases no face that the page after was drawn in: where more
  // faces are held than it keeps, the finder lays out the page before at the
  // press.
  if (!drawAhead_ || phase_ != Phase::kIdle || asked_ != Asked::kNothing || !input_.Empty() || !page_.HasText() ||
      needsShow_ || sleep_.Requested() || fonts_.Held() > kKeptFaces) {
    return false;
  }
  // The finder lays it out only in the open chapter: not the last page of the
  // chapter before, nor any page once the next chapter is open for the page
  // after.
  goal = CountedGoal(route_.Previous(CurrentPage()));
  return finder_.CanSetBefore(goal);
}

// ---- Finding the first page of the next chapter ahead ----

bool BookViewer::NextChapterWanted() const noexcept {
  // Only where the viewer draws the page after ahead, as for the page before.
  // The finder closes the chapter shown for it, so NextPageWork() asks for it
  // only once the chapter's pages are counted.
  return drawAhead_ && phase_ == Phase::kIdle && asked_ == Asked::kNothing && input_.Empty() && page_.HasText() &&
         !needsShow_ && !sleep_.Requested() && finder_.CanFindNext(page_.Chapter());
}

// ---- Counting the chapter's pages ----

bool BookViewer::LoadCountStep(std::size_t chapter, const layout::ChapterPage& page) noexcept {
  if (tour_.On() || !drawAhead_ || chrome_.Room() == 0 || sleep_.Requested() || !preparation_.NeedsLoad(chapter)) {
    return false;
  }
  BN_TRACE_PROFILE_SCOPE(kSpanViewerLoadCount);
  preparation_.LoadStep(shelf_, chapter, page);
  return true;
}

BookViewer::Goal BookViewer::CountedGoal(const Leg& leg) const noexcept {
  // Up shows a page as it was shown, and a page tried in other faces has no
  // count.
  if (leg.asShown || setting_.Choices().body != choices_.body) {
    return leg.goal;
  }
  return preparation_.CountedGoal(leg.goal, false).value_or(leg.goal);
}

bool BookViewer::AlignStep(std::uint64_t until) noexcept {
  if (tour_.On() || !drawAhead_ || chrome_.Room() == 0 || sleep_.Requested() || asShown_ ||
      setting_.Choices().body != choices_.body) {
    return false;
  }
  switch (preparation_.AlignStep(shelf_, finder_.Wanted(), fromWhereLeft_, until)) {
    case PagePreparation::Aligning::kMore:
      return true;
    case PagePreparation::Aligning::kRedirected:
      phase_ = Phase::kSeeking;
      return true;
    case PagePreparation::Aligning::kDone:
      break;
  }
  return false;
}

void BookViewer::SaveCountStep() noexcept {
  BN_TRACE_PROFILE_SCOPE(kSpanViewerSaveCount);
  preparation_.SaveStep();
}

bool BookViewer::CountWanted() const noexcept {
  // Only for the line below a page, and where the viewer draws the page after
  // ahead: NextPageWork() asks for the count once that page is laid out,
  // drawn and written, as for the page before.
  if (chrome_.Room() == 0 || !drawAhead_ || phase_ != Phase::kIdle || asked_ != Asked::kNothing || !input_.Empty() ||
      !page_.HasText() || needsShow_ || sleep_.Requested()) {
    return false;
  }
  return preparation_.CanCount(page_.Chapter(), page_.Next(), kCountPerPageUs);
}

void BookViewer::DrawAheadStep(std::uint64_t until) noexcept {
  const std::size_t chapter = finder_.AheadChapter();
  // The first page of the next chapter shows its number in that chapter, where
  // that count can be on the card. Loading it drops the count of the chapter
  // shown, which the viewer then loads again for a press the other way. Without
  // a key there is no count on the card, of either chapter.
  if (chapter != page_.Chapter() && preparation_.NeedsLoad(chapter) && finder_.CountKey(chapter) &&
      LoadCountStep(chapter, finder_.AheadPage())) {
    return;
  }
  BN_TRACE_PROFILE_SCOPE(kSpanViewerDrawAhead);
  const auto draw = [this, chapter](bool begin) {
    if (begin) {
      estimatedAhead_ = chrome_.Room() != 0 && shelf_.Bundle().Totals().notImported != 0;
      BeginDrawing(chapter, finder_.AheadPage().first);
    }
    return DrawStep(chapter, finder_.AheadPage());
  };
  if (!preparation_.DrawStep(until, memory_.Pictures(), panel_, display_, draw)) {
    PanelFailed();
  }
}

void BookViewer::TakeDrawnAhead(DrawnAhead drawn) noexcept {
  page_ = BookPage::OfText(finder_.Chapter(), finder_.Page());
  times_.ahead = preparation_.Work();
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
  if (memory_.Pictures().Any()) {
    SayPictures();
  }
  ShowDrawn();
}

bool BookViewer::WorkWaiting() const noexcept { return HasWork(false); }

bool BookViewer::HasWork(bool includeWaiting) const noexcept {
  if (state_ != State::kReady) {
    return false;
  }
  if (recovery_.Down() && phase_ == Phase::kIdle) {
    return recovery_.Requested() || sleep_.Requested();
  }
  switch (phase_) {
    case Phase::kIdle: {
      if (asked_ != Asked::kNothing || !input_.Empty() || background_.HoldsBundle()) {
        return true;
      }
      Goal before;
      const RestWork work = NextRestWork(before, display_.Busy());
      if (work == RestWork::kImport) {
        return includeWaiting || !importer_.JobWillWake();
      }
      if (work == RestWork::kDrawAfter) {
        return (includeWaiting || !memory_.PictureJobWillWake()) && preparation_.DrawReady(panel_, display_);
      }
      return work != RestWork::kNone;
    }
    case Phase::kOpeningBook:
    case Phase::kSeeking:
    case Phase::kPaging:
    case Phase::kNoteRange:
    case Phase::kDrawing:
      return true;
    case Phase::kPicturing:
      return includeWaiting || !memory_.PictureJobWillWake();
    case Phase::kImporting:
      return includeWaiting || !importer_.JobWillWake() || panel_.WorkWaiting();
    case Phase::kShowing:
      return panel_.WorkWaiting() || AheadWanted();
    case Phase::kFootnote:
      return !input_.Empty() || sleep_.Requested() || preparation_.Saving();
    case Phase::kMenu:
      // The presses that wait go to the menu once the panel has finished showing
      // it (Tick()). Until then they leave the turns nothing to do, and the end
      // of the refresh ends the loop's pause (hw::WaitForTurn()).
      return panel_.WorkWaiting() || contents_.Reading() ||
             (menuShown_ && (!input_.Empty() || menu_.RedrawDue() || preparation_.Saving()));
    case Phase::kSleepScreen:
      // Finding and making the cover, and the panel's strips of the screen.
      // While the panel refreshes, the end of the refresh ends the loop's
      // pause.
      return preparation_.Saving() || ((includeWaiting || !memory_.PictureJobWillWake()) && sleep_.WorkWaiting());
  }
  return false;
}

bool BookViewer::Idle() const noexcept {
  if (state_ == State::kFailed || state_ == State::kAsleep) {
    return true;  // Nothing will ever be done.
  }
  if (state_ != State::kReady || recovery_.Down() || sleep_.Requested() || needsShow_ || display_.Busy() ||
      display_.WaitingForTurn() || !panel_.Idle() || HasWork(true)) {
    return false;
  }
  // A page or a note, or the menu once it is shown.
  const bool waits = phase_ == Phase::kIdle || phase_ == Phase::kFootnote || (phase_ == Phase::kMenu && menuShown_);
  if (!waits) {
    return false;
  }
  // WorkWaiting covers runnable work. The panel is at rest here, so no
  // drawing can still be waiting on it. A deferred save prevents light
  // sleep even before its deadline. An import still in its delay does not.
  return !tour_.Waiting() && !progress_.Pending();
}

void BookViewer::Tick() noexcept {
  if (state_ != State::kReady) {
    return;
  }
  const std::uint64_t now = clock_.NowUs();
  const std::uint64_t until = WorkPolicy::Foreground(now);
  // Keep the panel's power-off deadline running even if the queued turn
  // takes us into a long chapter import or picture decode.
  if (display_.WaitingForTurn()) {
    // Opposite presses can cancel the pending page. Keep power only if
    // another press is waiting or we are still preparing the next page.
    const bool canceled = phase_ == Phase::kIdle && asked_ == Asked::kNothing && input_.Empty();
    if (sleep_.Requested() || canceled || phase_ == Phase::kImporting) {
      display_.Hurry();
    }
    display_.Tick(now);
  }
  // Nothing reads the bundle while the import ahead commits a chapter to it,
  // or while the shelf opens it again after a commit that failed: a press waits
  // for either, which takes a few steps.
  if (background_.HoldsBundle()) {
    TakeWaiting();
    ImportAheadStep(WorkPolicy::Background(now));
    return;
  }
  // With the panel down, the viewer waits for a press; an import continues.
  if (recovery_.Down() && phase_ == Phase::kIdle) {
    StartPanelAgain(now);
    return;
  }
  TakeWaiting();
  // The viewer cancels a chapter's import for sleep, and for a press the other
  // way from a page shown, as it abandons a pending page; any other request
  // waits for the page.
  if (phase_ == Phase::kImporting && !foreground_.Canceled()) {
    if (sleep_.Requested()) {
      stream_.SendText(foreground_.Making() ? "book: sleep cancels the bundle being made"
                                            : "book: sleep cancels the chapter's import");
      route_.Clear();
      GiveUpImport();
      return;
    }
    if (asked_ != Asked::kNothing && displayed_.CanReturn(shelf_.Book()) && route_.Reverses(asked_)) {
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
  const core::Deadline foreground{clock_, until, pendingInput_};
  const auto tickPanel = [this, until](bool hurried) {
    BN_TRACE_PROFILE_SCOPE(kSpanViewerPanel);
    return panel_.Tick(until, hurried);
  };
  switch (phase_) {
    case Phase::kIdle: {
      const bool busy = panel_.Busy(now);
      if (busy && panel_.Failed()) {
        PanelFailed();
        return;
      }
      if (!busy && sleep_.Requested()) {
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
      // A progress save can already have taken a full turn on the card.
      // Return to input before starting optional work.
      if (SaveWhenDue(now)) {
        return;
      }
      Goal before;
      switch (NextRestWork(before, busy)) {
        case RestWork::kLayOutAfter: {
          BN_TRACE_PROFILE_SCOPE(kSpanViewerLayoutAhead);
          finder_.AheadStep(page_.Chapter(), page_.Next(), WorkPolicy::Background(now));
          return;
        }
        case RestWork::kDrawAfter:
          DrawAheadStep(WorkPolicy::Background(now));
          return;
        case RestWork::kSaveCount:
          SaveCountStep();
          return;
        case RestWork::kCount: {
          if (LoadCountStep(page_.Chapter(), page_.Layout())) {
            return;
          }
          BN_TRACE_PROFILE_SCOPE(kSpanViewerCount);
          preparation_.CountStep(page_.Chapter(), page_.Layout(), WorkPolicy::Background(now));
          return;
        }
        case RestWork::kFindNextChapter: {
          BN_TRACE_PROFILE_SCOPE(kSpanViewerLayoutAhead);
          finder_.NextChapterStep(WorkPolicy::Background(now));
          return;
        }
        case RestWork::kLayOutBefore: {
          BN_TRACE_PROFILE_SCOPE(kSpanViewerLayoutBefore);
          finder_.BeforeStep(before, WorkPolicy::Background(now));
          return;
        }
        case RestWork::kImport:
          ImportAheadStep(WorkPolicy::Background(now));
          return;
        case RestWork::kTour:
          // Time the page from this turn as for a button press.
          asked_ = tour_.Take();
          pressAsked_ = {.atUs = clock_.NowUs(), .asked = true};
          return;
        case RestWork::kNone:
          return;
      }
      return;
    }

    case Phase::kOpeningBook: {
      BN_TRACE_PROFILE_SCOPE(kSpanViewerOpen);
      const bool more = core::RunSlice(foreground, true, [this] { return shelf_.OpenStep(); });
      times_.openUs += clock_.NowUs() - now;
      if (!more) {
        BookOpened(until);
      }
      return;
    }

    case Phase::kSeeking: {
      BN_TRACE_PROFILE_SCOPE(kSpanViewerSeek);
      (void)core::RunSlice(foreground, Phase::kSeeking, [this] {
        Looked(finder_.SeekStep());
        return phase_;
      });
      times_.openUs += clock_.NowUs() - now;
      return;
    }

    case Phase::kPaging: {
      if (previews_.empty() && AlignStep(until)) {
        times_.pagedUs += clock_.NowUs() - now;
        return;
      }
      BN_TRACE_PROFILE_SCOPE(kSpanViewerPage);
      const bool more = core::RunSlice(foreground, true, [this] { return finder_.PageStep(); });
      times_.pagedUs += clock_.NowUs() - now;
      if (!more) {
        Looked(finder_.PagingDone());
      }
      return;
    }

    case Phase::kNoteRange: {
      const auto status =
          core::RunSlice(foreground, epub::SegmentStatus::kMore, [this] { return noteRange_.Step(finder_.Reader()); });
      if (status == epub::SegmentStatus::kOk) {
        auto& preview = previews_.back();
        if (noteRange_.Unresolved() && finder_.HasStart(preview.note.chapter)) {
          Looked(finder_.NeedsWhole());
          return;
        }
        preview.end = noteRange_.End();
        preview.blocks = finder_.Reader().Blocks();
        DrawFootnote();
      } else if (status != epub::SegmentStatus::kMore) {
        Looked(finder_.DrawingFailed());
      }
      return;
    }

    case Phase::kDrawing: {
      if (previews_.empty() && LoadCountStep(page_.Chapter(), page_.Layout())) {
        return;
      }
      BN_TRACE_PROFILE_SCOPE(kSpanViewerDraw);
      using Drawing = PagePreparation::Drawing;
      const auto drawing =
          core::RunSlice(foreground, Drawing::kMore, [this] { return DrawStep(page_.Chapter(), page_.Layout()); });
      const std::uint64_t after = clock_.NowUs();
      times_.drawnUs += after - now;
      if (drawing == Drawing::kNotRead) {
        // As where the finder could not read the chapter: once more, and then
        // the page on the panel stays, or a note takes its place.
        Looked(finder_.DrawingFailed());
      } else if (drawing == Drawing::kDone) {
        Drawn();
      }
      return;
    }

    case Phase::kPicturing: {
      BN_TRACE_PROFILE_SCOPE(kSpanViewerPictures);
      const bool more = memory_.Pictures().MakeUntil(until);
      const std::uint64_t after = clock_.NowUs();
      times_.picturedUs += after - now;
      if (!more) {
        SayPictures();
        ShowDrawn();
      }
      return;
    }

    case Phase::kShowing: {
      const bool turn = !sleep_.Requested() && (asked_ == Asked::kNextPage || asked_ == Asked::kPreviousPage);
      if (turn) {
        display_.HurryForTurn();
      }
      switch (tickPanel(!turn && (asked_ != Asked::kNothing || sleep_.Requested()))) {
        case ui::GlyphPanel::Turn::kShown:
          input_.Shown(ui::ScreenInput::Destination::kPage, display_.LastShow().shownAtUs);
          if (!previews_.empty()) {
            phase_ = Phase::kFootnote;
            press_ = {};
          } else {
            Finished();
          }
          return;
        case ui::GlyphPanel::Turn::kFailed:
          PanelFailed();
          return;
        case ui::GlyphPanel::Turn::kWaiting:
          // The panel is busy and has nothing to write now: meanwhile, the
          // finder lays out the page after ahead.
          if (AheadWanted()) {
            const auto start = clock_.NowUs();
            if (start < until) {
              BN_TRACE_PROFILE_SCOPE(kSpanViewerLayoutAhead);
              finder_.AheadStep(page_.Chapter(), page_.Next(), WorkPolicy::Background(start, until));
            }
          }
          return;
        case ui::GlyphPanel::Turn::kIdle:
        case ui::GlyphPanel::Turn::kWorking:
          return;
      }
      return;
    }

    case Phase::kFootnote:
      if (panel_.Busy(now)) {
        if (panel_.Failed()) {
          PanelFailed();
        }
        return;
      }
      if (sleep_.Requested()) {
        BeginSleep();
      } else if (!input_.Empty()) {
        TakeFootnotePress();
      } else if (!SaveWhenDue(now) && preparation_.Saving()) {
        SaveCountStep();
      }
      return;

    case Phase::kMenu: {
      menu_.SyncLight();
      if (!menuShown_) {
        switch (tickPanel(!input_.Empty() || sleep_.Requested() || menu_.Dirty())) {
          case ui::GlyphPanel::Turn::kShown:
            menuShown_ = true;
            input_.Shown(ui::ScreenInput::Destination::kList, display_.LastShow().shownAtUs);
            menu_.PanelShowed();
            return;
          case ui::GlyphPanel::Turn::kFailed:
            PanelFailed();
            return;
          case ui::GlyphPanel::Turn::kWaiting:
            // The panel is busy and has nothing to write now.
            contents_.ReadUntil(until);
            return;
          case ui::GlyphPanel::Turn::kIdle:
          case ui::GlyphPanel::Turn::kWorking:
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
      if (sleep_.Requested()) {
        BeginSleep();
        return;
      }
      if (contents_.Reading()) {
        // A press may open Contents, so every press waits for its entries.
        contents_.ReadUntil(until);
      } else if (!input_.Empty()) {
        TakeMenuPresses();
      } else if (!SaveWhenDue(now)) {
        if (menu_.RedrawDue()) {
          ShowMenu();
        } else if (preparation_.Saving()) {
          SaveCountStep();
        }
      }
      return;
    }

    case Phase::kSleepScreen:
      if (preparation_.Saving()) {
        SaveCountStep();
        return;
      }
      SleepStep(until);
      return;

    case Phase::kImporting:
      // The viewer passes the note that it is importing the chapter to the
      // panel between the import's steps.
      if (importNoteOn_) {
        switch (tickPanel(true)) {
          case ui::GlyphPanel::Turn::kShown:
            importNoteOn_ = false;
            break;
          case ui::GlyphPanel::Turn::kFailed:
            PanelFailed();
            return;
          case ui::GlyphPanel::Turn::kWorking:
            return;
          case ui::GlyphPanel::Turn::kIdle:
          case ui::GlyphPanel::Turn::kWaiting:
            break;
        }
      } else {
        // The panel finishes on its own what it had under way, such as the
        // note's refresh after the viewer freed its memory: this call ticks it.
        static_cast<void>(panel_.Busy(now));
      }
      SaveWhenDue(now);
      BN_TRACE_PROFILE_SCOPE(kSpanViewerImport);
      // While the viewer waits for the panel to have the note, the loop
      // stops, and the panel writes the note in the turns after.
      (void)core::RunSlice(foreground, true, [this] {
        ImportStep();
        return state_ == State::kReady && phase_ == Phase::kImporting && !importer_.WaitingForJob() &&
               (!foreground_.WaitingForRoom() || !panel_.Writing());
      });
      if (state_ != State::kReady) {
        return;
      }
      if (phase_ == Phase::kImporting && foreground_.NoteDue(clock_.NowUs(), kImportNoteAfterUs)) {
        ShowImportNote(false);
      }
      return;
  }
}

void BookViewer::Sleep() noexcept {
  if (state_ == State::kReady) {
    preparation_.CancelLoad();
    stats_.EndPage(clock_.NowUs());
    sleep_.Request();
  }
}

// ---- The screen that the device shows while it sleeps ----

void BookViewer::BeginSleep() noexcept {
  previews_.clear();
  // Sleep abandons an import ahead, and the viewer begins it again after
  // waking. Without PSRAM, the viewer takes back the memory it freed for it,
  // which the screen for sleep may need.
  if (background_.InChapter()) {
    stream_.SendText("book: sleep abandons the import ahead");
  }
  DropImportAhead();
  if (state_ != State::kReady) {
    return;
  }
  diagnostics_.SampleMemory("before_sleep");
  // Where the book was left, and what the reader last chose on the menu's Text
  // page, before the device sleeps.
  menu_.Apply();
  SaveWhereLeft();
  menu_.Close();
  // The device sleeps on the page shown. A press that still waits does nothing,
  // or it would take the place of that page while the viewer draws the page
  // again for the band.
  input_.ClearQueue();
  asked_ = Asked::kNothing;
  pressAsked_ = {};
  using Page = ViewerSleep::Page;
  const bool current = displayed_.Visible() && preparation_.ListMatchesPage();
  const Page page = !page_.HasText() ? Page::kMissing : current ? Page::kCurrent : Page::kStale;
  sleep_.Begin(SleepScreenChosen(), SleepPage(), page);
  if (sleep_.Redrawing()) {
    BeginTimes();
    Go(ShownAgain());
    return;
  }
  phase_ = Phase::kSleepScreen;
}

void BookViewer::SleepStep(std::uint64_t until) noexcept {
  BN_TRACE_PROFILE_SCOPE(kSpanViewerSleep);
  switch (sleep_.Step(SleepPage(), until)) {
    case ViewerSleep::Turn::kWorking:
      return;
    case ViewerSleep::Turn::kCoverReady:
      SayPictures();
      sleep_.PlaceCover(SleepPage());
      return;
    case ViewerSleep::Turn::kAsleep:
      state_ = State::kAsleep;
      return;
    case ViewerSleep::Turn::kPanelFailed:
      PanelFailed();
      return;
  }
}

SleepDrawer::Page BookViewer::SleepPage() noexcept {
  return {.bundle = shelf_.Bundle(),
          .chapter = page_.Exists() ? std::optional(page_.Chapter()) : std::nullopt,
          .pictures = memory_.Pictures(),
          .margin = MenuMargin(),
          .wake = desk_.wake};
}

// ---- Finding a page ----

void BookViewer::Go(const Goal& goal, std::string_view id) noexcept {
  // The search replaces whatever the work ahead had the finder do, and the
  // viewer reads the records for the chapter to import ahead again at the next
  // rest. Between two chapters imported ahead, it keeps the importer.
  background_.CancelSearch();
  finder_.Go(goal, id);
  fromWhereLeft_ = false;
  BeginAttempts();
  phase_ = Phase::kSeeking;
}

void BookViewer::BeginAttempts() noexcept {
  cardRetried_ = false;
  shelf_.MendFile();
  preparation_.BeginAligning();
}

void BookViewer::Looked(PageFinder::Found found) noexcept {
  if (found != PageFinder::Found::kSeeking && found != PageFinder::Found::kPaging &&
      found != PageFinder::Found::kPage && found != PageFinder::Found::kCardFailed) {
    // The search ended, so the next search begins with its first attempt. A
    // page found has still to be drawn, which reads the card again: were its
    // attempts counted anew, a card that fails only the drawing would keep the
    // viewer searching without end.
    cardRetried_ = false;
  }
  if (!previews_.empty() && (found == PageFinder::Found::kNotAgain || found == PageFinder::Found::kNoChapter ||
                             found == PageFinder::Found::kRefused || found == PageFinder::Found::kCutShort)) {
    MissingFootnote();
    return;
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
    shelf_.MendFile();
    stream_.SendText("book: the viewer could not read the card: it searches for the page once more");
    finder_.Again();
    phase_ = Phase::kSeeking;
    return;
  }
  cardRetried_ = false;
  if (!previews_.empty()) {
    MissingFootnote();
    return;
  }
  if (!displayed_.CanReturn(shelf_.Book())) {
    // The panel shows no page of the book that the viewer could keep.
    NotOpenedNote(NotOpened::kUnreadable, "the viewer could not read the card");
    return;
  }
  if (finder_.Wanted().direction == 0 || displayed_.Covered()) {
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
  tour_.MoveOn();
}

void BookViewer::Stay() noexcept {
  SetBodyClass(choices_.body);
  if (!page_.Exists() && fromWhereLeft_) {
    // The search began where the book was left, and goes forward only. The
    // chapter it was left in and every chapter after it may have nothing to
    // show now, in a book that has been made again, while the chapters
    // before them do. So the viewer opens the book at its start.
    stream_.SendText("book: nothing to show from where it was left: the viewer opens it at its start");
    Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
    return;
  }
  if (!page_.Exists()) {
    NotOpenedNote(NotOpened::kNothingToShow, "no chapter of it has anything to show");
    return;
  }
  core::LogLine line;
  line.Text("book: nothing ")
      .Text(finder_.Wanted().direction < 0 ? "before" : "after")
      .Text(" chapter ")
      .Number(page_.Chapter() + 1)
      .Text(" to show");
  stream_.SendText(line.View());
  if (needsShow_ || displayed_.Covered()) {
    // The viewer abandoned the page, or skipped it, for what was requested, or
    // the panel shows an import's note or the menu in its place. The viewer
    // lays the page out again as it was laid out, where the route has it. It
    // calls Go() and not BeginPage(), which calls this function through
    // Looked().
    if (const Leg* leg = route_.Back()) {
      asShown_ = leg->asShown;
      Go(leg->goal, IdOf(leg->asked));
      return;
    }
    // Otherwise it lays out the page again, as a page that no press requested.
    BeginTimes();
    route_.Clear();
    asShown_ = false;
    Go(ShownAgain());
    return;
  }
  route_.Clear();
  phase_ = Phase::kIdle;
  stats_.Resume(clock_.NowUs());
  tour_.MoveOn();
}

void BookViewer::NotOpenedNote(NotOpened plain, std::string_view why) noexcept {
  previews_.clear();
  core::LogLine line;
  line.Text("book: ").Text(shelf_.Name()).Text(": nothing to show (").Text(why).Text(")");
  stream_.SendText(line.View());
  notOpenedWhy_ = why;
  // There is no page of the book: the buttons that move through a book do
  // nothing, and closing the menu on the note tries again.
  page_ = BookPage::None(page_.Chapter(), Note::kBookNotOpened, {.notOpened = plain});
  needsShow_ = false;
  finder_.ForgetPage();
  DrawAndShowNote();
}

void BookViewer::LookForCard() noexcept {
  // Start may find a different card, even when retrying the same book.
  preparation_.ResetCount();
  const core::StorageStatus found = storage_.Start();
  if (found != core::StorageStatus::kOk) {
    core::LogLine line;
    line.Text("book: found no memory card (").Text(core::StorageStatusName(found)).Text(")");
    stream_.SendText(line.View());
  }
}

void BookViewer::ShowNote(Note note, const epub::BundleChapter& record) noexcept {
  // A refused chapter has no lines, and its note is all of it. The note after a
  // chapter that was cut short stands at its end, after its last line. The
  // finder has no lines of the note, and nothing laid out ahead.
  page_ = BookPage::OfNote(finder_.Chapter(), note, {.chapter = ReasonOf(record.reason)},
                           note == Note::kCutShort ? finder_.End() : ChapterPlace{});
  DrawAndShowNote();
}

void BookViewer::DrawAndShowNote() noexcept {
  SetBodyClass(choices_.body);
  // The panel keeps none of the page before, including its pictures.
  memory_.Pictures().Clear();
  finder_.MakeRoomForScreen();
  // The words follow from the note, which can be one that a press the other way
  // returned to, and not the last note drawn.
  noteWords_ = WordsOf(page_.Note(), page_.Reason(), page_.Chapter(), shelf_.Chapters(), shelf_.Name());
  menuDrawer_.DrawNote(noteWords_.title, noteWords_.text, panel_, Margin());
  ShowDrawn();
}

// ---- Importing a chapter that has not been imported yet ----

void BookViewer::BeginImport() noexcept {
  preparation_.InterruptSection();
  const std::size_t chapter = finder_.Wanted().chapter;
  if (background_.InChapter() && importer_.Chapter() == chapter) {
    // The search reached the chapter that the viewer is importing ahead: the
    // import goes on, and the reader waits only for the rest of it.
    GoOnAtPress();
    return;
  }
  if (ImportingAhead()) {
    // The viewer has one importer.
    if (background_.InChapter()) {
      core::LogLine line;
      line.Text("book: chapter ")
          .Number(chapter + 1)
          .Text(" has not been imported either: the viewer abandons the import ahead of chapter ")
          .Number(importer_.Chapter() + 1);
      stream_.SendText(line.View());
    }
    DropImportAhead();
    if (state_ != State::kReady) {
      return;
    }
  }
  // Where the shelf was to open the bundle again, the import below does so
  // once it is over (ForegroundImport::End()).
  background_.HandOver();
  foreground_.BeginChapter(chapter, clock_.NowUs(), finder_.StartWanted());
  importNoteOn_ = false;
  phase_ = Phase::kImporting;
  core::LogLine line;
  line.Text("book: chapter ").Number(importer_.Chapter() + 1).Text(" has not been imported: the viewer imports it");
  stream_.SendText(line.View());
  if (!ImportBuffers().AllocateBeside(clock_, foreground_.Making())) {
    ShowImportNote(true);
    foreground_.NeedRoom();
  }
}

void BookViewer::BeginMaking() noexcept {
  foreground_.BeginBundle(kMadeBy, clock_.NowUs());
  importNoteOn_ = false;
  phase_ = Phase::kImporting;
  core::LogLine line;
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
    case BookShelf::Remake::kOtherRules:
      line.Text("its bundle was made under other import rules");
      break;
    case BookShelf::Remake::kNo:
      break;
  }
  line.Text(": the viewer makes a bundle from its EPUB");
  stream_.SendText(line.View());
}

ImportMemory BookViewer::ImportBuffers() noexcept {
  return {memory_, panel_, finder_, drawer_, importer_, diagnostics_, stream_};
}

void BookViewer::ImportStep() noexcept {
  if (foreground_.WaitingForRoom()) {
    // A refresh can finish without the glyph list once the write ends.
    if (!panel_.Writing()) {
      importNoteOn_ = false;
      const bool allocated = ImportBuffers().RetryWithoutPanel(foreground_.Making());
      HandleImport(foreground_.RoomAvailable(allocated));
    }
    return;
  }
  HandleImport(foreground_.Step());
}

void BookViewer::HandleImport(ForegroundImport::Work work) noexcept {
  using Work = ForegroundImport::Work;
  // Some requests must be answered in the same step. The importer opens
  // the EPUB as soon as it has memory and borrows the bundle as soon as
  // the finder has stopped reading it.
  for (;;) {
    switch (work) {
      case Work::kMore:
        return;
      case Work::kAllocate:
        if (!ImportBuffers().AllocateBeside(clock_, foreground_.Making())) {
          ShowImportNote(true);
          foreground_.NeedRoom();
          return;
        }
        work = foreground_.Step();
        break;
      case Work::kLend:
        finder_.Close();
        work = foreground_.Step();
        break;
      case Work::kEnd:
        if (foreground_.Failed() && !foreground_.Making()) {
          background_.Failed();
        }
        work = foreground_.End([this] { return ImportBuffers().Restore(); });
        break;
      case Work::kReady:
        AfterImport();
        return;
      case Work::kBundleEnded:
        AfterMaking();
        return;
      case Work::kUnreadable:
        NotOpenedNote(NotOpened::kUnreadable, foreground_.WhyUnreadable());
        return;
      case Work::kNoMemory:
        stream_.SendText(
            foreground_.Making()
                ? "book: the viewer cannot allocate the memory to set the text after making the bundle"
                : "book: the viewer cannot allocate the memory to set the text after importing the chapter");
        Fail();
        return;
    }
  }
}

void BookViewer::AfterImport() noexcept {
  preparation_.Imported();
  chrome_.ForgetTitles();
  finder_.Book(shelf_.Bundle(), shelf_.File(), shelf_.Language());
  // The panel abandons the note that the chapter was being imported, if it is
  // still writing the note, for what follows.
  if (importNoteOn_ && panel_.Writing()) {
    panel_.GiveUp();
  }
  importNoteOn_ = false;
  if (foreground_.Canceled()) {
    previews_.clear();
    if (!displayed_.CanReturn(shelf_.Book())) {
      // No page of the book is on the panel to go back to.
      phase_ = Phase::kIdle;
      return;
    }
    // Where the viewer skipped a page on the way to the chapter, it shows that
    // page, as the finder laid it out, in place of the note.
    if (const Leg* leg = route_.Back()) {
      BeginPage(*leg, DrawnAhead::kNone);
      return;
    }
    BackToShown();
    if (displayed_.Covered() && !sleep_.Requested()) {
      ShowShownAgain();
    }
    return;
  }
  if (foreground_.Failed()) {
    if (!previews_.empty()) {
      MissingFootnote();
      return;
    }
    ShowNotImported();
    return;
  }
  // The chapter's text can settle the book's body class, or change it: the
  // viewer lays the chapter out by the class as it now stands.
  if (previews_.empty()) {
    SetBodyClass(layout::BodyClassOf(shelf_.Bundle().Totals()));
  }
  // The finder looks for the page again, in the chapter that is now imported.
  finder_.Again();
  phase_ = Phase::kSeeking;
}

void BookViewer::AfterMaking() noexcept {
  // The panel abandons the note that the bundle was being made, if it is still
  // writing the note, for what follows.
  if (importNoteOn_ && panel_.Writing()) {
    panel_.GiveUp();
  }
  importNoteOn_ = false;
  if (foreground_.Canceled()) {
    // Only sleep cancels it, and there is no page of the book to return to.
    phase_ = Phase::kIdle;
    return;
  }
  if (foreground_.Failed()) {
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
  // There is no page of the book: the buttons that move through a book do
  // nothing, and closing the menu on the note tries again.
  page_ = BookPage::None(page_.Chapter(), Note::kBookNotImported, {.notImported = importer_.Why()});
  needsShow_ = false;
  finder_.ForgetPage();
  DrawAndShowNote();
}

void BookViewer::GiveUpImport() noexcept { HandleImport(foreground_.Cancel()); }

void BookViewer::ShowImportNote(bool atOnce) noexcept {
  NoteWords words;
  core::LogLine line;
  if (foreground_.Making()) {
    words = PreparingBook(importer_.Title());
    line.Text("book: ")
        .Text(shelf_.Name())
        .Text(atOnce ? ": the viewer shows the note before it frees its memory to make the bundle"
                     : ": making its bundle is taking a while: the viewer shows the note that it is being made");
  } else {
    words = PreparingChapter(importer_.Chapter(), importer_.Documents());
    line.Text("book: chapter ")
        .Number(importer_.Chapter() + 1)
        .Text(atOnce ? ": the viewer shows the note before it frees its memory to import the chapter"
                     : ": importing it is taking a while: the viewer shows the note that it is being imported");
  }
  memory_.Pictures().Clear();
  finder_.MakeRoomForScreen();
  menuDrawer_.DrawNote(words.title, words.text, panel_, MenuMargin());
  importTitle_ = std::move(words.title);
  // When the viewer shows the note at once, before an import that may end
  // soon, it uses a fast refresh where the panel can, as for a page turn.
  // The viewer shows the page after the import anew in any case.
  panel_.Show(atOnce ? ui::GlyphPanel::Change::kTurn : ui::GlyphPanel::Change::kAnew);
  fastSelectionPending_ = false;
  importNoteOn_ = true;
  foreground_.NoteDrawn();
  displayed_.Cover();
  stream_.SendText(line.View());
}

void BookViewer::ShowNotImported() noexcept {
  // Like a refused chapter, it is the note and nothing else.
  page_ = BookPage::OfNote(importer_.Chapter(), Note::kNotImported, {.notImported = importer_.Why()});
  DrawAndShowNote();
}

// ---- Changing the book's body class ----

bool BookViewer::CanChangeBody(Asked asked) const noexcept {
  // Keep a single layout while retracing pages skipped by rapid presses.
  if (phase_ != Phase::kIdle || !page_.Exists() || memory_.Out() || !shelf_.Bundle().IsOpen()) {
    return false;
  }
  // Inside a block the new line containing this place may start earlier.
  // Chapter jumps and explicit reflows have no adjoining page to match.
  if (asked == Asked::kNextPage) {
    return page_.Next().into == 0;
  }
  if (asked == Asked::kPreviousPage) {
    return page_.First().into == 0;
  }
  return true;
}

void BookViewer::SetBodyClass(layout::BodyClass body) noexcept {
  if (setting_.Choices().body == body) {
    return;
  }
  finder_.Forget();
  preparation_.Discard();
  // Only the mapping of the book's faces changes. The reader's face, size,
  // margins and space for the header and footer stay the same.
  auto trial = choices_;
  trial.body = body;
  static_cast<void>(setting_.Choose(trial));
}

void BookViewer::AcceptBodyClass() noexcept {
  const auto body = setting_.Choices().body;
  if (body == choices_.body) {
    return;
  }
  choices_.body = body;
  preparation_.LeaveCount();
  route_.ForgetHistory();
  core::LogLine line;
  line.Text("book: its body ")
      .Text(layout::BodyClassName(choices_.body))
      .Text(": the viewer lays its text out by that");
  stream_.SendText(line.View());
}

// ---- Importing ahead ----

bool BookViewer::ImportAheadWanted(std::uint64_t now, bool busy) const noexcept {
  if (phase_ != Phase::kIdle || asked_ != Asked::kNothing || !input_.Empty() || sleep_.Requested() ||
      recovery_.Down() || busy) {
    return false;
  }
  // After the import, the finder opens the chapter shown again at once.
  if (background_.Reseating()) {
    return true;
  }
  // From a page of the book, or from a chapter's note, while a chapter that
  // the viewer may import ahead has not been imported.
  if (!page_.Exists() || needsShow_ || foreground_.Making() ||
      (page_.Note() != Note::kNone && page_.Note() != Note::kRefused && page_.Note() != Note::kCutShort) ||
      !background_.MayRun(page_.Chapter())) {
    return false;
  }
  // The rest of the chapter shown does not wait: the reader needs it a page or
  // two from here.
  const bool atOnce = tour_.Running() || finder_.HasStart(page_.Chapter()) || background_.ForRestOf(page_.Chapter());
  return now >= restSinceUs_ + (atOnce ? 0 : kImportAheadAfterUs);
}

void BookViewer::ImportAheadStep(std::uint64_t until) noexcept {
  BN_TRACE_PROFILE_SCOPE(kSpanViewerImportAhead);
  using Work = reader::ImportAhead::Work;
  const Work work = background_.Step(page_.Chapter(), keptAhead_ == KeptPage::kShown, until);
  // The final commit can finish before a press ends this run. Neither a
  // drawing nor a spare plane with a tilde can serve that press.
  if (estimatedAhead_ && !background_.HoldsBundle() && shelf_.Bundle().IsOpen() &&
      shelf_.Bundle().Totals().notImported == 0) {
    estimatedAhead_ = false;
    preparation_.Discard();
    if (keptAhead_ == KeptPage::kReady) {
      keptAhead_ = KeptPage::kNone;
    }
  }
  switch (work) {
    case Work::kMore:
      return;
    case Work::kAllocate:
      BeginImportAhead();
      return;
    case Work::kEnd:
      EndImportAhead(false);
      return;
    case Work::kReopened:
      AfterImportAhead();
      return;
    case Work::kUnreadable:
      NotOpenedNote(NotOpened::kUnreadable, epub::BundleStatusName(shelf_.Bundle().Status()));
      return;
    case Work::kReseat:
      ReseatStep(until);
      return;
  }
}

void BookViewer::BeginImportAhead() noexcept {
  preparation_.InterruptSection();
  // A cut-short chapter still has a note after its last page. Only the end
  // of a whole chapter lets Down go straight to the next chapter.
  aheadEnd_.reset();
  if (page_.Note() == Note::kNone && finder_.HasOpen(page_.Chapter()) &&
      finder_.OpenRecord().state == epub::ChapterState::kWhole) {
    aheadEnd_ = finder_.End();
  }
  // The panel can show a page from its spare plane without the finder.
  // Pictures placed as boxes still need the memory the viewer releases for
  // the importer; the page's own pictures are in the letters, which it keeps.
  if (memory_.GivesUp() && preparation_.Written() && memory_.Pictures().Count() == 0 &&
      finder_.AheadSet(page_.Chapter(), page_.Next())) {
    keptPage_ = BookPage::OfText(finder_.AheadChapter(), finder_.AheadPage());
    keptAhead_ = KeptPage::kReady;
  }
  const bool beside = ImportBuffers().AllocateBeside(clock_, false);
  if (memory_.Out()) {
    // The finder has stopped, and forgotten what it laid out ahead, whether
    // the importer then fitted or not.
    preparation_.Discard();
  }
  if (!beside) {
    // The viewer shows no note ahead: the reader is reading the page shown.
    importer_.Fail(NotImported::kNoMemory);
    background_.Failed();
    EndImportAhead(false);
  }
}

bool BookViewer::TakeAskedAhead() noexcept {
  if (asked_ == Asked::kNothing) {
    return false;
  }
  using Destination = reader::ImportAhead::Destination;
  using Response = reader::ImportAhead::Response;
  Destination destination = Destination::kOther;
  if (asked_ == Asked::kNextPage && keptAhead_ == KeptPage::kReady && page_.Note() == Note::kNone) {
    destination = Destination::kKeptPage;
  } else if (asked_ == Asked::kNextChapter ||
             (asked_ == Asked::kNextPage && (page_.Note() != Note::kNone || page_.Next() == aheadEnd_))) {
    destination = Destination::kNextChapter;
  } else if (asked_ == Asked::kNextPage) {
    destination = Destination::kNextPage;
  }
  switch (background_.Press(page_.Chapter(), destination, memory_.Out())) {
    case Response::kPass:
      return false;
    case Response::kWait:
      return true;
    case Response::kShowKept:
      ShowKeptAhead();
      return true;
    case Response::kContinue:
      ContinueAheadAtPress();
      return true;
    case Response::kRelease:
      DropImportAhead();
      return state_ != State::kReady || background_.HoldsBundle();
  }
  return false;
}

void BookViewer::ShowKeptAhead() noexcept {
  asked_ = Asked::kNothing;
  press_ = pressAsked_;
  pressAsked_ = {};
  route_.Start({.goal = {.chapter = page_.Chapter(), .entry = Entry::kDown, .place = page_.Next(), .direction = 1},
                .asked = Asked::kNextPage});
  asShown_ = false;
  BeginTimes();
  times_.ahead = preparation_.Work();
  page_ = keptPage_;
  keptAhead_ = KeptPage::kShown;
  stream_.SendText("book: Down shows the page written ahead, and the import ahead waits");
  if (memory_.Pictures().Any()) {
    SayPictures();
  }
  ShowDrawn();
}

void BookViewer::ContinueAheadAtPress() noexcept {
  const Asked asked = asked_;
  asked_ = Asked::kNothing;
  press_ = pressAsked_;
  pressAsked_ = {};
  // The page the press requests: the first page of the chapter being
  // imported, or the page after the one shown where that chapter is the chapter
  // shown. The finder, stopped now, looks for it once the import is over
  // (AfterImport()).
  const Goal goal = importer_.Chapter() == page_.Chapter()
                        ? Goal{.chapter = page_.Chapter(), .entry = Entry::kDown, .place = page_.Next(), .direction = 1}
                        : Goal{.chapter = importer_.Chapter(), .entry = Entry::kStart, .place = {}, .direction = 1};
  route_.Start({.goal = goal, .asked = asked});
  asShown_ = false;
  BeginTimes();
  preparation_.Discard();
  finder_.Go(goal);
  fromWhereLeft_ = false;
  cardRetried_ = false;
  GoOnAtPress();
}

void BookViewer::GoOnAtPress() noexcept {
  core::LogLine line;
  line.Text("book: chapter ").Number(importer_.Chapter() + 1).Text(": the viewer goes on with its import ahead");
  stream_.SendText(line.View());
  background_.HandOver();
  keptAhead_ = KeptPage::kNone;
  // The reader waits for the rest of the import, and sees the note once the
  // wait has lasted kImportNoteAfterUs.
  foreground_.TakeOver(clock_.NowUs(), finder_.StartWanted());
  importNoteOn_ = false;
  phase_ = Phase::kImporting;
}

void BookViewer::DropImportAhead() noexcept {
  if (background_.Active()) {
    EndImportAhead(true);
  } else {
    background_.CancelSearch();
  }
}

void BookViewer::EndImportAhead(bool abandon) noexcept {
  using Finish = reader::ImportAhead::Finish;
  const Finish result = background_.End(abandon, [this] { return ImportBuffers().Restore(); });
  keptAhead_ = KeptPage::kNone;
  if (result == Finish::kNoMemory) {
    stream_.SendText("book: the viewer cannot allocate the memory to set the text after the import ahead");
    Fail();
    return;
  }
  if (result == Finish::kReopen) {
    chrome_.ForgetTitles();
    if (const std::string_view why = background_.Reopen(); !why.empty()) {
      NotOpenedNote(NotOpened::kUnreadable, why);
      return;
    }
    return;
  }
  AfterImportAhead();
}

void BookViewer::AfterImportAhead() noexcept {
  preparation_.Imported();
  if (chrome_.Titles().OfStart()) {
    chrome_.ForgetTitles();
  }
  finder_.Book(shelf_.Bundle(), shelf_.File(), shelf_.Language());
  // Without PSRAM, the finder closed the chapter shown to free its memory. It
  // opens the chapter again, so that it can lay out the pages around the page
  // shown ahead. A press does this with its own search, and neither sleep nor
  // another book needs it. With PSRAM, the finder may still have the next
  // chapter open, with its first page laid out ahead.
  if (page_.HasText() && !finder_.HasOpen(page_.Chapter()) && !finder_.AheadSet(page_.Chapter(), page_.Next()) &&
      phase_ == Phase::kIdle && asked_ == Asked::kNothing && !sleep_.Requested() && !recovery_.Down()) {
    preparation_.Discard();
    finder_.Go({.chapter = page_.Chapter(), .entry = Entry::kDown, .place = page_.First(), .direction = 0});
    background_.Reseat();
  }
}

void BookViewer::ReseatStep(std::uint64_t until) noexcept {
  // The search ends once the chapter is open, before the finder lays out a
  // page: the page shown needs no lines, and the pager is then free for the
  // pages around it.
  do {
    const PageFinder::Found found = finder_.SeekStep();
    if (finder_.HasOpen(page_.Chapter())) {
      background_.CancelSearch();
      return;
    }
    if (found != PageFinder::Found::kSeeking) {
      // The finder lays out nothing ahead, and the next press searches for
      // its page as usual.
      background_.CancelSearch();
      core::LogLine line;
      line.Text("book: chapter ")
          .Number(page_.Chapter() + 1)
          .Text(": the finder could not open it again after the import ahead");
      stream_.SendText(line.View());
      return;
    }
  } while (clock_.NowUs() < until);
}

void BookViewer::PageFound() noexcept {
  if (!previews_.empty()) {
    DrawFootnote();
    return;
  }
  if (setting_.Choices().body != choices_.body) {
    const Goal& goal = finder_.Wanted();
    const auto& page = finder_.Page();
    // Even a block start can lie inside a table row. If the new page
    // overlaps the old one or leaves a gap, retry in the original faces.
    const bool down = goal.entry == Entry::kDown && goal.direction > 0 && page.first != goal.place;
    const bool up = goal.entry == Entry::kUp && page.next != goal.place;
    if (goal.chapter == page_.Chapter() && (down || up)) {
      SetBodyClass(choices_.body);
      finder_.Again();
      phase_ = Phase::kSeeking;
      return;
    }
    AcceptBodyClass();
  }
  page_ = BookPage::OfText(finder_.Chapter(), finder_.Page());
  // A press that waits for the pager to lay out this page skips it before the
  // viewer draws any of it: the next turn begins with that press (TakeOver()).
  times_.picturedUs = 0;
  preparation_.CheckPage(page_.Chapter(), page_.Layout());
  BeginDrawing(page_.Chapter(), page_.First());
  phase_ = Phase::kDrawing;
}

// ---- Drawing the page ----

void BookViewer::BeginDrawing(std::size_t chapter, layout::ChapterPlace first) noexcept {
  auto lines = finder_.Lines();
  if (!previews_.empty()) {
    const auto limit = previews_.back().end;
    const auto end = std::ranges::find_if(lines, [limit](const auto& line) { return line.block >= limit; });
    lines = {lines.begin(), end};
  } else {
    chrome_.Begin(chapter, finder_.OpenRecord(), first);
  }
  drawer_.Begin(finder_.Reader(), chapter, lines,
                {.panel = panel_, .own = memory_.Letters(), .pictures = memory_.Pictures()}, Margin(),
                static_cast<std::uint16_t>(Margin() + chrome_.Room()), choices_.pageHeight);
}

PagePreparation::Drawing BookViewer::DrawStep(std::size_t chapter, const layout::ChapterPage& page) noexcept {
  using Drawing = PagePreparation::Drawing;
  if (previews_.empty() &&
      (chrome_.Step() || (chrome_.Room() != 0 && preparation_.RestoreSectionStep(shelf_, chapter, chrome_.Titles(),
                                                                                 page, kSectionRestoreUs)))) {
    return Drawing::kMore;
  }
  if (!drawer_.Step()) {
    return Drawing::kMore;
  }
  if (drawer_.ReadStatus() != epub::SegmentStatus::kOk) {
    chrome_.ForgetTitles();  // They come from the same file, which may have failed them too.
    return Drawing::kNotRead;
  }
  panel_.EndPageText();
  if (previews_.empty()) {
    PlaceChrome(chapter, page);
  } else {
    CollectNestedNotes();
    if (chrome_.Room() != 0) {
      const auto& preview = previews_.back();
      const char* back = previews_.size() > 1 ? "Back to note" : "Back to book";
      const auto hint = footnotes_.empty()       ? (preview.more ? "Next for more" : back)
                        : footnotes_.size() == 1 ? footnotes_.front().Title()
                                                 : "Footnotes";
      menuDrawer_.DrawPageChrome(
          {.head = preview.note.Title(), .page = {}, .chapter = hint, .battery = {}, .progress = {}}, panel_, Margin());
    }
  }
  return Drawing::kDone;
}

void BookViewer::PlaceChrome(std::size_t chapter, const layout::ChapterPage& page) noexcept {
  PageChrome::Page about{.first = page.first};
  lastDrawn_ = chapter + 1 == shelf_.Chapters() && finder_.HasOpen(chapter) &&
               finder_.OpenRecord().state == epub::ChapterState::kWhole && page.next == finder_.End();
  if (const auto end = drawer_.Through(); end && finder_.HasOpen(chapter)) {
    // Even if the last line ends early, the last page covers the whole chapter.
    const auto characters = finder_.OpenRecord().characters;
    const auto through = page.next == finder_.End() ? characters : std::min(*end, characters);
    about.through = through;
    if (!finder_.HasStart(chapter)) {
      about.left = characters - through;
    }
  }
  if (chrome_.Room() != 0) {
    about.number = preparation_.SectionNumber(shelf_, chapter, chrome_.Titles(), page);
  }
  chrome_.Draw(about, panel_, Margin());
}

void BookViewer::Drawn() noexcept {
  if (memory_.Pictures().Any()) {
    preparation_.InterruptSection();
    memory_.Pictures().BeginMaking();
    phase_ = Phase::kPicturing;
    return;
  }
  ShowDrawn();
}

void BookViewer::ShowDrawn() noexcept {
  if (!previews_.empty()) {
    panel_.Show(ui::GlyphPanel::Change::kTurn, press_);
    phase_ = Phase::kShowing;
    return;
  }
  if (sleep_.Redrawing()) {
    sleep_.Redrawn(SleepPage(), page_.Note() == Note::kNone);
    phase_ = Phase::kSleepScreen;
    return;
  }
  preparation_.ListReady();
  // Leaving the library can use the same fast refresh as leaving a menu.
  // An intervening import notice consumes that opportunity. So can going from a
  // page of one chapter to a page of another, with no notice or menu between.
  const bool text = page_.HasText();
  const bool turned = displayed_.SameChapter(shelf_.Book(), page_.Chapter()) ||
                      (text && (fastSelectionPending_ || (fastChapters_ && displayed_.ShowsText(shelf_.Book()))));
  fastSelectionPending_ = false;
  panel_.Show(turned ? ui::GlyphPanel::Change::kTurn : ui::GlyphPanel::Change::kAnew, press_);
  phase_ = Phase::kShowing;
}

void BookViewer::SayPictures() noexcept {
  diagnostics_.Pictures(memory_.Pictures(), shelf_.Bundle().Book().pictures, times_);
}

void BookViewer::Finished() noexcept {
  ++shown_;
  needsShow_ = false;
  diagnostics_.Shown(
      {.book = shelf_.Name(), .page = page_, .notOpened = notOpenedWhy_, .asShown = asShown_, .press = press_}, times_,
      finder_, drawer_, panel_);
  restSinceUs_ = clock_.NowUs();
  if (!tour_.On() && !sleep_.Requested()) {
    const bool text = page_.HasText();
    if (displayed_.HasText() && page_.SameText(displayed_.Page())) {
      stats_.Resume(restSinceUs_);
    } else {
      stats_.EndPage(restSinceUs_, text && route_.SinglePageForward());
      if (text) {
        stats_.BeginPage(restSinceUs_, drawer_.PageCharacters(), lastDrawn_);
      }
    }
    if (asked_ != Asked::kNothing) {
      stats_.Pause(pressAsked_.atUs);
    }
  }
  displayedBody_ = choices_.body;
  displayed_.Record(shelf_.Book(), page_, chrome_.DrawnEntry(), chrome_.DrawnProgress());
  footnotes_ = page_.HasText() ? drawer_.TakeFootnotes() : std::vector<Footnote>{};
  menuChanged_ = false;
  preparation_.PageShown();
  RememberShown();
  asShown_ = false;
  press_ = {};
  route_.Clear();
  finder_.ForgetCameAhead();
  times_.ahead.reset();
  diagnostics_.Faces(desk_);
  if (!tour_.On()) {
    progress_.Keep(displayed_, drawer_);
  }
  phase_ = Phase::kIdle;
  tour_.MoveOn();
}

// ---- Footnotes ----

void BookViewer::BeginFootnote(std::size_t index) noexcept {
  auto& preview = previews_.emplace_back();
  preview.note = std::move(footnotes_[index]);
  footnotes_.clear();
  press_ = std::exchange(pressAsked_, {});
  preparation_.AbandonList();
  BeginTimes();
  Go({.chapter = preview.note.chapter, .entry = Entry::kDown, .place = {}}, preview.note.id);
}

void BookViewer::DrawFootnote() noexcept {
  auto& preview = previews_.back();
  const auto& page = finder_.Page();
  if (!preview.start) {
    if ((!preview.note.id.empty() && !finder_.FoundId()) || page.first.block != finder_.Wanted().place.block) {
      MissingFootnote();
      return;
    }
    preview.start = page.first;
  }
  // A page filled upwards can reach into the preceding footnote.
  if (page.first < *preview.start) {
    Go({.chapter = preview.note.chapter, .entry = Entry::kDown, .place = *preview.start});
    return;
  }
  // Extending a partially imported chapter can reveal more paragraphs.
  if (preview.blocks != finder_.Reader().Blocks()) {
    noteRange_.Begin(preview.start->block, preview.note.id, finder_.Reader());
    phase_ = Phase::kNoteRange;
    return;
  }
  if (page.first.block >= preview.end) {
    MissingFootnote();
    return;
  }
  preview.more = page.next.block < preview.end && page.next > page.first;
  // Preserve the direction too. Filling down from the first line of a
  // page filled upwards need not reproduce its last line.
  preview.resume = {.chapter = preview.note.chapter,
                    .entry = page.filledDown ? Entry::kDown : Entry::kUp,
                    .place = page.filledDown ? page.first : page.next};
  BeginDrawing(preview.note.chapter, page.first);
  core::LogLine line;
  line.Text("book: footnote in chapter ")
      .Number(preview.note.chapter + 1)
      .Text(" at ")
      .Number(page.first.block)
      .Text("+")
      .Number(page.first.into);
  stream_.SendText(line.View());
  phase_ = Phase::kDrawing;
}

void BookViewer::CollectNestedNotes() noexcept {
  footnotes_ = drawer_.TakeFootnotes();
  if (previews_.size() >= kMostNoteLevels) {
    footnotes_.clear();
    return;
  }
  const auto source = previews_.size() == 1 ? page_.Chapter() : previews_[previews_.size() - 2].note.chapter;
  std::erase_if(footnotes_, [this, source](const Footnote& target) {
    if (target.ReturnsTo(source, previews_.back().note)) {
      return true;
    }
    return std::ranges::any_of(previews_, [&target](const Preview& open) {
      return open.note.chapter == target.chapter && open.note.id == target.id;
    });
  });
}

void BookViewer::ResumeFootnote() noexcept {
  press_ = std::exchange(pressAsked_, {});
  BeginTimes();
  Go(previews_.back().resume);
}

void BookViewer::MissingFootnote() noexcept {
  auto& preview = previews_.back();
  preview.start.reset();
  preview.more = false;
  footnotes_.clear();
  memory_.Pictures().Clear();
  finder_.MakeRoomForScreen();
  const auto back =
      previews_.size() > 1 ? "Press Back or tap to return to the note." : "Press Back or tap to return to the book.";
  menuDrawer_.DrawNote("Footnote unavailable", back, panel_, MenuMargin());
  stream_.SendText("book: footnote unavailable");
  ShowDrawn();
}

void BookViewer::TakeFootnotePress() noexcept {
  if (input_.DiscardEarlyTap()) {
    return;
  }
  const auto key = input_.PopForPage(stream_, "footnote");
  if (!footnotes_.empty() && (key.action == ui::Action::kSelect || key.action == ui::Action::kMenu)) {
    if (key.swipe == ui::Swipe::kDown) {
      input_.SwipedTo(ui::ScreenInput::Destination::kList);
    }
    press_ = key.press;
    menu_.Open(footnotes_, true);
    ShowMenu();
    return;
  }
  const bool next = key.action == ui::Action::kNext || key.action == ui::Action::kNextChapter;
  const bool previous = key.action == ui::Action::kPrevious || key.action == ui::Action::kPreviousChapter;
  const auto& page = finder_.Page();
  const auto& preview = previews_.back();
  if ((next && preview.more) || (previous && preview.start && page.first > *preview.start)) {
    press_ = key.press;
    BeginTimes();
    Go({.chapter = preview.note.chapter,
        .entry = next ? Entry::kDown : Entry::kUp,
        .place = next ? page.next : page.first});
    return;
  }
  pressAsked_ = key.press;
  previews_.pop_back();
  if (!previews_.empty()) {
    ResumeFootnote();
    return;
  }
  phase_ = Phase::kIdle;
  asked_ = menuChanged_ ? Asked::kAgain : Asked::kReturn;
}

// ---- The menu ----

void BookViewer::OpenMenu() noexcept {
  // An entry of the contents goes from a page of the book to another, so a
  // book with no page to show has none to choose.
  if (page_.Exists() && shelf_.Bundle().IsOpen()) {
    contents_.Begin(shelf_.Bundle(), page_.Chapter());
  } else {
    contents_.Forget();
  }
  menu_.Open(footnotes_);
  menuChanged_ = false;
  ShowMenu();
}

void BookViewer::ShowMenu() noexcept {
  // The menu reads its entries of the contents as it draws them, whatever the
  // card failed before.
  shelf_.MendFile();
  // The panel keeps none of the page, including its pictures.
  memory_.Pictures().Clear();
  finder_.MakeRoomForScreen();
  ui::ScreenText::PageSetter page;
  if (menu_.TextOpen()) {
    // For the page's sample, which is laid out as a book's page is.
    const std::span<layout::Hyphenator> tables(hyphenators_.get(), hyphenatorCount_);
    page = {.setter = finder_.LendSetter(),
            .hyphenator = layout::ChapterHyphenators(tables, BookMenu::kSampleLanguage, BookMenu::kSampleLanguage,
                                                     std::span<const std::string_view>())
                              .For(0)};
  }
  menu_.Draw(menuDrawer_, panel_, MenuMargin(), page);
  panel_.Show(ui::GlyphPanel::Change::kTurn, press_);
  press_ = {};
  menuShown_ = false;
  displayed_.Cover();
  phase_ = Phase::kMenu;
  menu_.LogShown();
}

void BookViewer::TakeMenuPresses() noexcept {
  // The viewer shows the menu once after all the presses, timed from the last
  // press that changed it.
  bool changed = false;
  ui::GlyphPanel::Press last;
  shelf_.MendFile();  // Choosing an entry of the contents reads it.
  while (!input_.Empty()) {
    // A touch lands on the menu that the panel shows, so it waits while
    // presses before it have changed the menu, until the panel shows it.
    if (changed && input_.TouchNext()) {
      break;
    }
    if (input_.DiscardEarlyTap()) {
      continue;
    }
    const ui::ScreenPress oldest = input_.Pop();
    switch (menu_.Take(oldest)) {
      case BookMenu::Took::kNothing:
        break;
      case BookMenu::Took::kChanged:
        changed = true;
        last = oldest.press;
        if (oldest.swipe != ui::Swipe::kNone) {
          input_.SwipedTo(ui::ScreenInput::Destination::kList);
        }
        break;
      case BookMenu::Took::kClosed:
        // The press that closed the menu requests the page again, and the
        // presses after it wait for that page.
        if (oldest.swipe == ui::Swipe::kRight) {
          input_.SwipedTo(ui::ScreenInput::Destination::kPage);
        }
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
  if (const auto index = menu_.ChosenFootnote()) {
    BeginFootnote(*index);
    return;
  }
  if (!previews_.empty()) {
    ResumeFootnote();
    return;
  }
  // The viewer opens a chosen book, or goes to a chosen entry of the contents.
  // Otherwise the press that closed the menu requests the page shown before the
  // menu again.
  if (asked_ != Asked::kBook && asked_ != Asked::kEntry) {
    asked_ = menuChanged_ ? Asked::kAgain : Asked::kReturn;
  }
}

// What the menu shows, and what choosing in it does (BookMenu::Owner).

BookMenu::Chosen BookViewer::MenuChosen() const noexcept {
  const auto entry = displayed_.Entry();
  return {.family = setting_.Family(),
          .size = setting_.Size(),
          .sizes = setting_.Steps(),
          .bodySizes = setting_.BodySizes(),
          .justification = choices_.justification,
          .margin = Margin(),
          .mostMargin = MostMargin(panel_.PageWidth(), panel_.PageHeight()),
          .entries = contents_.Count(),
          .entry = entry ? *entry : contents_.Nearest()};
}

std::uint8_t BookViewer::MenuFamilies(draw::FaceRole kind) const noexcept { return setting_.Catalog().Count(kind); }

std::string_view BookViewer::MenuFamilyName(draw::FamilyId family) const noexcept {
  return setting_.Catalog().Name(family);
}

void BookViewer::ClockSet(const core::DateTime& local) noexcept {
  if (!tour_.On()) {
    // Library settings can also set the clock before the first book opens.
    stats_.StartCalendar(local, clock_.NowUs());
    if (shelf_.Bundle().IsOpen()) {
      shelf_.ReadStats(stats_);
    }
  }
}

void BookViewer::MenuChooseSize(std::uint16_t size) noexcept {
  choices_.size = size;
  if (size != setting_.Size()) {
    static_cast<void>(ChooseSetting());
  }
  settings_.ChooseSize(size);
}

void BookViewer::MenuChooseMargin(std::uint16_t margin) noexcept {
  settings_.ChooseMargin(margin);
  if (margin != Margin()) {
    choices_.pageMargin = margin;
    static_cast<void>(ChooseSetting());
  }
}

bool BookViewer::MenuChooseFamily(draw::FamilyId family) noexcept {
  const auto was = setting_.Family();
  choices_.kind = family.kind;
  choices_.family = family.number;
  if (family != was && !ChooseSetting()) {
    choices_.kind = was.kind;
    choices_.family = was.number;
    static_cast<void>(Choose());
    stream_.SendText("book: the fonts image lacks the selected family");
    return false;
  }
  settings_.ChooseFamily();
  return true;
}

void BookViewer::MenuChooseJustification(layout::Justification justification) noexcept {
  settings_.ChooseJustification();
  if (justification != choices_.justification) {
    // Where lines break is the same however they are justified.
    choices_.justification = justification;
    static_cast<void>(Choose());
    finder_.Forget();
    route_.ForgetHistory();
    menuChanged_ = true;
    core::LogLine line;
    line.Text("book: lines justified: ").Text(layout::JustificationName(choices_.justification));
    stream_.SendText(line.View());
  }
}

void BookViewer::MenuBooks() noexcept { libraryAsked_ = true; }

bool BookViewer::LeaveForLibrary() noexcept {
  if (!libraryAsked_ || state_ != State::kReady || sleep_.Requested() || background_.HoldsBundle()) {
    return false;
  }
  // Only the menu requests this change. It handles a choice after the
  // refresh ends and closes with a request to return to the page shown.
  if (background_.InChapter()) {
    stream_.SendText("book: the library abandons the import ahead");
  }
  DropImportAhead();
  if (state_ != State::kReady || background_.HoldsBundle()) {
    return false;
  }
  libraryAsked_ = false;
  SaveWhereLeft();
  ReleaseDesk();
  return true;
}

void BookViewer::StopForCard() noexcept {
  desk_.Release();
  importer_.Discard();
  Fail();
}

void BookViewer::ReleaseDesk() noexcept {
  preparation_.LeaveCount();
  finder_.Forget();
  // The library reads titles in the memory that makes pictures.
  memory_.Pictures().GiveBackMemory();
  desk_.Release();
}

void BookViewer::ReclaimDesk() noexcept {
  panel_.UsePictureRows(&memory_.Pictures());
  panel_.UseOwnPictures(memory_.Letters());
  // The library made the covers of other books with the pictures.
  if (shelf_.Bundle().IsOpen()) {
    memory_.Pictures().Book(shelf_.Bundle(), shelf_.EpubPath());
  }
}

void BookViewer::Resume(std::optional<std::string_view> chosen, const core::InputEvent& event) noexcept {
  ReclaimDesk();
  if (!Choose()) {
    Fail();
    return;
  }
  if (event.kind == core::InputEventKind::kTouch) {
    menu_.NoteTouch();
  }
  const ui::GlyphPanel::Press press{.atUs = event.timeUs, .button = event.button};
  if (chosen) {
    settings_.Chosen();
    asked_ = Asked::kNothing;
    pressAsked_ = {};
    press_ = press;
    OpenBook(*chosen, fastBookSelection_ && displayed_.HasText());
  } else {
    // Back leaves the request that CloseMenu made for the page shown.
    pressAsked_ = press;
  }
}

bool BookViewer::MenuChooseEntry(std::size_t index) noexcept {
  std::optional<MenuContents::Destination> found = contents_.Find(index);
  if (!found) {
    return false;
  }
  entryAsked_ = *std::move(found);
  asked_ = Asked::kEntry;
  return true;
}

bool BookViewer::ChooseSetting() noexcept {
  // Every face held is of the previous size or kind: the panel is at rest, so
  // the viewer releases them.
  // A runtime sample may still have glyph handles into the previous
  // size's tables. Retire that list before the source reuses its slots.
  if (setting_.BodySizes().Valid()) {
    panel_.Clear();
  }
  fonts_.ReleaseFaces();
  if (!Choose()) {
    return false;
  }
  finder_.Forget();
  route_.ForgetHistory();
  menuChanged_ = true;
  core::LogLine line;
  line.Text("book: laid out in the ")
      .Text(FaceKindName(choices_.kind))
      .Text(" at ")
      .Number(setting_.Size())
      .Text(" px");
  stream_.SendText(line.View());
  return true;
}

void BookViewer::Fail() noexcept {
  stats_.EndPage(clock_.NowUs());
  preparation_.ResetCount();
  shelf_.File().Close();
  state_ = State::kFailed;
}

void BookViewer::PanelFailed() noexcept {
  previews_.clear();
  stats_.Pause(clock_.NowUs());
  if (!recovery_.Down()) {
    stream_.SendText("book: the panel failed: the next press starts it again");
  }
  const bool waiting = PanelRecovery::PressWaiting(!input_.Empty(), asked_, pressAsked_);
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
  recovery_.Failed(asked_, waiting);
  asked_ = Asked::kNothing;
  pressAsked_ = {};
  input_.ClearQueue();
  tour_.Drop();
  preparation_.PanelFailed();
  importNoteOn_ = false;
  menuShown_ = false;
  if (phase_ == Phase::kImporting) {
    // The import continues, and the page it leads to fails to show at once.
    return;
  }
  route_.Clear();
  press_ = {};
  asShown_ = false;
  needsShow_ = false;
  phase_ = Phase::kIdle;
}

void BookViewer::StartPanelAgain(std::uint64_t now) noexcept {
  if (sleep_.Requested()) {
    // The panel stopped its controller when it failed, so the device can
    // sleep as it is.
    SaveWhereLeft();
    DropImportAhead();
    if (state_ != State::kReady) {
      return;
    }
    stream_.SendText("book: the panel is down: the device sleeps without it");
    state_ = State::kAsleep;
    return;
  }
  if (!recovery_.Requested()) {
    SaveWhenDue(now);
    return;
  }
  const auto resume = recovery_.Tried(panel_.StartAgain());
  if (!resume) {
    stream_.SendText("book: the panel did not start again: the next press tries again");
    return;
  }
  stream_.SendText("book: the panel started again");
  asked_ = resume->destination;
  pressAsked_ = resume->press;
}

}  // namespace bn::reader
