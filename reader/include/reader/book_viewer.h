#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "core/clock.h"
#include "core/date_time.h"
#include "core/display.h"
#include "core/input.h"
#include "core/work_slice.h"
#if defined(BN_PICTURE_JOBS) || defined(BN_IMPORT_JOBS)
#include "core/job.h"
#endif
#include "books/book_note.h"
#include "books/book_notes.h"
#include "books/book_page.h"
#include "books/book_progress.h"
#include "books/book_shelf.h"
#include "books/book_tour.h"
#include "books/card_paths.h"
#include "books/displayed_page.h"
#include "books/footnote_stack.h"
#include "books/foreground_import.h"
#include "books/import_ahead.h"
#include "books/menu_contents.h"
#include "books/page_finder.h"
#include "books/page_history.h"
#include "books/page_route.h"
#include "books/reading_stats.h"
#include "books/shelf_importer.h"
#include "books/work_policy.h"
#include "core/memory_probe.h"
#include "core/power.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/memory_budget.h"
#include "layout/chapter_lines.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/hyphenator.h"
#include "reader/book_menu.h"
#include "reader/import_memory.h"
#include "reader/page_chrome.h"
#include "reader/page_drawer.h"
#include "reader/page_memory.h"
#include "reader/page_preparation.h"
#include "reader/panel_recovery.h"
#include "reader/reading_progress.h"
#include "reader/sleep_drawer.h"
#include "reader/text_choices.h"
#include "reader/viewer_diagnostics.h"
#include "reader/viewer_sleep.h"
#include "settings/battery_level.h"
#include "settings/device_settings.h"
#include "settings/reader_settings.h"
#include "settings/settings_session.h"
#include "ui/actions.h"
#include "ui/desk.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/screen.h"
#include "ui/screen_input.h"

namespace bn::reader {

// The screen that shows a book, one page at a time. docs/book-viewer.md
// explains how it works.
//
// The viewer finds, draws, and shows the pages that the reader requests. It
// also prepares pages and imports chapters ahead, shows the menu and the
// footnotes, and saves where the book was left. The screen switcher
// (app/screen_switcher.h) owns the viewer, and the desk, the shelf, and the
// settings session that the viewer shares with the library.
//
// First call the functions that are marked "Call before Start()". Then call
// Start() once. If CurrentState() is then kReady and CardBlocked() is false,
// open a book with BeginReading(). Then pass each event to OnInput(), and call
// Tick() in each turn of the loop. After each Tick(), check LeaveForLibrary(),
// and NextBookAsked() on a tour.
//
// If a book or the card fails, the viewer shows a note and stays kReady. If the
// panel fails, the viewer waits for a press and restarts the panel. The viewer
// becomes kFailed if it cannot continue, and logs the reason.
//
// If an import needs the memory, the viewer frees its buffers, and spans from
// BitmapBytes() and GlyphBytes() become invalid.
//
// Used by one task.
class BookViewer final : public ui::Screen, private BookMenu::Owner, private DeviceSettings::ClockListener {
 public:
  static constexpr std::string_view kFolder = BookShelf::kFolder;
  // The folder of the files that hold where each book was left.
  static constexpr std::string_view kPlaces = BookShelf::kPlaces;
  // The folder of the picture cache.
  static constexpr std::string_view kPictures = kPicturesFolder;

  enum class State : std::uint8_t {
    kNotStarted,
    kReady,
    kFailed,  // The viewer cannot continue.
    kAsleep,
  };

  using Note = BookNote;

  using NotOpened = reader::NotOpened;

  using NotImported = ShelfImporter::NotImported;

  // The maker that the viewer records in each bundle that it makes.
  static constexpr std::string_view kMadeBy = "book viewer";

  // The text size before the settings are read.
  static constexpr std::uint16_t kFirstSize = TextChoices::kFirstSize;
  // The most lines on a page.
  static constexpr std::size_t kMostLines = PageFinder::kMostLines;
  // The most faces that the finder leaves held when it begins a page. If more
  // are held, it releases them all.
  static constexpr std::size_t kKeptFaces = PageFinder::kKeptFaces;
  // The size of the memory for the bitmaps of a page.
  static constexpr std::size_t kBitmapBytes = PageMemory::kBitmapBytes;
  // The time that Tick() spends on work for which the reader is waiting.
  static constexpr std::uint64_t kSliceUs = WorkPolicy::kForegroundUs;
  // The most time, over all turns, that a page waits for the saved counts of
  // the other documents in its section.
  static constexpr std::uint64_t kSectionRestoreUs = 30'000;
  // The time that Tick() spends on work ahead. A press may have to wait for
  // this long.
  static constexpr std::uint64_t kAheadSliceUs = WorkPolicy::kBackgroundUs;
  // The time from showing a page to saving its place. The viewer does not save
  // pages that the reader turns past more quickly.
  static constexpr std::uint64_t kSaveAfterUs = ReadingProgress::kSaveAfterUs;
  // The default for SleepAfter().
  static constexpr std::uint64_t kSleepAfterUs = 600'000'000;
  // The time that the reader waits for an import before the viewer shows a note
  // about it.
  static constexpr std::uint64_t kImportNoteAfterUs = 1'000'000;
  // How far from the chapter shown the viewer imports chapters ahead.
  using ImportReach = reader::ImportAhead::Reach;
  static constexpr ImportReach kImportAheadReach = ImportReach::kRestOfBook;
  // The time without a press or a new page before the viewer imports ahead.
  // Quick page turns would otherwise start imports that the next press
  // abandons. A tour does not wait.
  static constexpr std::uint64_t kImportAheadAfterUs = 2'000'000;
  // The most time that the viewer counts pages while it shows one page. The
  // limit leaves time for imports and light sleep.
  static constexpr std::uint64_t kCountPerPageUs = kImportAheadAfterUs;
  // The number of pages shown that the viewer remembers, so that Up can show
  // them with the same lines.
  static constexpr std::size_t kPagesRemembered = PageHistory::kCapacity;
  // The most presses that can wait.
  static constexpr std::size_t kMostWaiting = ui::ScreenInput::kCapacity;
  // The most pages on a route (PageRoute): the pages that the reader's presses
  // skip, and the pending page.
  static constexpr std::size_t kMostLegs = PageRoute::kCapacity;

