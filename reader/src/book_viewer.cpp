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

// The menu's drawer shortens a long label and adds an ellipsis, so MenuContents
// must read as much as the drawer can show.
static_assert(MenuContents::kMostLabelBytes == ui::MenuDrawer::kLinePartRoom,
              "MenuContents must read as much of a label as the menu's drawer asks for");

// Returns kNone if `reason` is not a valid value, as in a damaged bundle.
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
      settings_(settings),
      fonts_(desk.fonts),
      measure_(desk.measure),
      setting_(desk.setting),
      shelf_(shelf),
      text_(desk, settings, chrome_, stream, margin),
      finder_(clock, stream, fonts_, measure_, setting_, text_.Current(), defaultLanguage),
      panel_(desk.panel),
      drawer_(clock, stream, setting_, measure_),
      menuDrawer_(desk.drawer),
      importer_(storage, clock, stream, shelf_, budget, &chrome_.Progress()) {
  settings_.Device().ListenForClockChanges(this);
}

BookViewer::~BookViewer() { settings_.Device().ListenForClockChanges(nullptr); }

void BookViewer::Start() noexcept {
  if (state_ != State::kNotStarted) {
    return;
  }
  // Allocate the hyphenators before the panel. Without PSRAM, the viewer frees
  // and allocates the panel's memory around an import (reader/page_memory.h),
  // and a block between the two would split the free memory.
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
    // The library's warning needs only the panel and the fonts.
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
  text_.PanelStarted();
  StartCard();
}

void BookViewer::StartCard() noexcept {
  text_.Reset();
  if (!tour_.On()) {
    settings_.Read();
    if (auto* clock = settings_.Device().Clock()) {
      if (const auto local = clock->Read()) {
        stats_.StartCalendar(*local, clock_.NowUs());
      }
    }
  }
  preparation_.LeaveCount();
  if (!text_.UseSaved()) {
    stream_.SendText("book: the fonts image has no regular serif or sans face.");
    Fail();
    return;
  }
  state_ = State::kReady;
}

void BookViewer::RetryCard() noexcept {
  // The card can fail while a book is open. The request to return to that book,
  // and its open files, belong to the previous card, even if the new card has
  // the same names.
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

void BookViewer::SaveWhereLeft(bool force) noexcept {
  if (!tour_.On() && state_ != State::kNotStarted) {
    BN_TRACE_PROFILE_SCOPE(kSpanViewerSave);
    progress_.Save(setting_, text_.Current());
    shelf_.SaveStats(stats_, force);
  }
}

bool BookViewer::SaveWhenDue(std::uint64_t now) noexcept {
  // While the importer commits a chapter, nothing else may write to the card.
  if (progress_.Due(now) && !tour_.On() && (recovery_.Down() || !display_.Busy()) && !importer_.Committing()) {
    SaveWhereLeft(false);
    return true;
  }
  return false;
}

bool BookViewer::RetrySettings() noexcept {
  if (tour_.On() || settings_.Known() || !settings_.Read()) {
    return false;
  }
  // Release the faces that the viewer chose at the start before choosing the
  // saved typeface. The panel is at rest, so it does not need them.
  fonts_.ReleaseFaces();
  preparation_.LeaveCount();
  (void)text_.UseSaved();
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
  // After a run, ImportAhead may still have to open the current bundle again.
  // Cancel that, because the shelf opens another bundle.
  background_.HandOver();
  route_.ForgetHistory();
  contents_.Forget();
  if (!tour_.On() && !shelf_.Name().empty()) {
    shelf_.SaveStats(stats_, true);
  }
  stats_.CloseBook(clock_.NowUs());
  displayed_.OpeningBook();
  footnotes_.ForgetReferences();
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
    NotOpenedNote(shelf_.NameTooLong() ? NotOpened::kNameTooLong : NotOpened::kUnreadable, why);
    return;
  }
  phase_ = Phase::kOpeningBook;
}

void BookViewer::BookOpened(const core::Deadline& deadline) noexcept {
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
    if (shaper->Opening() && core::RunSlice(deadline, true, [shaper] { return shaper->StepOpen(); })) {
      return;
    }
  }
  memory_.Pictures().Book(shelf_.Bundle(), shelf_.EpubPath());
  // This closes the file of saved contents places before the statistics open
  // their file.
  chrome_.ForgetTitles();
  if (!tour_.On()) {
    stats_.OpenBook(shelf_.Name(), shelf_.Bundle().Book());
    shelf_.ReadStats(stats_);
  }
  background_.BookOpened();
  chrome_.BookOpened();
  estimatedAhead_ = false;
  BeginAttempts();
  // The body class decides which typeface each run uses, so choose the faces
  // again.
  preparation_.LeaveCount();
  text_.OpenBook(layout::BodyClassOf(shelf_.Bundle().Totals()));
  finder_.Book(shelf_.Bundle(), shelf_.File(), shelf_.Language());
  finder_.Forget();
  core::LogLine line;
  line.Text("book: ")
      .Text(shelf_.Name())
      .Text(": ")
      .Count(shelf_.Chapters(), " chapter", " chapters")
      .Text(", its body ")
      .Text(layout::BodyClassName(text_.Current().body))
      .Text("; laid out in the ")
      .Text(FaceKindName(text_.Current().kind))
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
  // A page of controls takes each event immediately, so that a slider follows
  // the finger while the panel refreshes. The panel must have shown the page,
  // and no press may be waiting. A tap that FollowMenu() recognized when the
  // finger lifted is complete, so it waits in the queue like a swipe. Here it
  // would begin a drag that never ends.
  if (menu_.TakesEvents() && phase_ == Phase::kMenu && input_.Empty() && !recovery_.Down() &&
      gesture->event.kind == event.kind) {
    restSinceUs_ = clock_.NowUs();
    menu_.TakeEvent(event);
    return;
  }
  const bool touch = event.kind == core::InputEventKind::kTouch;
  // From the end of the book, a swipe down or a tap on the bezel opens the
  // menu, as from a page.
  const bool onPage = !menu_.IsOpen() || menu_.AtEnd();
  if (touch || (event.kind == core::InputEventKind::kBezelTap && onPage)) {
    menu_.NoteTouch();
  }
  // If FollowMenu() has already resolved the touch, Read() must not wait for a
  // swipe from the same landing.
  const bool landing = onPage && !recovery_.Down() && gesture->event.kind == event.kind;
  if (const auto press = input_.Read(gesture->event, landing, gesture->swipe)) {
    AddWaiting(*press);
  } else if (touch) {
    // The landing may become a swipe, so delay an import ahead from this
    // moment.
    restSinceUs_ = clock_.NowUs();
  }
}

void BookViewer::AddWaiting(const ui::ScreenPress& waiting) noexcept {
  if (recovery_.Down()) {
    // The reader cannot see the effect of a press, so any press restarts the
    // panel (StartPanelAgain()).
    recovery_.Request(waiting.press);
    return;
  }
  // Delays an import ahead.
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
    case ui::Action::kBack:
      return Asked::kLibrary;
    case ui::Action::kNone:
      break;
  }
  return Asked::kNothing;
}

