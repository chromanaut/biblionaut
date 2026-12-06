#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "core/byte_map.h"
#include "core/byte_sink.h"
#include "core/clock.h"
#include "core/crash.h"
#include "core/display.h"
#include "core/input.h"
#include "core/memory_probe.h"
#include "core/power.h"
#include "core/start.h"
#include "core/storage.h"
#include "core/trace.h"
#include "core/trace_stream.h"
#include "reader/device_check.h"
#include "reader/pattern_viewer.h"
#include "reader/power_check.h"
#include "reader/storage_check.h"

namespace bn::reader {

class BookCheck;
class BookViewer;
class DrawingViewer;
class ImportCheck;
class LayoutCheck;
class PagesCheck;
class Screen;
class TextViewer;

// Everything the application needs from the device, as interfaces. Tests
// pass fakes; the real set comes from DefaultServices().
struct Services {
  core::Clock& clock;
  core::TraceSync& traceSync;
  core::ByteSink& serial;
  core::MemoryProbe& memory;
  core::CrashStore& crash;
  // The panel, shown pictures.
  core::Display& display;
  core::Input& input;
  core::Storage& storage;
  // The bytes of the fonts image (draw/font.h); none where there is none.
  core::ByteMap& fonts;
  core::Power& power;
  // Why this run began, to be told at the head of the stream.
  core::StartCause startCause = core::StartCause::kUnknown;
  // How much PSRAM the heap gives an ordinary request (hw::HeapPsramBytes()),
  // which says how much memory an import is given (epub/memory_budget.h).
  std::size_t heapPsramBytes = 0;
};

// The services of the hardware port this build was linked with.
Services DefaultServices() noexcept;

// Trace records the application's ring holds: 4 KB.
inline constexpr std::size_t kTraceRecordCount = 256;

// The application. So far it owns the diagnostics: the tracer every part
// records into, the stream that carries trace, log text and metrics to the
// serial line, and passing on the report of a crash that ended an earlier
// run. In place of a book it shows a test pattern that the buttons step
// through (reader/pattern_viewer.h). It gets storage ready, and does
// nothing with it yet. Reading books comes later.
class App {
 public:
  explicit App(const Services& services) noexcept;
  ~App();

  App(const App&) = delete;
  App& operator=(const App&) = delete;

  // Installs the tracer and announces the stream. If the device kept a
  // report of a crash, starts sending it; Tick() sends the rest. Starts
  // watching the buttons, sets the panel up and puts the first picture of
  // the test pattern on it, which takes some tens of milliseconds, and
  // then gets storage ready while the panel is busy with that. Call once.
  void Start() noexcept;
  bool Started() const noexcept { return started_; }

  // Does the application's periodic work: acting on the buttons, a
  // heartbeat in the trace every second, the metrics (with fresh heap and
  // stack levels) every five, and moving buffered trace records to the
  // serial line. Call it often; it never waits.
  void Tick() noexcept;

  // How long the loop should pause before the next Tick(): kTurnPauseUs,
  // which is how long a button press can wait before it is acted on; or
  // nothing while there is work waiting that can be done now, so that a
  // drawing is not drawn a pause at a time. Even then, a pause at least
  // every kLongestRunUs, for whatever runs only when the application waits:
  // on the device, the idle task, which the watchdog watches.
  static constexpr std::uint64_t kTurnPauseUs = 10'000;
  static constexpr std::uint64_t kLongestRunUs = 250'000;
  std::uint64_t PauseUs() noexcept;
  // Whether there is work waiting that can be done now (Screen::WorkWaiting()).
  bool WorkWaiting() const noexcept;

  // Whether the next Tick() has nothing to get on with: the panel is at
  // rest and no check is at work. Whoever calls Tick() can then make the
  // pause before the next a longer one, and a device that can sleep may
  // sleep through it. Buttons do not come into it: a port wakes its caller
  // when it has an event. Nor does what is waiting to go out on the serial
  // line, which on a device with nothing listening never goes: it is sent
  // at whatever rate the turns come. With a drawing or text viewer in place
  // of the test pattern it is never idle: a Screen says when the device can
  // sleep for good, and not when the panel is at rest between two pictures.
  bool Idle() const noexcept;