  using Placed = ui::GlyphPanel::Placed;

  // The desk, the shelf, the settings session, and the text of
  // `defaultLanguage` must outlast the viewer. Start() starts the desk. The
  // viewer uses `defaultLanguage` for a book that names no language. `margin`
  // is the default space around the text on each side, in pixels, and the
  // margin of the menu. `budget` limits the memory of the importer
  // (epub/memory_budget.h).
  BookViewer(ui::Desk& desk, BookShelf& shelf, SettingsSession& settings, core::Clock& clock, core::Storage& storage,
             core::TraceStream& stream, std::string_view defaultLanguage, std::uint16_t margin,
             const epub::MemoryBudget& budget = epub::kBudgetWithoutPsram);
  ~BookViewer() override;
  BookViewer(const BookViewer&) = delete;
  BookViewer& operator=(const BookViewer&) = delete;

  // Makes the viewer turn pages without presses, to time them
  // (docs/book-tour.md). After the tour, the buttons work as usual. Call before
  // Start().
  void Tour() noexcept { tour_.Begin(); }
  // Overrides the saved alignment until the reader chooses one in the menu. The
  // saved alignment stays unchanged until then. Call before Start().
  void Justify(layout::Justification justification) noexcept { text_.Give(justification); }
  layout::Justification Justification() const noexcept { return text_.Current().justification; }
  SleepScreen SleepScreenChosen() const noexcept { return settings_.Device().SleepScreenChosen(); }
  bool TourDone() const noexcept { return tour_.Done(); }
  // Makes the viewer free the memory of its pages before each import. A device
  // without PSRAM needs this, because it does not have enough memory for both
  // the pages and the importer. Without this call, the viewer frees memory only
  // if it cannot allocate the importer. Call before Start().
  void GiveUpMemoryToImport() noexcept { memory_.GiveUpToImport(); }
#ifdef BN_TEST_PAGE_RESTORE
  void FailDrawerRestore() noexcept { memory_.FailDrawerRestore(); }
#endif
  // Records heap samples in profiling builds when the viewer allocates, lends,
  // or takes back memory, opens a book, or goes to sleep. `probe` must outlast
  // the viewer.
  void ObserveMemory(core::MemoryProbe& probe) noexcept { diagnostics_.ObserveMemory(probe); }
  // Turns drawing ahead on or off. The default is on. Tests turn it off to read
  // the page shown from Lines() and Glyphs(). The viewer then also does not
  // count pages, or prepare the previous page or the next chapter. Call before
  // Start().
  void DrawAhead(bool on) noexcept { drawAhead_ = on; }
#ifdef BN_PICTURE_JOBS
  // Call before Start(). `jobs` must outlast the viewer.
  void UseJobs(core::JobExecutor& jobs) noexcept { jobs_ = &jobs; }
#endif
#ifdef BN_IMPORT_JOBS
  void UseImportJobs(core::JobExecutor& jobs) noexcept { importer_.UseJobs(jobs); }
#endif
  // For tests: `ready` returns whether the finder may lay out the next page
  // during a refresh. Null always allows it.
  using LayoutReady = bool (*)() noexcept;
  void LayoutDuringRefresh(LayoutReady ready) noexcept { layoutDuringRefresh_ = ready; }
  // Sets how far the viewer imports ahead, for tests. Call before Start().
  void ImportAhead(ImportReach reach) noexcept { background_.SetReach(reach); }
  // Turns the lines above and below a page on or off. The default is on. Call
  // before Start().
  void ShowPageChrome(bool on) noexcept { chrome_.Show(on); }
  // Sets the input that the viewer checks between two steps of work that the
  // reader waits for. If an event is waiting there, the viewer ends the turn
  // early, so that the application can pass the event on. `input` must outlast
  // the viewer.
  void WatchInput(const core::Input& input) noexcept { pendingInput_ = &input; }
  // Sets the battery level that the line above a page shows. The line shows
  // none without it, or while it has no percentage. `level` must outlast the
  // viewer.
  void ShowBattery(const BatteryLevel* level) noexcept { chrome_.UseBattery(level); }
  // Allows a fast refresh for the first page of a book chosen in the library.
  void UseFastBookSelection(bool allow) noexcept { fastBookSelection_ = allow; }
  // Allows a fast refresh for a turn from a page of one chapter to a page of
  // another.
  void UseFastChapters(bool allow) noexcept { fastChapters_ = allow; }
  // Sets whether the menu labels the buttons under the panel.
  void UseButtonRow(bool has) noexcept { menu_.UseButtonRow(has); }
  // Sets the name and serial number that About shows.
  void NameDevice(std::string_view name, std::string_view serialNumber) noexcept {
    menu_.DescribeDevice({.name = name, .serialNumber = serialNumber, .fonts = &desk_.fonts});
  }
  // Returns what NameDevice() set, for the About list of the settings screen.
  AboutDevice DeviceNamed() const noexcept { return menu_.DeviceDescribed(); }
  void SetPowerControls(core::PowerControls controls) noexcept {
    menu_.OfferSleep(controls.key == core::PowerKey::kWakeOnly);
    desk_.wake = controls.wake;
  }
  bool TakeSleepRequest() noexcept override { return menu_.TakeSleepRequest(); }
  bool ButtonRow() const noexcept { return menu_.ButtonRow(); }
  // Sets the time without a press or touch after which the application puts the
  // device to sleep, in microseconds, or 0 for never. Call before Start().
  void SleepAfter(std::uint64_t us) noexcept { sleepAfterUs_ = us; }
  // Returns the height, in pixels, by which the line above a page shortens the
  // text, or 0 if the page has no such line. The line below has the same
  // height.
  std::uint16_t PageChromeRoom() const noexcept { return chrome_.Room(); }