std::string_view BookViewer::IdOf(Asked asked) const noexcept {
  return asked == Asked::kEntry ? std::string_view(entryAsked_.id) : std::string_view();
}

void BookViewer::TakeWaiting() noexcept {
  // TakeFootnotePress() handles presses for a footnote.
  if (footnotes_.IsOpen()) {
    return;
  }
  // TakeMenuPresses() handles presses for the menu.
  while (asked_ == Asked::kNothing && !input_.Empty() && !menu_.IsOpen()) {
    // A swipe for Back can arrive as two contacts. Keep a tap after it until
    // the viewer knows when the page appeared, because the reader did not mean
    // an earlier tap for the page.
    if (input_.WaitingForPage() && input_.TouchNext()) {
      return;
    }
    if (input_.DiscardEarlyTap()) {
      continue;
    }
    const ui::ScreenPress oldest = input_.PopForPage(stream_, "book");
    asked_ = AskedOf(oldest.action);
    if (asked_ == Asked::kLibrary && displayed_.Covered() && phase_ != Phase::kIdle) {
      // The panel still shows the menu that an earlier press closed, so this
      // Back was for the menu and not for the page.
      asked_ = Asked::kNothing;
    }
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
  // A request that leads nowhere returns to the last page skipped, so the route
  // must have room for this request. Otherwise the press waits. TakeOver() has
  // already handled an opposite press, which needs no room.
  if (phase_ == Phase::kIdle) {
    route_.Clear();
  } else if (route_.Full()) {
    return false;
  }
  asked_ = Asked::kNothing;
  // Time the requested page from this press.
  press_ = pressAsked_;
  pressAsked_ = {};
  preparation_.CancelLoad(asked == Asked::kNextPage || asked == Asked::kPreviousPage);
  const DrawnAhead drawn = preparation_.Take();
  // On a tour, the next book abandons a page that the viewer is preparing.
  const bool writing = panel_.Writing() || phase_ == Phase::kPicturing;
  if (asked == Asked::kMenu) {
    OpenMenu();
    return true;
  }
  if (asked == Asked::kLibrary) {
    if (writing) {
      panel_.GiveUp();
    }
    BeginContents();
    libraryAsked_ = true;
    // Back in the library shows this page again (Resume()).
    asked_ = Asked::kReturn;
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
    // The book failed to open. The reader may have changed the card since then.
    LookForCard();
    const std::optional<std::string_view> saved =
        RetrySettings() ? shelf_.FindBook(settings_.SavedBook()) : std::nullopt;
    OpenBook(saved.value_or(std::string_view(shelf_.Name())));
    return true;
  }
  if (CanChangeBody(asked)) {
    SetBodyClass(layout::BodyClassOf(shelf_.Bundle().Totals()));
    if (asked == Asked::kReturn && text_.TryingBody()) {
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
  // This request abandons a page that the viewer is drawing or the panel is
  // writing. The panel has not shown that page yet.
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
  // The finder may have laid out the next or the previous page ahead. Only the
  // next page can also be drawn ahead.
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
  // If the viewer skipped pages, this press leads to the last of them, and that
  // page is timed from the press.
  press_ = pressAsked_;
  pressAsked_ = {};
  if (const Leg* leg = route_.Back()) {
    stream_.SendText(
        "book: a press the other way abandons the pending page, and the viewer returns to the last page skipped");
    BeginPage(*leg, DrawnAhead::kNone);
    return true;
  }
  BackToShown();
  stream_.SendText("book: a press the other way abandons the pending page");
  // A menu or an import note can cover the page to which the viewer returns.
  if (displayed_.Covered() && !sleep_.Requested()) {
    ShowShownAgain();
  }
  return true;
}

void BookViewer::BackToShown() noexcept {
  // The list and the pictures can belong to the abandoned page, so the viewer
  // cannot use them for the page shown.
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

// ---- The history of pages shown ----

void BookViewer::RememberShown() noexcept {
  if (!page_.HasText()) {
    return;
  }
  // The finder knows where the chapter ends while it has the chapter open.
  // Without PSRAM, it closes the chapter during an import ahead, and the viewer
  // keeps the end in aheadEnd_.
  const bool endsChapter =
      finder_.HasOpen(page_.Chapter())
          ? page_.Next() == finder_.End() && finder_.OpenRecord().state == epub::ChapterState::kWhole
          : ImportingAhead() && background_.From(page_.Chapter()) && page_.Next() == aheadEnd_;
  route_.Remember(page_.Chapter(), page_.Layout(), endsChapter);
  preparation_.Remember(page_.Chapter(), page_.Layout());
}

void BookViewer::ShowShownAgain() noexcept {
  BeginTimes();
  asShown_ = false;
  if (displayed_.Page().Note() != Note::kNone) {
    DrawAndShowNote();
    return;
  }
  Go(ShownAgain());
}

BookViewer::Goal BookViewer::ShownAgain() const noexcept { return PageRoute::ReturnTo(CurrentPage(), menuChanged_); }

// ---- Work ahead of a press ----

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

// ---- Laying out the next page ahead ----

bool BookViewer::AheadWanted() const noexcept {
  // The next page after a note is in another chapter, which the finder does not
  // search for ahead.
  if (footnotes_.IsOpen() || !finder_.CanSetAhead(page_.Chapter()) || !page_.HasText() || needsShow_ ||
      sleep_.Requested() || (asked_ != Asked::kNothing && asked_ != Asked::kNextPage)) {
    return false;
  }
  switch (phase_) {
    case Phase::kIdle:
      return true;
    case Phase::kShowing:
      // Laying out a page can release faces from which the panel may still draw
      // the page shown. So the layout waits if too many faces are held.
      return (layoutDuringRefresh_ == nullptr || layoutDuringRefresh_()) &&
             (finder_.SettingAhead() || fonts_.Held() <= kKeptFaces);
    case Phase::kOpeningBook:
    case Phase::kSeeking:
    case Phase::kPaging:
    case Phase::kNoteEnd:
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

// ---- Drawing the next page ahead ----

bool BookViewer::DrawAheadWanted() const noexcept {
  return drawAhead_ && phase_ == Phase::kIdle && asked_ == Asked::kNothing && page_.HasText() && !needsShow_ &&
         !sleep_.Requested() && preparation_.NeedsDrawing(page_.Chapter(), page_.Next());
}

// ---- Laying out the previous page ahead ----

bool BookViewer::BeforeWanted(Goal& goal) const noexcept {
  // With more than kKeptFaces faces held, the finder would release the faces in
  // which the next page is drawn. In that case, it lays out the previous page
  // after the press.
  if (!drawAhead_ || phase_ != Phase::kIdle || asked_ != Asked::kNothing || !input_.Empty() || !page_.HasText() ||
      needsShow_ || sleep_.Requested() || fonts_.Held() > kKeptFaces) {
    return false;
  }
  // The finder can do this only in the chapter that it has open. It has another
  // chapter open if the previous page ends the previous chapter, or if it has
  // found the first page of the next chapter.
  goal = CountedGoal(route_.Previous(CurrentPage()));
  return finder_.CanSetBefore(goal);
}

// ---- Finding the first page of the next chapter ahead ----

bool BookViewer::NextChapterWanted() const noexcept {
  // The finder closes the chapter shown for this, so NextPageWork() first
  // finishes or pauses the page count.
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
  // A page that the reader has seen keeps its lines. The viewer has no count in
  // the faces of a body class that it is trying.
  if (leg.asShown || text_.TryingBody()) {
    return leg.goal;
  }
  return preparation_.CountedGoal(leg.goal, false).value_or(leg.goal);
}

bool BookViewer::AlignStep(const core::Deadline& deadline) noexcept {
  if (tour_.On() || !drawAhead_ || chrome_.Room() == 0 || sleep_.Requested() || asShown_ || text_.TryingBody()) {
    return false;
  }
  switch (preparation_.AlignStep(shelf_, finder_.Wanted(), fromWhereLeft_, deadline)) {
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
  // Only the line below a page shows the count.
  if (chrome_.Room() == 0 || !drawAhead_ || phase_ != Phase::kIdle || asked_ != Asked::kNothing || !input_.Empty() ||
      !page_.HasText() || needsShow_ || sleep_.Requested()) {
    return false;
  }
  return preparation_.CanCount(page_.Chapter(), page_.Next(), kCountPerPageUs);
}

void BookViewer::DrawAheadStep(const core::Deadline& deadline) noexcept {
  const std::size_t chapter = finder_.AheadChapter();
  // The first page of the next chapter needs the count of that chapter. Loading
  // it drops the count of the chapter shown, which the viewer loads again if
  // the reader turns back. So load it only if the chapter has a key. Without a
  // key, the viewer cannot look for a count on the card.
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
  if (!preparation_.DrawStep(deadline, memory_.Pictures(), panel_, display_, draw)) {
    PanelFailed();
  }
}

void BookViewer::TakeDrawnAhead(DrawnAhead drawn) noexcept {
  page_ = BookPage::OfText(finder_.Chapter(), finder_.Page());
  times_.ahead = preparation_.Work();
  switch (drawn) {
    case DrawnAhead::kDrawing:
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
  // The page is complete. The panel continues from the part that it has written
  // ahead.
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
      if (asked_ != Asked::kNothing || !input_.Empty() || background_.HoldsBundle() ||
          (libraryAsked_ && contents_.Reading())) {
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
    case Phase::kNoteEnd:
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
      // Presses wait until the panel has shown the menu. Until then there is
      // nothing to do, and the end of the refresh ends the loop's pause
      // (hw::WaitForTurn()).
      return panel_.WorkWaiting() || contents_.Reading() ||
             (menuShown_ && (!input_.Empty() || menu_.RedrawDue() || preparation_.Saving()));
    case Phase::kSleepScreen:
      // While the panel refreshes the screen for sleep, the end of the refresh
      // ends the loop's pause.
      return preparation_.Saving() || ((includeWaiting || !memory_.PictureJobWillWake()) && sleep_.WorkWaiting());
  }
  return false;
}

bool BookViewer::Idle() const noexcept {
  if (state_ == State::kFailed || state_ == State::kAsleep) {
    return true;  // The viewer does nothing more.
  }
  if (state_ != State::kReady || recovery_.Down() || sleep_.Requested() || needsShow_ || display_.Busy() ||
      display_.WaitingForTurn() || !panel_.Idle() || HasWork(true)) {
    return false;
  }
  const bool waits = phase_ == Phase::kIdle || phase_ == Phase::kFootnote || (phase_ == Phase::kMenu && menuShown_);
  if (!waits) {
    return false;
  }
  // HasWork() covers the work that can run now. A save that is not due yet also
  // prevents light sleep, because a restart would lose the place. An import
  // that is not due yet does not prevent it.
  return !tour_.Waiting() && !progress_.Pending();
}

void BookViewer::Tick() noexcept {
  if (state_ != State::kReady) {
    return;
  }
  const std::uint64_t now = clock_.NowUs();
  const core::Deadline foreground{clock_, WorkPolicy::Foreground(now), pendingInput_};
  const core::Deadline background{clock_, WorkPolicy::Background(now), pendingInput_};
  // The panel's deadline to switch off its voltages must run even during a long
  // import or picture.
  if (display_.WaitingForTurn()) {
    // Opposite presses can cancel the pending page. Keep the voltages on only
    // while a press waits or the viewer prepares the next page.
    const bool canceled = phase_ == Phase::kIdle && asked_ == Asked::kNothing && input_.Empty();
    if (sleep_.Requested() || canceled || phase_ == Phase::kImporting) {
      display_.Hurry();
    }
    display_.Tick(now);
  }
  // Nothing may read the bundle while an import ahead commits a chapter, or
  // while the shelf opens the bundle again after a failed commit. A press waits
  // for those few steps.
  if (background_.HoldsBundle()) {
    TakeWaiting();
    ImportAheadStep(background);
    return;
  }
  // While the panel is down, the viewer waits for a press. An import continues.
  if (recovery_.Down() && phase_ == Phase::kIdle) {
    StartPanelAgain(now);
    return;
  }
  TakeWaiting();
  // Sleep and an opposite press cancel an import for which the reader is
  // waiting. Any other request waits for the page.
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
      // If the viewer skipped a page on the way, AfterImport() shows that page,
      // timed from this press.
      press_ = pressAsked_;
      pressAsked_ = {};
      stream_.SendText("book: a press the other way cancels the chapter's import");
      GiveUpImport();
      return;
    }
  }
  if (asked_ != Asked::kNothing &&
      (phase_ == Phase::kOpeningBook || phase_ == Phase::kSeeking || phase_ == Phase::kPaging ||
       phase_ == Phase::kDrawing || phase_ == Phase::kPicturing || (phase_ == Phase::kShowing && panel_.Writing())) &&
      TakeOver()) {
    return;
  }
  const auto tickPanel = [this, &foreground](bool hurried) {
    BN_TRACE_PROFILE_SCOPE(kSpanViewerPanel);
    return panel_.Tick(foreground.until, hurried);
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
      if (libraryAsked_ && contents_.Reading()) {
        contents_.ReadUntil(foreground);
        return;
      }
      // A page that the panel is writing ahead does not delay a request. The
      // panel continues if the request is for that page, and stops when the
      // viewer draws another.
      if ((!busy || panel_.WritingAhead()) && (TakeAskedAhead() || TakeAsked())) {
        return;
      }
      // A save can take as long as a whole turn, so return and check for input
      // before any work ahead.
      if (SaveWhenDue(now)) {
        return;
      }
      Goal before;
      switch (NextRestWork(before, busy)) {
        case RestWork::kLayOutAfter: {
          BN_TRACE_PROFILE_SCOPE(kSpanViewerLayoutAhead);
          finder_.AheadStep(page_.Chapter(), page_.Next(), background);
          return;
        }
        case RestWork::kDrawAfter:
          DrawAheadStep(background);
          return;
        case RestWork::kSaveCount:
          SaveCountStep();
          return;
        case RestWork::kCount: {
          if (LoadCountStep(page_.Chapter(), page_.Layout())) {
            return;
          }
          BN_TRACE_PROFILE_SCOPE(kSpanViewerCount);
          preparation_.CountStep(page_.Chapter(), page_.Layout(), background);
          return;
        }
        case RestWork::kFindNextChapter: {
          BN_TRACE_PROFILE_SCOPE(kSpanViewerLayoutAhead);
          finder_.NextChapterStep(background);
          return;
        }
        case RestWork::kLayOutBefore: {
          BN_TRACE_PROFILE_SCOPE(kSpanViewerLayoutBefore);
          finder_.BeforeStep(before, background);
          return;
        }
        case RestWork::kImport:
          ImportAheadStep(background);
          return;
        case RestWork::kTour:
          // Time the page from this turn, as from a press.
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
        BookOpened(foreground);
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
      if (!footnotes_.IsOpen() && AlignStep(foreground)) {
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

    case Phase::kNoteEnd: {
      using Ending = FootnoteStack::Ending;
      switch (core::RunSlice(foreground, Ending::kMore, [this] { return footnotes_.EndStep(finder_); })) {
        case Ending::kMore:
          return;
        case Ending::kFound:
          FootnoteFound();
          return;
        case Ending::kNeedsWhole:
          Looked(finder_.NeedsWhole());
          return;
        case Ending::kNotRead:
          Looked(finder_.DrawingFailed());
          return;
      }
      return;
    }

    case Phase::kDrawing: {
      if (!footnotes_.IsOpen() && LoadCountStep(page_.Chapter(), page_.Layout())) {
        return;
      }
      BN_TRACE_PROFILE_SCOPE(kSpanViewerDraw);
      using Drawing = PagePreparation::Drawing;
      const auto drawing =
          core::RunSlice(foreground, Drawing::kMore, [this] { return DrawStep(page_.Chapter(), page_.Layout()); });
      const std::uint64_t after = clock_.NowUs();
      times_.drawnUs += after - now;
      if (drawing == Drawing::kNotRead) {
        // Handle this as a failed read by the finder: CardFailed().
        Looked(finder_.DrawingFailed());
      } else if (drawing == Drawing::kDone) {
        Drawn();
      }
      return;
    }

    case Phase::kPicturing: {
      BN_TRACE_PROFILE_SCOPE(kSpanViewerPictures);
      const bool more = memory_.Pictures().MakeUntil(foreground);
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
          if (footnotes_.IsOpen()) {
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
          // The panel needs no rows now, so use the time to lay out the next
          // page.
          if (AheadWanted()) {
            const auto start = clock_.NowUs();
            if (start < foreground.until) {
              BN_TRACE_PROFILE_SCOPE(kSpanViewerLayoutAhead);
              finder_.AheadStep(page_.Chapter(), page_.Next(),
                                {clock_, WorkPolicy::Background(start, foreground.until), pendingInput_});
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
            // The panel needs no rows now.
            contents_.ReadUntil(foreground);
            return;
          case ui::GlyphPanel::Turn::kIdle:
          case ui::GlyphPanel::Turn::kWorking:
            return;
        }
        return;
      }
      // An action or sleep can release faces or draw, so wait until the panel
      // is at rest.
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
        // A press may open Contents, so presses wait until its entries are
        // read.
        contents_.ReadUntil(foreground);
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
      SleepStep(foreground);
      return;

    case Phase::kImporting:
      // The panel writes the import note between the steps of the import.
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
        // The note's refresh can continue after the viewer has freed its
        // memory. This call advances the refresh.
        static_cast<void>(panel_.Busy(now));
      }
      SaveWhenDue(now);
      BN_TRACE_PROFILE_SCOPE(kSpanViewerImport);
      // If the import waits for the panel to write the note, end the slice. The
      // panel writes it in the next turns.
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

// ---- The screen for sleep ----

void BookViewer::BeginSleep() noexcept {
  footnotes_.CloseAll();
  // The viewer begins an abandoned import again after waking. Without PSRAM,
  // the screen for sleep may need the memory of the importer.
  if (background_.InChapter()) {
    stream_.SendText("book: sleep abandons the import ahead");
  }
  DropImportAhead();
  if (state_ != State::kReady) {
    return;
  }
  diagnostics_.SampleMemory("before_sleep");
  // Apply the choices on the Text page before the save.
  menu_.Apply();
  SaveWhereLeft();
  menu_.Close();
  // Drop the waiting presses. Otherwise a press could replace the page while
  // the viewer draws it again for the band.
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

void BookViewer::SleepStep(const core::Deadline& deadline) noexcept {
  BN_TRACE_PROFILE_SCOPE(kSpanViewerSleep);
  switch (sleep_.Step(SleepPage(), deadline)) {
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
          .wake = desk_.wake,
          .batteryEmpty = desk_.batteryEmpty};
}

// ---- Finding a page ----

void BookViewer::Go(const Goal& goal, std::string_view id) noexcept {
  // Before a run begins, an import ahead searches for its first chapter. Cancel
  // that search. It begins again when the reader next stays on a page. This
  // does not end a run, so a run between two chapters keeps the importer.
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
    // Allow the next search one retry. Do not reset this after kPage, because
    // the viewer still has to read the card to draw the page. If the card
    // always failed at that point, the viewer would otherwise search forever.
    cardRetried_ = false;
  }
  if (footnotes_.IsOpen() && (found == PageFinder::Found::kNotAgain || found == PageFinder::Found::kNoChapter ||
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
      NotOpenedNote(NotOpened::kPageNotSet, "the finder could not lay out the page again");
      return;
    case PageFinder::Found::kCardFailed:
      CardFailed();
      return;
  }
}

void BookViewer::CardFailed() noexcept {
  if (!cardRetried_) {
    // A card can fail one read and succeed at the next.
    cardRetried_ = true;
    shelf_.MendFile();
    stream_.SendText("book: the viewer could not read the card: it searches for the page once more");
    finder_.Again();
    phase_ = Phase::kSeeking;
    return;
  }
  cardRetried_ = false;
  if (footnotes_.IsOpen()) {
    MissingFootnote();
    return;
  }
  if (!displayed_.CanReturn(shelf_.Book())) {
    // The panel shows no page of this book that could stay.
    NotOpenedNote(NotOpened::kUnreadable, "the viewer could not read the card");
    return;
  }
  if (finder_.Wanted().direction == 0 || displayed_.Covered()) {
    // The menu or a note covers the page, and drawing it again needs the card.
    NotOpenedNote(NotOpened::kPageNotRead, "the viewer could not read the card");
    return;
  }
  // Keep the page shown and the saved place. A page of another chapter here
  // would change the saved place.
  BackToShown();
  stream_.SendText("book: the viewer could not read the card: it keeps the page shown");
  tour_.MoveOn();
}

void BookViewer::Stay() noexcept {
  SetBodyClass(text_.Current().body);
  if (!page_.Exists() && fromWhereLeft_) {
    // A search from the saved place goes only forward. After the importer has
    // made the book again, that chapter and all later ones can have nothing to
    // show, although earlier ones do.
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
  if (AtEndOfBook()) {
    ShowEnd();
    return;
  }
  if (needsShow_ || displayed_.Covered()) {
    // The viewer skipped or abandoned a page for this request, or a menu or a
    // note covers the page shown. Return to the last page on the route, with
    // the same lines. Call Go() and not BeginPage(), which can call this
    // function again through Looked().
    if (const Leg* leg = route_.Back()) {
      asShown_ = leg->asShown;
      Go(leg->goal, IdOf(leg->asked));
      return;
    }
    // If the route has no such page, show the page shown again, without a press
    // to time it from.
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
  footnotes_.CloseAll();
  core::LogLine line;
  line.Text("book: ").Text(shelf_.Name()).Text(": nothing to show (").Text(why).Text(")");
  stream_.SendText(line.View());
  notOpenedWhy_ = why;
  // Without a page, the buttons that turn pages do nothing, and closing the
  // menu opens the book again.
  page_ = BookPage::None(page_.Chapter(), Note::kBookNotOpened, {.notOpened = plain});
  needsShow_ = false;
  finder_.ForgetPage();
  DrawAndShowNote();
}

void BookViewer::LookForCard() noexcept {
  // The new card may hold another version of the same book.
  preparation_.ResetCount();
  const core::StorageStatus found = storage_.Start();
  if (found != core::StorageStatus::kOk) {
    core::LogLine line;
    line.Text("book: found no memory card (").Text(core::StorageStatusName(found)).Text(")");
    stream_.SendText(line.View());
  }
}

void BookViewer::ShowNote(Note note, const epub::BundleChapter& record) noexcept {
  // The note of a refused chapter replaces the whole chapter. The
  // note of a chapter that was cut short follows its last line.
  page_ = BookPage::OfNote(finder_.Chapter(), note, {.chapter = ReasonOf(record.reason)},
                           note == Note::kCutShort ? finder_.End() : ChapterPlace{});
  DrawAndShowNote();
}

void BookViewer::DrawAndShowNote() noexcept {
  SetBodyClass(text_.Current().body);
  memory_.Pictures().Clear();
  finder_.MakeRoomForScreen();
  // Make the words from page_, because a press can return to an earlier note.
  noteWords_ = WordsOf(page_.Note(), page_.Reason(), page_.Chapter(), shelf_.Chapters(), shelf_.Name());
  menuDrawer_.DrawNote(noteWords_.title, noteWords_.text, panel_, Margin());
  ShowDrawn();
}

// ---- Importing a chapter for which the reader waits ----

void BookViewer::BeginImport() noexcept {
  preparation_.InterruptSection();
  const std::size_t chapter = finder_.Wanted().chapter;
  if (background_.InChapter() && importer_.Chapter() == chapter) {
    // The import ahead has already begun this chapter, so the reader waits only
    // for the rest.
    GoOnAtPress();
    return;
  }
  if (ImportingAhead()) {
    // Both kinds of import use the same importer.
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
  // If the shelf still has to open the bundle again, ForegroundImport::End()
  // does that after this import.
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
    // A refresh needs the glyph list only until the panel has written the page.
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
  // Some results need another step in the same turn. The importer opens the
  // EPUB as soon as it has memory, and borrows the bundle as soon as the finder
  // has closed it.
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
  // The note is obsolete, so the panel stops writing it.
  if (importNoteOn_ && panel_.Writing()) {
    panel_.GiveUp();
  }
  importNoteOn_ = false;
  if (foreground_.Canceled()) {
    footnotes_.CloseAll();
    if (!displayed_.CanReturn(shelf_.Book())) {
      // The panel shows no page of the book to return to.
      phase_ = Phase::kIdle;
      return;
    }
    // Return to the last page that the viewer skipped, if there is one.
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
    if (footnotes_.IsOpen()) {
      MissingFootnote();
      return;
    }
    ShowNotImported();
    return;
  }
  // The imported text can change the body class, so apply it before laying out
  // the chapter.
  if (!footnotes_.IsOpen()) {
    SetBodyClass(layout::BodyClassOf(shelf_.Bundle().Totals()));
  }
  finder_.Again();
  phase_ = Phase::kSeeking;
}

void BookViewer::AfterMaking() noexcept {
  // The note is obsolete, so the panel stops writing it.
  if (importNoteOn_ && panel_.Writing()) {
    panel_.GiveUp();
  }
  importNoteOn_ = false;
  if (foreground_.Canceled()) {
    // Only sleep cancels this, and the book has no page to return to.
    phase_ = Phase::kIdle;
    return;
  }
  if (foreground_.Failed()) {
    if (importer_.NotZip()) {
      NotOpenedNote(NotOpened::kNotABook, BookImporter::FailureName(BookImporter::Failure::kNotZip));
      return;
    }
    ShowBookNotImported();
    return;
  }
  // Open the book as usual, but do not make the bundle a second time if it is
  // still unusable.
  madeBook_ = true;
  if (const std::string_view why = shelf_.BeginReopen(); !why.empty()) {
    NotOpenedNote(NotOpened::kUnreadable, why);
    return;
  }
  phase_ = Phase::kOpeningBook;
}

void BookViewer::ShowBookNotImported() noexcept {
  // Without a page, the buttons that turn pages do nothing, and closing the
  // menu tries again.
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
  // A note shown at once may precede a short import, so it uses a fast refresh.
  // If the page after it is in another chapter, that page uses a half refresh,
  // which clears the traces of both.
  panel_.Show(atOnce ? ui::GlyphPanel::Change::kTurn : ui::GlyphPanel::Change::kAnew);
  fastSelectionPending_ = false;
  importNoteOn_ = true;
  foreground_.NoteDrawn();
  displayed_.Cover();
  stream_.SendText(line.View());
}

void BookViewer::ShowNotImported() noexcept {
  page_ = BookPage::OfNote(importer_.Chapter(), Note::kNotImported, {.notImported = importer_.Why()});
  DrawAndShowNote();
}

// ---- Changing the book's body class ----

bool BookViewer::CanChangeBody(Asked asked) const noexcept {
  // Keep one layout while presses return along skipped pages.
  if (phase_ != Phase::kIdle || !page_.Exists() || memory_.Out() || !shelf_.Bundle().IsOpen()) {
    return false;
  }
  // If the two pages meet inside a block, the line there may begin earlier in
  // the new faces. Other requests have no adjacent page to meet.
  if (asked == Asked::kNextPage) {
    return page_.Next().into == 0;
  }
  if (asked == Asked::kPreviousPage) {
    return page_.First().into == 0;
  }
  return true;
}

void BookViewer::SetBodyClass(layout::BodyClass body) noexcept {
  if (text_.Body() == body) {
    return;
  }
  finder_.Forget();
  preparation_.Discard();
  text_.TryBody(body);
}

void BookViewer::AcceptBodyClass() noexcept {
  if (text_.KeepBody()) {
    preparation_.LeaveCount();
    route_.ForgetHistory();
  }
}

// ---- Importing ahead ----

bool BookViewer::ImportAheadWanted(std::uint64_t now, bool busy) const noexcept {
  if (phase_ != Phase::kIdle || asked_ != Asked::kNothing || !input_.Empty() || sleep_.Requested() ||
      recovery_.Down() || busy) {
    return false;
  }
  // After a run, the finder opens the chapter shown again without a delay.
  if (background_.Reseating()) {
    return true;
  }
  // The viewer imports ahead from a page of text, and from the note of a
  // chapter that was refused or cut short.
  if (!page_.Exists() || needsShow_ || foreground_.Making() ||
      (page_.Note() != Note::kNone && page_.Note() != Note::kRefused && page_.Note() != Note::kCutShort) ||
      !background_.MayRun(page_.Chapter())) {
    return false;
  }
  // The reader needs the rest of the chapter shown a page or two later, so
  // import it without the delay.
  const bool atOnce = tour_.Running() || finder_.HasStart(page_.Chapter()) || background_.ForRestOf(page_.Chapter());
  return now >= restSinceUs_ + (atOnce ? 0 : kImportAheadAfterUs);
}

void BookViewer::ImportAheadStep(const core::Deadline& deadline) noexcept {
  BN_TRACE_PROFILE_SCOPE(kSpanViewerImportAhead);
  using Work = reader::ImportAhead::Work;
  const Work work = background_.Step(page_.Chapter(), keptAhead_ == KeptPage::kShown, deadline);
  // The run can commit the last chapter before a press ends it. The page drawn
  // ahead then still shows an estimated percentage, so discard it.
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
      ReseatStep(deadline);
      return;
  }
}

void BookViewer::BeginImportAhead() noexcept {
  preparation_.InterruptSection();
  // Down goes directly from the last page to the next chapter only if the
  // chapter shown is whole. A chapter that was cut short has a note after its
  // last page.
  aheadEnd_.reset();
  if (page_.Note() == Note::kNone && finder_.HasOpen(page_.Chapter()) &&
      finder_.OpenRecord().state == epub::ChapterState::kWhole) {
    aheadEnd_ = finder_.End();
  }
  // The panel can show a page from its spare plane without the finder. A page
  // with picture boxes also needs the memory that the importer gets. Bitmaps
  // are in memory that the viewer keeps.
  if (memory_.GivesUp() && preparation_.Written() && memory_.Pictures().Count() == 0 &&
      finder_.AheadSet(page_.Chapter(), page_.Next())) {
    keptPage_ = BookPage::OfText(finder_.AheadChapter(), finder_.AheadPage());
    keptAhead_ = KeptPage::kReady;
  }
  const bool beside = ImportBuffers().AllocateBeside(clock_, false);
  if (memory_.Out()) {
    // The viewer has freed the finder's memory, and with it the page laid out
    // ahead, even if the importer did not fit.
    preparation_.Discard();
  }
  if (!beside) {
    // A failure ahead shows no note.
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
  // The press leads to the first page of the chapter being imported, or to the
  // next page if that is the chapter shown. AfterImport() makes the finder
  // search for it.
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
  // The time until the import note counts from this press.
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
  // Without PSRAM, the finder closed the chapter shown to free its memory. Open
  // it again, so that the finder can lay out the pages around the page shown. A
  // press does this with its own search, and sleep does not need it. With
  // PSRAM, the finder may have the next chapter open with its first page laid
  // out, which must stay.
  if (page_.HasText() && !finder_.HasOpen(page_.Chapter()) && !finder_.AheadSet(page_.Chapter(), page_.Next()) &&
      phase_ == Phase::kIdle && asked_ == Asked::kNothing && !sleep_.Requested() && !recovery_.Down()) {
    preparation_.Discard();
    finder_.Go({.chapter = page_.Chapter(), .entry = Entry::kDown, .place = page_.First(), .direction = 0});
    background_.Reseat();
  }
}

void BookViewer::ReseatStep(const core::Deadline& deadline) noexcept {
  // Stop when the chapter is open. The panel already shows the page, so its
  // lines are not needed, and the pager stays free for other pages.
  (void)core::RunSlice(deadline, true, [this] {
    const PageFinder::Found found = finder_.SeekStep();
    if (finder_.HasOpen(page_.Chapter())) {
      background_.CancelSearch();
      return false;
    }
    if (found != PageFinder::Found::kSeeking) {
      // Lay out nothing ahead. The next press searches for its page as usual.
      background_.CancelSearch();
      core::LogLine line;
      line.Text("book: chapter ")
          .Number(page_.Chapter() + 1)
          .Text(": the finder could not open it again after the import ahead");
      stream_.SendText(line.View());
      return false;
    }
    return true;
  });
}

void BookViewer::PageFound() noexcept {
  if (footnotes_.IsOpen()) {
    FootnoteFound();
    return;
  }
  if (text_.TryingBody()) {
    const Goal& goal = finder_.Wanted();
    const auto& page = finder_.Page();
    // A block can begin inside a table row, so check where the pages meet. If
    // they overlap or leave a gap, search again in the old faces.
    const bool down = goal.entry == Entry::kDown && goal.direction > 0 && page.first != goal.place;
    const bool up = goal.entry == Entry::kUp && page.next != goal.place;
    if (goal.chapter == page_.Chapter() && (down || up)) {
      SetBodyClass(text_.Current().body);
      finder_.Again();
      phase_ = Phase::kSeeking;
      return;
    }
    AcceptBodyClass();
  }
  page_ = BookPage::OfText(finder_.Chapter(), finder_.Page());
  // A waiting press can still skip this page at the start of the next turn,
  // before the viewer draws it (TakeOver()).
  times_.picturedUs = 0;
  preparation_.CheckPage(page_.Chapter(), page_.Layout());
  BeginDrawing(page_.Chapter(), page_.First());
  phase_ = Phase::kDrawing;
}

// ---- Drawing the page ----

void BookViewer::BeginDrawing(std::size_t chapter, layout::ChapterPlace first) noexcept {
  auto lines = finder_.Lines();
  if (footnotes_.IsOpen()) {
    lines = footnotes_.NoteLines(lines);
  } else {
    chrome_.Begin(chapter, finder_.OpenRecord(), first);
  }
  drawer_.Begin(finder_.Reader(), chapter, lines,
                {.panel = panel_, .bitmaps = memory_.BitmapBytes(), .pictures = memory_.Pictures()}, Margin(),
                static_cast<std::uint16_t>(Margin() + chrome_.Room()), text_.Current().pageHeight);
}

PagePreparation::Drawing BookViewer::DrawStep(std::size_t chapter, const layout::ChapterPage& page) noexcept {
  using Drawing = PagePreparation::Drawing;
  if (!footnotes_.IsOpen() &&
      (chrome_.Step() || (chrome_.Room() != 0 && preparation_.RestoreSectionStep(shelf_, chapter, chrome_.Titles(),
                                                                                 page, kSectionRestoreUs)))) {
    return Drawing::kMore;
  }
  if (!drawer_.Step()) {
    return Drawing::kMore;
  }
  if (drawer_.ReadStatus() != epub::SegmentStatus::kOk) {
    chrome_.ForgetTitles();  // The card may also have failed to read the titles from the same file.
    return Drawing::kNotRead;
  }
  panel_.EndPageText();
  if (!footnotes_.IsOpen()) {
    PlaceChrome(chapter, page);
  } else {
    footnotes_.NoteRefersTo(drawer_.TakeFootnotes(), page_.Chapter());
    if (chrome_.Room() != 0) {
      const std::string title = footnotes_.Title();
      const std::string hint = footnotes_.Hint();
      menuDrawer_.DrawPageChrome({.head = title, .page = {}, .chapter = hint, .battery = {}, .progress = {}}, panel_,
                                 Margin());
    }
  }
  return Drawing::kDone;
}

void BookViewer::PlaceChrome(std::size_t chapter, const layout::ChapterPage& page) noexcept {
  PageChrome::Page about{.first = page.first};
  lastDrawn_ = chapter + 1 == shelf_.Chapters() && finder_.HasOpen(chapter) &&
               finder_.OpenRecord().state == epub::ChapterState::kWhole && page.next == finder_.End();
  if (const auto end = drawer_.Through(); end && finder_.HasOpen(chapter)) {
    // The last page ends with the chapter, even if its last line ends before
    // the chapter's last character.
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
  if (footnotes_.IsOpen()) {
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
  // A fast refresh is enough within a chapter. The refresh policy can also
  // allow one for a book chosen in the library, or for a turn from one chapter
  // to another. An import note in between prevents both. A menu in between
  // prevents only the fast refresh between chapters.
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
  displayedBody_ = text_.Current().body;
  displayed_.Record(shelf_.Book(), page_, chrome_.DrawnEntry(), chrome_.DrawnProgress());
  if (page_.HasText()) {
    footnotes_.PageRefersTo(drawer_.TakeFootnotes());
  } else {
    footnotes_.ForgetReferences();
  }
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
  press_ = std::exchange(pressAsked_, {});
  preparation_.AbandonList();
  BeginTimes();
  const FootnoteStack::Search search = footnotes_.Open(index);
  Go(search.goal, search.id);
}

void BookViewer::FootnoteFound() noexcept {
  switch (footnotes_.PageFound(finder_)) {
    case FootnoteStack::Next::kMissing:
      MissingFootnote();
      return;
    case FootnoteStack::Next::kFindStart:
      Go(footnotes_.Start());
      return;
    case FootnoteStack::Next::kFindEnd:
      phase_ = Phase::kNoteEnd;
      return;
    case FootnoteStack::Next::kDraw:
      break;
  }
  const ChapterPlace first = finder_.Page().first;
  BeginDrawing(footnotes_.Chapter(), first);
  core::LogLine line;
  line.Text("book: footnote in chapter ")
      .Number(footnotes_.Chapter() + 1)
      .Text(" at ")
      .Number(first.block)
      .Text("+")
      .Number(first.into);
  stream_.SendText(line.View());
  phase_ = Phase::kDrawing;
}

void BookViewer::ResumeFootnote() noexcept {
  press_ = std::exchange(pressAsked_, {});
  BeginTimes();
  Go(footnotes_.Shown());
}

void BookViewer::MissingFootnote() noexcept {
  const NoteWords words = footnotes_.Missing();
  memory_.Pictures().Clear();
  finder_.MakeRoomForScreen();
  menuDrawer_.DrawNote(words.title, words.text, panel_, MenuMargin());
  stream_.SendText("book: footnote unavailable");
  ShowDrawn();
}

void BookViewer::TakeFootnotePress() noexcept {
  if (input_.DiscardEarlyTap()) {
    return;
  }
  const auto key = input_.PopForPage(stream_, "footnote");
  if (!footnotes_.References().empty() && (key.action == ui::Action::kSelect || key.action == ui::Action::kMenu)) {
    if (key.swipe == ui::Swipe::kDown) {
      input_.SwipedTo(ui::ScreenInput::Destination::kList);
    }
    press_ = key.press;
    menu_.Open(footnotes_.References(), true);
    ShowMenu();
    return;
  }
  const bool next = key.action == ui::Action::kNext || key.action == ui::Action::kNextChapter;
  const bool previous = key.action == ui::Action::kPrevious || key.action == ui::Action::kPreviousChapter;
  if (const auto goal = footnotes_.Turn(next ? 1 : (previous ? -1 : 0), finder_.Page())) {
    press_ = key.press;
    BeginTimes();
    Go(*goal);
    return;
  }
  pressAsked_ = key.press;
  footnotes_.CloseTop();
  if (footnotes_.IsOpen()) {
    ResumeFootnote();
    return;
  }
  phase_ = Phase::kIdle;
  asked_ = menuChanged_ ? Asked::kAgain : Asked::kReturn;
}

// ---- The menu ----

void BookViewer::BeginContents() noexcept {
  // Without a page, the reader cannot choose an entry.
  if (page_.Exists() && shelf_.Bundle().IsOpen()) {
    contents_.Begin(shelf_.Bundle(), page_.Chapter());
  } else {
    contents_.Forget();
  }
}

void BookViewer::OpenMenu() noexcept {
  BeginContents();
  menu_.Open(footnotes_.References());
  menuChanged_ = false;
  ShowMenu();
}

bool BookViewer::AtEndOfBook() const noexcept {
  // The viewer must first show a page that it skipped (needsShow_). A press of
  // another kind acts on the page shown, and a tour continues by itself.
  return !needsShow_ && PageRoute::Forward(route_.LastAsked()) &&
         (asked_ == Asked::kNothing || PageRoute::Forward(asked_)) && !sleep_.Requested() && !tour_.Running();
}

void BookViewer::ShowEnd() noexcept {
  BeginContents();  // So that the library can show the part's title (ShownPart()).
  menu_.OpenEnd(chrome_.BookTitle(), route_.LastAsked() == Asked::kNextPage);
  menuChanged_ = false;
  route_.Clear();
  asked_ = Asked::kNothing;
  pressAsked_ = {};
  stats_.PassEnd();
  // Drops taps until the panel shows the list. The reader means them for the
  // next page, not for a row.
  input_.SwipedTo(ui::ScreenInput::Destination::kList);
  ShowMenu();
}

void BookViewer::ShowMenu() noexcept {
  // The menu reads its contents entries from the bundle, which a failed read
  // may have left unusable.
  shelf_.MendFile();
  memory_.Pictures().Clear();
  finder_.MakeRoomForScreen();
  ui::ScreenText::PageSetter page;
  if (menu_.TextOpen()) {
    // Lay out the sample paragraph in the same way as the book's text.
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
  bool changed = false;
  ui::GlyphPanel::Press last;
  shelf_.MendFile();  // Choosing a contents entry reads the bundle.
  while (!input_.Empty()) {
    // If earlier presses have changed the menu, a touch waits until the panel
    // shows the change. The reader touched the menu that the panel shows now.
    if (changed && input_.TouchNext()) {
      break;
    }
    if (input_.DiscardEarlyTap()) {
      continue;
    }
    const ui::ScreenPress oldest = input_.Pop();
    if (menu_.AtEnd() && oldest.action == ui::Action::kMenu) {
      if (oldest.swipe == ui::Swipe::kDown) {
        input_.SwipedTo(ui::ScreenInput::Destination::kList);
      }
      press_ = oldest.press;
      OpenMenu();
      return;
    }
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
        // This press requests the page, and later presses wait for it.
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
  if (footnotes_.IsOpen()) {
    ResumeFootnote();
    return;
  }
  // Without a chosen book or entry, return to the page that the menu covers.
  if (asked_ != Asked::kBook && asked_ != Asked::kEntry) {
    asked_ = menuChanged_ ? Asked::kAgain : Asked::kReturn;
  }
}

// ---- BookMenu::Owner ----

BookMenu::Chosen BookViewer::MenuChosen() const noexcept {
  const auto entry = displayed_.Entry();
  return {.family = setting_.Family(),
          .size = setting_.Size(),
          .sizes = setting_.Steps(),
          .bodySizes = setting_.BodySizes(),
          .justification = text_.Current().justification,
          .margin = Margin(),
          .mostMargin = text_.MostMargin(),
          .entries = contents_.Count(),
          .entry = entry ? *entry : contents_.Nearest()};
}

std::uint8_t BookViewer::MenuFamilies(draw::FaceRole kind) const noexcept { return setting_.Catalog().Count(kind); }

std::string_view BookViewer::MenuFamilyName(draw::FamilyId family) const noexcept {
  return setting_.Catalog().Name(family);
}

void BookViewer::ClockSet(const core::DateTime& local) noexcept {
  if (!tour_.On()) {
    // The reader can set the clock in the library before the first book opens.
    stats_.StartCalendar(local, clock_.NowUs());
    if (shelf_.Bundle().IsOpen()) {
      shelf_.ReadStats(stats_);
    }
  }
}

void BookViewer::MenuChooseSize(std::uint16_t size) noexcept { TextChosen(text_.ChooseSize(size)); }

void BookViewer::MenuChooseMargin(std::uint16_t margin) noexcept { TextChosen(text_.ChooseMargin(margin)); }

bool BookViewer::MenuChooseFamily(draw::FamilyId family) noexcept {
  const TextChoices::Change change = text_.ChooseFamily(family);
  TextChosen(change);
  return change != TextChoices::Change::kRefused;
}

void BookViewer::MenuChooseJustification(layout::Justification justification) noexcept {
  TextChosen(text_.ChooseJustification(justification));
}

void BookViewer::TextChosen(TextChoices::Change change) noexcept {
  if (change == TextChoices::Change::kNone) {
    return;
  }
  // The count depends on the layout before the choice.
  preparation_.LeaveCount();
  if (change == TextChoices::Change::kLayout) {
    finder_.Forget();
    route_.ForgetHistory();
    menuChanged_ = true;
  }
}

void BookViewer::MenuLibrary() noexcept { libraryAsked_ = true; }

bool BookViewer::LeaveForLibrary() noexcept {
  if (!libraryAsked_ || state_ != State::kReady || sleep_.Requested() || background_.HoldsBundle()) {
    return false;
  }
  if (contents_.Reading()) {
    return false;  // The library names the part of the book shown (ShownPart()).
  }
  // The panel is at rest, because the menu, or Back on a page, requests this
  // change only then. Both have also requested the page shown, for Back from the
  // library.
  if (background_.InChapter()) {
    stream_.SendText("book: the library abandons the import ahead");
  }
  DropImportAhead();
  if (state_ != State::kReady || background_.HoldsBundle()) {
    return false;
  }
  libraryAsked_ = false;
  SaveWhereLeft();
  displayed_.Cover();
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
  // The library reads titles in the memory of the picture buffers.
  memory_.Pictures().GiveBackMemory();
  desk_.Release();
}

void BookViewer::ReclaimDesk() noexcept {
  panel_.UsePictureRows(&memory_.Pictures());
  panel_.UseBitmaps(memory_.BitmapBytes());
  // The library used the pictures for the covers of other books.
  if (shelf_.Bundle().IsOpen()) {
    memory_.Pictures().Book(shelf_.Bundle(), shelf_.EpubPath());
  }
}

void BookViewer::Resume(std::optional<std::string_view> chosen, const core::InputEvent& event) noexcept {
  ReclaimDesk();
  preparation_.LeaveCount();
  if (!text_.Apply()) {
    Fail();
    return;
  }
  const ui::GlyphPanel::Press press{.atUs = event.timeUs, .button = event.button};
  if (chosen) {
    settings_.Chosen();
    asked_ = Asked::kNothing;
    pressAsked_ = {};
    press_ = press;
    OpenBook(*chosen, fastBookSelection_ && displayed_.HasText());
  } else {
    // asked_ still holds the request for the page shown, made on leaving the book.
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

void BookViewer::Fail() noexcept {
  stats_.EndPage(clock_.NowUs());
  preparation_.ResetCount();
  shelf_.File().Close();
  state_ = State::kFailed;
}

void BookViewer::PanelFailed() noexcept {
  footnotes_.CloseAll();
  stats_.Pause(clock_.NowUs());
  if (!recovery_.Down()) {
    stream_.SendText("book: the panel failed: the next press starts it again");
  }
  const bool waiting = PanelRecovery::PressWaiting(!input_.Empty(), asked_, pressAsked_);
  // Close the menu as Back does, which also applies the choices on the Text
  // page. The panel is down, so the viewer can release the faces of the
  // previous choice.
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
    // The import continues. Showing its page then fails again.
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
    // A failed panel has already stopped its controller, so the device can
    // sleep without more commands to it.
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