  // Sends whatever trace is still buffered, for an orderly exit.
  void Flush() noexcept;

  // Power puts the device to sleep, where it can sleep (core/power.h) and
  // no device check has the button. Once the panel is at rest, with its
  // voltages off and its controller asleep, the trace is sent and the
  // device put to sleep, where a device stays until it starts again. Where
  // that comes back (on the desktop), this says so, and Tick() does nothing
  // more: the run is over.
  bool Asleep() const noexcept { return asleep_; }

  // Microseconds since Start(); 0 before it.
  std::uint64_t UptimeUs() const noexcept;

  const PatternViewer& Viewer() const noexcept { return viewer_; }

  // Has storage put through its paces (reader/storage_check.h): once at
  // start, and again whenever the Power button is pressed, which also
  // looks for a card again if none was found before. Call before Start().
  void CheckStorage() noexcept;
  // The check, if CheckStorage() was called; null otherwise.
  const StorageCheck* StorageChecker() const noexcept { return storageCheck_; }

  // Has every book on the card read from end to end
  // (reader/book_check.h): once at start, and again whenever the Power
  // button is pressed, which also looks for a card again if none was found
  // before. Call before Start(). Not together with CheckStorage(): the two
  // would get in each other's way on the card. With `brief`, each book is
  // opened and none is read through.
  void CheckBooks(bool brief = false) noexcept;
  // The check, if CheckBooks() was called; null otherwise.
  const BookCheck* BookChecker() const noexcept { return bookCheck_; }

  // Has the layout code timed (reader/layout_check.h), and the text on the
  // card set: once at start, and again whenever the Power button is
  // pressed, as the book check is. Call before Start(). Not together with
  // CheckStorage() or CheckBooks(), which would take the card's time while
  // this is being timed.
  void CheckLayout() noexcept;
  // The check, if CheckLayout() was called; null otherwise.
  const LayoutCheck* LayoutChecker() const noexcept { return layoutCheck_; }

  // Has the chapters of the bundles on the card set in pages, each way a
  // reader comes to a page, and timed (reader/pages_check.h): once at
  // start, and again whenever the Power button is pressed, as the book
  // check is. Call before Start(). Not together with the other checks,
  // which would take the card's time while this is being timed.
  void CheckPages() noexcept;
  // The check, if CheckPages() was called; null otherwise.
  const PagesCheck* PagesChecker() const noexcept { return pagesCheck_; }

  // Has every book on the card made a bundle and every chapter of it
  // imported, and timed (reader/import_check.h): once at start, and again
  // whenever the Power button is pressed, as the book check is. The
  // bundles are made in `folder`, or where the check makes them if it is
  // empty. Call before Start(). Not together with the other checks, which
  // would take the card's time while this is being timed.
  void CheckImport(std::string_view folder = {}) noexcept;
  // The check, if CheckImport() was called; null otherwise.
  const ImportCheck* ImportChecker() const noexcept { return importCheck_; }

  // Shows the drawings in `folder` on storage, one at a time, in place of
  // the test pattern (reader/drawing_viewer.h). Storage is then got ready
  // before the panel is, and the first drawing comes up once it is. Call
  // before Start(). Not together with the checks, which would take the
  // card's time while drawings are being read from it.
  // With `tour`, the viewer goes round the drawings twice by itself
  // (DrawingViewer::Tour()).
  void ViewDrawings(std::string_view folder, bool tour = false) noexcept;
  // The viewer, if ViewDrawings() was called; null otherwise.
  const DrawingViewer* DrawingsViewer() const noexcept { return drawingViewer_; }

  // Shows the text of the card's /layout/paragraphs.txt set in the faces of
  // the fonts image (the services' `fonts`), a page at a time, in place of
  // the test pattern (reader/text_viewer.h). Call before Start(). Not
  // together with the checks or the drawing viewer. With `tour`, the viewer
  // goes through the text by itself (TextViewer::Tour()).
  void ViewText(bool tour = false) noexcept;
  // The viewer, if ViewText() was called; null otherwise.
  const TextViewer* TextsViewer() const noexcept { return textViewer_; }