  void Start() noexcept override;
  void OnInput(const core::InputEvent& event) noexcept override;
  void Tick() noexcept override;
  void Sleep() noexcept override;
  bool Resting() const noexcept override { return state_ == State::kAsleep || state_ == State::kFailed; }
  bool WorkWaiting() const noexcept override;
  // Returns whether the viewer waits only for a press. The panel is then at
  // rest, no work ahead is left to do now, and the place and settings are
  // saved. Also returns true if the viewer has failed.
  bool Idle() const noexcept override;
  // Returns whether the panel has shown a page or a note, or has failed. A note
  // that the viewer is preparing a book or chapter does not count.
  bool ReadyForTouch() const noexcept override { return shown_ != 0 || recovery_.Down(); }
  bool WantsLightSleep() const noexcept override { return true; }
  std::uint64_t SleepAfterUs() const noexcept override { return tour_.Running() ? 0 : sleepAfterUs_; }

  // Returns the statistics for a screen that shows them while the viewer is
  // paused. Returns null on a tour, and while the importer commits a chapter,
  // because that screen must not use the card then.
  ReadingStats* SharedStatistics() noexcept { return tour_.On() || importer_.Committing() ? nullptr : &stats_; }
  ReadingStats::Snapshot Statistics() const noexcept { return stats_.Read(clock_.NowUs()); }
  State CurrentState() const noexcept { return state_; }
  // Returns the name of the open book, or of the book chosen last.
  const std::string& BookName() const noexcept { return shelf_.Name(); }
  // HasPage() returns whether the viewer shows or prepares a page or a note of
  // a chapter. The others describe that page: its chapter, the place of its
  // first line, and the place of the line after its last.
  bool HasPage() const noexcept { return page_.Exists(); }
  std::size_t Chapter() const noexcept { return page_.Chapter(); }
  layout::ChapterPlace First() const noexcept { return page_.First(); }
  layout::ChapterPlace Next() const noexcept { return page_.Next(); }
  // Returns which note that page is, if any. The other two return the words of
  // the last note drawn.
  Note PageNote() const noexcept { return page_.Note(); }
  const std::string& NoteTitle() const noexcept { return noteWords_.title; }
  std::string_view NoteText() const noexcept { return noteWords_.text; }
  // The state of imports, for tests. Importing() returns whether the reader is
  // waiting for one. MemoryGivenUp() and PagesGivenUp() count how often the
  // viewer freed all of its page memory, and the part without the panel's
  // buffers. WhyNotImported() returns the reason of the last failure.
  bool Importing() const noexcept { return phase_ == Phase::kImporting; }
  std::size_t ChaptersImported() const noexcept { return importer_.ChaptersImported(); }
  std::size_t BooksMade() const noexcept { return importer_.BooksMade(); }
  std::size_t MemoryGivenUp() const noexcept { return memory_.MemoryGivenUp(); }
  std::size_t PagesGivenUp() const noexcept { return memory_.PagesGivenUp(); }
  const std::string& ImportTitle() const noexcept { return importTitle_; }
  NotImported WhyNotImported() const noexcept { return importer_.Why(); }
  // The state of imports ahead, for tests. ImportingAhead() returns whether the
  // importer is allocated for one.
  bool ImportingAhead() const noexcept { return background_.Active(); }
  std::size_t ChaptersImportedAhead() const noexcept { return background_.Imported(); }
  std::size_t ImportsAheadAbandoned() const noexcept { return background_.Abandoned(); }
  // Returns whether the next work ahead is to count the pages of the chapter.
  bool Counting() const noexcept {
    Goal before;
    return NextPageWork(before) == RestWork::kCount;
  }
  // Returns why the viewer cannot open the book or show its page, if PageNote()
  // is kBookNotOpened.
  NotOpened WhyNotOpened() const noexcept { return page_.Reason().notOpened; }
  // The number of pages that the panel has shown in full, and the number of
  // places saved.
  std::size_t Shown() const noexcept { return shown_; }
  std::size_t PlacesSaved() const noexcept { return shelf_.PlacesSaved(); }
  // The size and the kind of typeface of the text.
  std::uint16_t Size() const noexcept { return setting_.Size(); }
  draw::FaceRole Role() const noexcept { return text_.Current().kind; }
  // Returns whether the panel showed the grays of the last page.
  bool GrayShown() const noexcept { return panel_.GrayShown(); }
  // The page that the viewer is drawing, or drew last. With drawing ahead on,
  // this can be the next page.
  std::span<const layout::ChapterLine> Lines() const noexcept { return finder_.Lines(); }
  std::span<const Placed> Glyphs() const noexcept { return panel_.Glyphs(); }
  std::uint16_t PageWidth() const noexcept { return panel_.PageWidth(); }
  std::uint16_t PageHeight() const noexcept { return panel_.PageHeight(); }
  // Keeps the margin from the constructor until the reader changes it, in place
  // of the saved margin. Call before Start().
  void UseGivenMargin() noexcept { settings_.UseGivenMargin(); }
  std::uint16_t Margin() const noexcept { return text_.Margin(); }
  // Returns the margin of the menu and the notes about importing, which the
  // reader cannot change.
  std::uint16_t MenuMargin() const noexcept { return text_.DefaultMargin(); }
  // Sets a source of paragraphs for tests, and returns the measure of the
  // installed faces for comparison. Call before the first page. `source` must
  // outlast the viewer.
  layout::FaceMeasure& UseParagraphSource(layout::ParagraphSource& source) noexcept {
    finder_.UseParagraphSource(source);
    return measure_;
  }

  void UseSizeDensity(std::uint16_t density) noexcept { settings_.UseSizeDensity(density); }

  // Sets the source of faces for the book's text. Reserves `pictureBytes` bytes
  // of the memory for bitmaps for the glyphs of `source` (GlyphBytes()). Call
  // before Start(), so that the saved size can use the range of the source.
  // `source` must outlast the last page on the panel.
  void UseRunFaces(layout::RunFaceSource& source, std::size_t pictureBytes = 0) noexcept {
    measure_.UseRunFaces(source);
    memory_.ReserveGlyphBytes(pictureBytes);
  }
  std::span<std::uint8_t> GlyphBytes() noexcept { return memory_.GlyphBytes(); }

  // Sets a scalable face for paragraphs. Call before Start(), so that the saved
  // size can use its range. The panel needs the matching glyph source before
  // the viewer draws.
  void UseParagraphFace(layout::ParagraphFace& face) noexcept { setting_.UseParagraphFace(face); }

  const layout::FaceSetting& Setting() const noexcept { return setting_; }
  // Returns whether the reader has chosen Books and the viewer is ready to
  // leave. If so, the viewer has saved the place and released the desk. The
  // switcher calls Resume() to return.
  bool LeaveForLibrary() noexcept;
  // Returns whether the viewer is still saving a page count. While the library
  // shows, the switcher calls SaveCountStep() until the save is done.
  bool SavingCount() const noexcept { return preparation_.Saving(); }
  void SaveCountStep() noexcept;
  bool Touring() const noexcept { return tour_.On(); }
  void BeginReading(std::string_view name) noexcept { OpenBook(name); }
  // Returns whether the tour needs another book, once for each request. The
  // switcher then calls BeginReading() with the next book, or EndTour() if
  // there is none.
  bool NextBookAsked() noexcept { return tour_.TakeBookAsked(); }
  // Ends the tour. `status` is the result of listing the books.
  void EndTour(core::StorageStatus status) noexcept { tour_.End(status, stream_); }
  void ReleaseDesk() noexcept;
  // Returns how much of the open book ends with the page shown, if the viewer
  // knows that.
  std::optional<BookProgress::Share> ShownShare() const noexcept {
    return displayed_.CanReturn(shelf_.Book()) ? displayed_.Share() : std::nullopt;
  }
  // Returns the title of the part of the open book that the page shown is in,
  // or an empty string if the viewer does not know it. The viewer must have
  // read the contents, as it does when the menu opens.
  std::string ShownPart() noexcept {
    const std::optional<std::size_t> entry = displayed_.CanReturn(shelf_.Book()) ? displayed_.Entry() : std::nullopt;
    return entry ? contents_.Label(*entry) : std::string();
  }
  // The library prepares its covers with these two. Until Resume(), they can
  // hold pictures of other books.
  PagePictures& Pictures() noexcept { return memory_.Pictures(); }
  std::span<std::uint8_t> BitmapBytes() noexcept { return memory_.BitmapBytes(); }
  bool CardBlocked() const noexcept { return storage_.Blocked(); }
  bool SleepPending() const noexcept { return sleep_.Requested(); }
  void StopForCard() noexcept;
  void RetryCard() noexcept;
  void Resume(std::optional<std::string_view> chosen, const core::InputEvent& event) noexcept;
  std::optional<core::InputEvent> NextInput() noexcept { return input_.NextInput(); }