  // Shows the books in the bundles of the card's /pages, a page at a time,
  // set in the faces of the fonts image (the services' `fonts`), in place
  // of the test pattern (reader/book_viewer.h). Call before Start(). Not
  // together with the checks or the other viewers. With `tour`, the viewer
  // goes through some pages of each book by itself (BookViewer::Tour()). It
  // justifies lines as `justify` names to begin with: "ragged", "book" (as
  // the book says) or "justified", and ragged where it names nothing. False,
  // and nothing is shown, for a name that is none of those. It leaves
  // `margin` pixels round a page's text, held to a quarter of the panel's
  // narrower side (BookViewer::MostMargin()), and where that is not given
  // the reader's: 8.
  [[nodiscard]] bool ViewBook(bool tour = false, std::string_view justify = {},
                              std::optional<std::uint32_t> margin = {}) noexcept;
  // The viewer, if ViewBook() was called; null otherwise.
  const BookViewer* BooksViewer() const noexcept { return bookViewer_; }

  // Has a record kept of what the device does with its battery
  // (reader/power_check.h), from the start on. Call before Start(). It
  // goes with any of the other checks, though a check that keeps the
  // device at work leaves little to record; not with the viewers, since
  // the refreshes it records are the test pattern's.
  void CheckPower(const PowerCheck::Settings& settings) noexcept;
  // The check, if CheckPower() was called; null otherwise.
  const PowerCheck* PowerChecker() const noexcept { return powerCheck_; }

 private:
  void SampleMemory() noexcept;
  void SendCrashReport() noexcept;
  void StartStorage() noexcept;
  void BeginChecks() noexcept;
  void OnPower(std::uint64_t pressedAtUs) noexcept;
  void GoToSleep() noexcept;

  Services services_;
  std::array<core::TraceRecord, kTraceRecordCount> traceStorage_{};
  core::Tracer tracer_;
  core::TraceStream stream_;
  PatternViewer viewer_;
  // The checks, each on the heap and only when asked for: the storage
  // check is 9 KB, the book check 109 KB, the layout check 93 KB, the
  // pages check 60 KB, the import check 177 KB (and 20 KB beside it) and
  // the power check 1.6 KB. They are kept twice. These are for telling
  // callers about them,
  StorageCheck* storageCheck_ = nullptr;
  BookCheck* bookCheck_ = nullptr;
  LayoutCheck* layoutCheck_ = nullptr;
  PagesCheck* pagesCheck_ = nullptr;
  ImportCheck* importCheck_ = nullptr;
  PowerCheck* powerCheck_ = nullptr;
  // and these are the same as the application uses them: it reaches a
  // check's code only through DeviceCheck, so that a build which asks for
  // none has none in it.
  std::array<DeviceCheck*, 6> checks_{};
  // In place of the test pattern, if asked for: the drawing viewer, kept
  // twice for the same reason as the checks, and 94 KB of its own memory.
  DrawingViewer* drawingViewer_ = nullptr;
  TextViewer* textViewer_ = nullptr;
  BookViewer* bookViewer_ = nullptr;
  Screen* screen_ = nullptr;
  bool storageReady_ = false;
  std::uint64_t startedAtUs_ = 0;
  std::uint64_t nextHeartbeatUs_ = 0;
  std::uint64_t nextMetricsUs_ = 0;
  std::uint64_t lastPauseUs_ = 0;                   // When PauseUs() last asked for a pause.
  const core::CrashReport* crashReport_ = nullptr;  // Being sent; null when there is none or it is done.
  std::size_t crashSent_ = 0;                       // Bytes of its encoded form sent so far.
  bool started_ = false;
  // Power was pressed to sleep, at this time; and the device was put to sleep.
  bool sleepAsked_ = false;
  std::uint64_t sleepPressedAtUs_ = 0;
  bool asleep_ = false;
};

// Version of this build, for example "0.1.0-dev+5e068ca".
const char* Version() noexcept;

}  // namespace bn::reader