  // The state of the menu, for tests: the list or the page of controls that it
  // shows.
  bool MenuOpen() const noexcept { return menu_.IsOpen(); }
  const ui::Menu& TheMenu() const noexcept { return menu_.TheMenu(); }
  std::string ShownMenuTitle() const { return menu_.ShownTitle(); }
  std::size_t ShownMenuCount() const { return menu_.ShownCount(); }
  std::string ShownMenuLabel(std::size_t index) const { return menu_.ShownLabel(index); }
  ui::MenuText ShownMenuText(std::size_t index) const { return menu_.ShownText(index); }
  std::size_t ShownMenuMark() const noexcept { return menu_.ShownMark(); }
  // Return where the menu drew its parts, and where its page of controls drew
  // its rows.
  const ui::MenuDrawer::Spots& ShownMenuSpots() const noexcept { return menu_.Spots(); }
  const ui::PartSpots& ShownPageSpots() const noexcept { return menu_.PageSpots(); }
  bool TextOpen() const noexcept { return menu_.TextOpen(); }
  bool LightOpen() const noexcept { return menu_.LightOpen(); }
  std::uint8_t LightShown() const noexcept { return menu_.LightAt(); }

 private:
  enum class Phase : std::uint8_t {
    kIdle,
    kOpeningBook,  // The shelf is opening the bundle.
    kSeeking,      // The finder is finding and opening a chapter.
    kPaging,       // The finder is laying out the page.
    kNoteEnd,      // The viewer is finding where the footnote on top ends.
    kDrawing,      // The drawer is placing the page's glyphs.
    kPicturing,    // The viewer is preparing the page's pictures.
    kShowing,      // The panel is showing the page.
    kFootnote,     // The panel shows a footnote over the page.
    kMenu,         // The panel shows the menu, or is about to.
    kImporting,    // The reader waits for a chapter or a bundle (ForegroundImport).
    kSleepScreen,  // ViewerSleep prepares the final screen and puts the panel to sleep.
  };

  // Whether the panel's spare plane holds the next page during an import ahead.
  // The panel can show it from there only once.
  enum class KeptPage : std::uint8_t { kNone, kReady, kShown };

  using Asked = PageRoute::Asked;
  using Leg = PageRoute::Leg;
  using DrawnAhead = PagePreparation::DrawnAhead;

  using Goal = PageFinder::Goal;
  using Entry = PageFinder::Entry;

  PageRoute::Page CurrentPage() const noexcept {
    return {.chapter = page_.Chapter(),
            .first = page_.First(),
            .next = page_.Next(),
            .note = page_.Note() != Note::kNone,
            .sameLayout = !text_.TryingBody(),
            .line = preparation_.LineToKeep(page_.Chapter(), page_.Layout())};
  }

  void ReclaimDesk() noexcept;
  // Reads the settings and chooses the faces. Called at the start and for a new
  // card.
  void StartCard() noexcept;
  void OpenBook(std::string_view name, bool fastSelection = false) noexcept;
  // Continues after the shelf has opened the bundle, or failed to.
  void BookOpened(const core::Deadline& deadline) noexcept;
  // Saves the place and settings, and begins the screen for sleep. Call once
  // the panel is at rest. For the band, the viewer first draws the page shown
  // again if the panel's list does not hold it.
  void BeginSleep() noexcept;
  void SleepStep(const core::Deadline& deadline) noexcept;
  SleepDrawer::Page SleepPage() noexcept;
  // Saves the place, the settings, and the statistics. Without `force`, the
  // shelf saves the statistics only if their next checkpoint is due. Does
  // nothing on a tour.
  void SaveWhereLeft(bool force = true) noexcept;
  // Calls SaveWhereLeft() if the delay after the page shown has passed, the
  // panel is at rest or down, and the importer is not committing a chapter.
  // Returns whether it saved.
  bool SaveWhenDue(std::uint64_t now) noexcept;
  // Reads the settings again if the viewer could not read them at the start.
  // Returns whether it read them this time, so that the caller can open the
  // book that they name.
  bool RetrySettings() noexcept;
  // Returns what `action` requests on a page: nothing for Back.
  static Asked AskedOf(ui::Action action) noexcept;
  // Returns the id of the chosen contents entry if `asked` is kEntry, or an
  // empty string.
  std::string_view IdOf(Asked asked) const noexcept;
  // Moves the oldest waiting press into `asked_`, unless a request is pending
  // or the menu or a footnote is open.
  void TakeWaiting() noexcept;
  // Adds a press to the queue, and then calls TakeWaiting(). If the panel is
  // down, requests a restart instead.
  void AddWaiting(const ui::ScreenPress& waiting) noexcept;
  // Passes the waiting presses to the menu in order, and then shows the menu
  // once if they changed it.
  void TakeMenuPresses() noexcept;
  // FootnoteStack (books/footnote_stack.h) decides which page of a note to
  // find, and where a press leads. The viewer finds, draws, and shows that
  // page.
  void BeginFootnote(std::size_t index) noexcept;
  // Does what the stack requires for the page that the finder found
  // (FootnoteStack::Next).
  void FootnoteFound() noexcept;
  // Shows the top note's last page again, after the menu or another note over
  // it has closed.
  void ResumeFootnote() noexcept;
  void MissingFootnote() noexcept;
  void TakeFootnotePress() noexcept;
  // Acts on `asked_`, if the viewer can do that now. Returns false if nothing
  // was requested, the request has to wait, or it leads to no page.
  bool TakeAsked() noexcept;
  // Begins the page of `leg`, and abandons a pending page. Uses the page
  // prepared ahead if it is the same.
  void BeginPage(const Leg& leg, DrawnAhead drawn) noexcept;
  // Clears the times that the page's log lines report.
  void BeginTimes() noexcept;
  // Handles a press while a page is pending. Returns false if the press has to
  // wait.
  bool TakeOver() noexcept;
  // BackToShown() abandons the pending page and returns to the page shown.
  // ShowShownAgain() draws that page again after a menu or an import note has
  // covered it. ShownAgain() returns the goal that finds it: with the same
  // lines, or around the same place if the menu changed the layout.
  void BackToShown() noexcept;
  void ShowShownAgain() noexcept;
  Goal ShownAgain() const noexcept;
  // Adds the page shown to the history. Skips a note, which has no lines.
  void RememberShown() noexcept;
  // The work that the viewer does ahead of a press, in order of priority.
  // NextPageWork() returns the first work that is needed, from kLayOutAfter to
  // kLayOutBefore. For kLayOutBefore, it sets `before` to the goal of the
  // previous page. NextRestWork() also considers kImport and kTour.
  enum class RestWork : std::uint8_t {
    kNone,
    kLayOutAfter,
    kDrawAfter,
    kSaveCount,
    kCount,
    kFindNextChapter,
    kLayOutBefore,
    kImport,
    kTour
  };
  // Returns whether the viewer has work to do. `includeWaiting` includes work
  // that waits for a worker: the device must then stay awake, but the loop can
  // pause, because the worker wakes it.
  bool HasWork(bool includeWaiting) const noexcept;
  RestWork NextPageWork(Goal& before) const noexcept;
  // Tick() and HasWork() both use this, so the loop pauses only if no work is
  // left.
  RestWork NextRestWork(Goal& before, bool busy) const noexcept;

  // Returns whether the viewer may try another body class for the page that
  // `asked` requests. For the next or the previous page, the new layout must be
  // able to begin or end at the same line as the page shown.
  bool CanChangeBody(Asked asked) const noexcept;
  // SetBodyClass() makes the finder try a class. AcceptBodyClass() keeps the
  // class, and discards the page count and the history of the old one.
  void SetBodyClass(layout::BodyClass body) noexcept;
  void AcceptBodyClass() noexcept;

  // These return whether the viewer should do one kind of work ahead now. They
  // do not check the work that NextPageWork() puts first. BeforeWanted() also
  // sets the goal of the previous page.
  bool AheadWanted() const noexcept;
  bool BeforeWanted(Goal& goal) const noexcept;
  bool CountWanted() const noexcept;
  bool NextChapterWanted() const noexcept;
  // Does one step of loading the saved count of `chapter`, which holds `page`.
  // Returns false when nothing is left to load.
  bool LoadCountStep(std::size_t chapter, const layout::ChapterPage& page) noexcept;
  // Returns the goal of the counted page that holds the line of `leg`
  // (PagePreparation::CountedGoal()). If the reader has seen the page before,
  // or there is no such page, returns the goal of `leg`.
  Goal CountedGoal(const Leg& leg) const noexcept;
  // Loads or makes the count that CountedGoal() needs once the chapter is open.
  // Returns false when the pager can lay out the page.
  bool AlignStep(const core::Deadline& deadline) noexcept;
  bool DrawAheadWanted() const noexcept;
  void DrawAheadStep(const core::Deadline& deadline) noexcept;
  // Shows the page drawn ahead. If the page is not finished, first completes
  // the drawing.
  void TakeDrawnAhead(DrawnAhead drawn) noexcept;
  // Go() begins a search for the page of `goal`, or for `id` in its chapter.
  // Looked() acts on the result of a step of the finder.
  void Go(const Goal& goal, std::string_view id = {}) noexcept;
  void Looked(PageFinder::Found found) noexcept;
  // Allows the card one failure for the next search (CardFailed()).
  void BeginAttempts() noexcept;
  // Begins to draw the page that the finder found.
  void PageFound() noexcept;
  // Handles a search that found no page: shows the end of the book, or keeps or
  // restores the page shown.
  void Stay() noexcept;
  // Handles a failed read of the book. The first time, searches for the page
  // once more. The second time, keeps the page shown, or shows a note if the
  // panel shows no page of the book.
  void CardFailed() noexcept;
  // Shows a note with no page of the book. The note states `plain`, and the log
  // states `why`.
  void NotOpenedNote(NotOpened plain, std::string_view why) noexcept;
  // Starts storage again, to find a card that someone has put in. Storage
  // changes nothing if the same card still answers. This call can block for up
  // to two attempts to start a card if there is none (docs/storage.md).
  void LookForCard() noexcept;
  // Shows `note` for the chapter that the finder looked for. `record` holds the
  // reason.
  void ShowNote(Note note, const epub::BundleChapter& record) noexcept;
  // Draws and shows the note that `page_` describes.
  void DrawAndShowNote() noexcept;

  // Imports the chapter that the finder needs, while the reader waits.
  // ForegroundImport decides the steps. The viewer provides the memory, closes
  // the finder before the shelf lends its file, and then shows the page or a
  // note.
  void BeginImport() noexcept;
  // Makes the bundle of the book that the reader chose, in the same steps.
  // AfterMaking() then opens the book, or shows why there is no bundle.
  void BeginMaking() noexcept;
  void AfterMaking() noexcept;
  void ShowBookNotImported() noexcept;
  ImportMemory ImportBuffers() noexcept;
  void ImportStep() noexcept;
  void HandleImport(ForegroundImport::Work work) noexcept;
  void AfterImport() noexcept;
  void GiveUpImport() noexcept;
  // Shows the note that the viewer is preparing a chapter or a book. `atOnce`
  // shows it with a fast refresh, before the viewer frees the panel's memory.
  void ShowImportNote(bool atOnce) noexcept;
  void ShowNotImported() noexcept;

  // ImportAhead decides the steps of an import ahead and the effect of a press
  // on it. The viewer provides the memory, turns the pages, and connects the
  // finder again after a run.
  bool ImportAheadWanted(std::uint64_t now, bool busy) const noexcept;
  void ImportAheadStep(const core::Deadline& deadline) noexcept;
  void BeginImportAhead() noexcept;
  bool TakeAskedAhead() noexcept;
  void ShowKeptAhead() noexcept;
  void ContinueAheadAtPress() noexcept;
  void GoOnAtPress() noexcept;
  void DropImportAhead() noexcept;
  void EndImportAhead(bool abandon) noexcept;
  void AfterImportAhead() noexcept;
  // Opens the chapter shown again in the finder, after an import ahead that
  // used the finder's memory.
  void ReseatStep(const core::Deadline& deadline) noexcept;
  void BeginDrawing(std::size_t chapter, layout::ChapterPlace first) noexcept;
  // Does one step of drawing a page: its titles and percentage, its text, and
  // then the lines above and below it.
  PagePreparation::Drawing DrawStep(std::size_t chapter, const layout::ChapterPage& page) noexcept;
  void PlaceChrome(std::size_t chapter, const layout::ChapterPage& page) noexcept;
  // Logs what happened to each picture of the page.
  void SayPictures() noexcept;
  // Prepares the page's pictures, if it has any, and then shows it.
  void Drawn() noexcept;
  void ShowDrawn() noexcept;
  void Finished() noexcept;
  // Stops the viewer for good.
  void Fail() noexcept;
  // Closes the menu, drops the waiting presses and the pending page, and waits
  // for a press. An import continues.
  void PanelFailed() noexcept;
  // Handles sleep or a press while the panel is down. A press restarts the
  // panel and requests the page.
  void StartPanelAgain(std::uint64_t now) noexcept;

  // OpenMenu() opens the menu over the page shown. ShowMenu() draws and shows
  // it in its current state. CloseMenu() requests the page shown again, or the
  // book, entry, or footnote that the reader chose.
  void OpenMenu() noexcept;
  void ShowMenu() noexcept;
  // Begins to read where the contents entries are in the bundle. Tick()
  // continues this while the panel shows the menu.
  void BeginContents() noexcept;
  // Returns whether the viewer opens the end of the book after a search that
  // found no page. A press for the next page or the next chapter must have
  // begun the search. A skipped page, another kind of press, a request for
  // sleep, and a tour each prevent it.
  bool AtEndOfBook() const noexcept;
  // Opens the end of the book over the page shown (BookMenu::OpenEnd()).
  void ShowEnd() noexcept;
  void CloseMenu() noexcept;
  // BookMenu::Owner.
  BookMenu::Statistics MenuStatistics() const noexcept override {
    return {.totals = Statistics(), .progress = displayed_.Progress()};
  }
  ReadingStats::Day MenuDay(std::size_t daysAgo) const noexcept override {
    return stats_.DayAt(clock_.NowUs(), daysAgo);
  }
  bool MenuResetStats(ReadingStats::Scope scope) noexcept override {
    return !tour_.On() && !importer_.Committing() && shelf_.ResetStats(stats_, scope);
  }
  void ClockSet(const core::DateTime& local) noexcept override;
  ReadingStats::Week MenuWeek() const noexcept override { return stats_.LastWeek(clock_.NowUs()); }
  void MenuChooseGoal(std::uint8_t minutes) noexcept override { stats_.ChooseGoal(minutes); }
  BookMenu::Chosen MenuChosen() const noexcept override;
  std::uint8_t MenuFamilies(draw::FaceRole kind) const noexcept override;
  std::string_view MenuFamilyName(draw::FamilyId family) const noexcept override;
  void MenuChooseSize(std::uint16_t size) noexcept override;
  void MenuChooseMargin(std::uint16_t margin) noexcept override;
  bool MenuChooseFamily(draw::FamilyId family) noexcept override;
  void MenuChooseJustification(layout::Justification justification) noexcept override;
  void MenuBooks() noexcept override;
  std::string MenuEntryLabel(std::size_t index) noexcept override { return contents_.Label(index); }
  std::size_t MenuEntryDepth(std::size_t index) noexcept override { return contents_.Depth(index); }
  bool MenuChooseEntry(std::size_t index) noexcept override;
  // Handles a choice on the Text page. If it changed the layout, discards the
  // page count, the pages laid out ahead, and the page history.
  void TextChosen(TextChoices::Change change) noexcept;

  // fonts_, measure_, setting_, panel_, and menuDrawer_ refer to parts of this
  // desk.
  ui::Desk& desk_;
  core::Display& display_;
  core::Clock& clock_;
  core::Storage& storage_;
  core::TraceStream& stream_;
  std::string_view defaultLanguage_;

  BookTour tour_;

  bool drawAhead_ = true;
  LayoutReady layoutDuringRefresh_ = nullptr;

  State state_ = State::kNotStarted;
  Phase phase_ = Phase::kIdle;
  Asked asked_ = Asked::kNothing;
  MenuContents::Destination entryAsked_;  // The contents entry that Asked::kEntry leads to.
  std::uint64_t sleepAfterUs_ = kSleepAfterUs;
  ui::GlyphPanel::Press pressAsked_;  // The press that made the request in `asked_`, if any.

  ui::ScreenInput input_;
  const core::Input* pendingInput_ = nullptr;
  PageRoute route_;

  SettingsSession& settings_;
  BookMenu menu_{*this, settings_.Device(), stream_};
  bool libraryAsked_ = false;
  bool menuShown_ = false;
  bool menuChanged_ = false;
  // The open book's table of contents.
  MenuContents contents_{stream_};

  // The open footnotes, and the references on the page or note shown.
  FootnoteStack footnotes_;

  draw::FontImage& fonts_;
  layout::FaceMeasure& measure_;
  layout::FaceSetting& setting_;
  std::unique_ptr<layout::Hyphenator[]> hyphenators_;
  std::size_t hyphenatorCount_ = 0;
  // The body class of the page shown. The viewer returns to it if a press
  // abandons the pending page.
  layout::BodyClass displayedBody_ = layout::BodyClass::kUndetermined;

  BookShelf& shelf_;
  PageChrome chrome_{shelf_, storage_, desk_.drawer};
  TextChoices text_;
  ReadingStats stats_;
  ReadingProgress progress_{shelf_, settings_, clock_};
  PanelRecovery recovery_;

  BookPage page_;                // The page that is shown or pending.
  bool needsShow_ = false;       // The viewer abandoned or skipped it before the panel showed it.
  ui::GlyphPanel::Press press_;  // The press that requested it, if any.
  NoteWords noteWords_;          // The words of the last note drawn.
  DisplayedPage displayed_;
  std::size_t shown_ = 0;

  // Whether the finder repeats the lines of a page that the reader has seen.
  bool asShown_ = false;

#ifdef BN_PICTURE_JOBS
  core::JobExecutor* jobs_ = nullptr;
#endif
  PageMemory memory_;

  PageFinder finder_;

  ui::GlyphPanel& panel_;
  PageDrawer drawer_;
  ui::MenuDrawer& menuDrawer_;
  ViewerSleep sleep_{desk_, finder_, stream_};
  bool lastDrawn_ = false;
  // Whether the page drawn ahead shows an estimated percentage.
  bool estimatedAhead_ = false;
  PagePreparation preparation_{finder_, setting_, clock_, stream_, storage_};

  // The time of each step of the page that is shown or pending.
  ViewerDiagnostics::PageTimes times_;
  ViewerDiagnostics diagnostics_{stream_};

  // Foreground imports and imports ahead share the importer.
  ShelfImporter importer_;
  ForegroundImport foreground_{shelf_, importer_};
  bool importNoteOn_ = false;
  bool cardRetried_ = false;  // Whether the current search is the second attempt after the card failed.
  // Whether the current search began where the book was left.
  bool fromWhereLeft_ = false;
  std::string notOpenedWhy_;  // The log's reason for the last note about the whole book.
  std::string importTitle_;
  reader::ImportAhead background_{shelf_, importer_, clock_, stream_, kImportAheadReach};
  std::uint64_t restSinceUs_ = 0;  // The time of the last press or page shown.
  // The next page, which the viewer can show during an import ahead on a device
  // without PSRAM, and the state of that page.
  KeptPage keptAhead_ = KeptPage::kNone;
  BookPage keptPage_;
  // The end of the chapter shown when the run began, if the chapter was whole.
  std::optional<layout::ChapterPlace> aheadEnd_;
  // Whether the viewer has already made a bundle for this opening of the book.
  bool madeBook_ = false;
  bool fastBookSelection_ = false;
  bool fastChapters_ = false;
  bool fastSelectionPending_ = false;
};

}  // namespace bn::reader
