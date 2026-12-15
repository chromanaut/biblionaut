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
#include "core/light.h"
#include "core/memory_probe.h"
#include "core/power.h"
#include "core/start.h"
#include "core/storage.h"
#include "core/trace.h"
#include "core/trace_stream.h"
#include "reader/battery_level.h"
#include "reader/device_check.h"
#include "reader/pattern_viewer.h"
#include "reader/power_check.h"
#include "reader/storage_check.h"

namespace bn::reader {

class BookCheck;
class BookViewer;
class ControlsViewer;
class DrawingViewer;
class ImportCheck;
class LayoutCheck;
class PagesCheck;
class Screen;
class TextViewer;

// Everything the application needs from the device, as interfaces. Tests
// pass fakes. An entry point passes the services of the hardware layer that
// it links (app::DefaultServices(), app/default_services.h); the reader
// links no hardware layer.
struct Services {
  core::Clock& clock;
  core::TraceSync& traceSync;
  core::ByteSink& serial;
  core::MemoryProbe& memory;
  core::CrashStore& crash;
  // The panel, which shows the pictures.
  core::Display& display;
  core::Input& input;
  core::Storage& storage;
  // The bytes of the fonts image (draw/font.h); empty if there is no image.
  core::ByteMap& fonts;
  core::Power& power;
  // The front light (core/light.h); null on a device without one.
  core::Light* light = nullptr;
  // Why this run began; Start() sends it at the head of the stream.
  core::StartCause startCause = core::StartCause::kUnknown;
  // What the hardware reports of the start beyond its cause
  // (hw::StartDetail()). Start() sends it in a line after the head of the
  // stream, or sends nothing if it is empty. It must outlive the
  // application.
  const char* startDetail = "";
  // How much PSRAM the heap allocates for an ordinary request
  // (hw::HeapPsramBytes()). It sets how much memory an import gets
  // (epub/memory_budget.h).
  std::size_t heapPsramBytes = 0;
};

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

  // Installs the tracer and sends the stream's hello. If the device saved a
  // crash report, starts sending it; Tick() sends the rest. Starts reading
  // the buttons, initializes the panel and sends it the first picture of
  // the test pattern, which takes some tens of milliseconds. Then starts
  // storage while the panel is busy with that picture. Call once.
  void Start() noexcept;
  bool Started() const noexcept { return started_; }

  // Does the application's periodic work: it handles the buttons, records
  // a heartbeat in the trace every second, sends the metrics (with fresh
  // heap and stack levels) every five seconds, and moves buffered trace
  // records to the serial line. On a device whose port knows its battery
  // (core::Power::Model()), it also reads the battery once a minute, works
  // out how much charge is left (reader/battery_level.h), and logs the
  // level whenever it changes. Call it often; it never waits.
  void Tick() noexcept;

  // How often the application reads the battery.
  static constexpr std::uint64_t kBatteryIntervalUs = 60'000'000;
  // How much charge the battery has left; never a level on a device whose
  // port does not know its battery.
  const BatteryLevel& Battery() const noexcept { return battery_; }

  // Returns how long the loop should pause before the next Tick(). That is
  // kTurnPauseUs, the longest a button press waits before the application
  // handles it, or zero while work is waiting that can be done now, so that
  // a drawing does not take one pause per slice of work. Even then, it
  // returns a pause at least every kLongestRunUs, for whatever runs only
  // while the application waits: on the device, the idle task, which the
  // watchdog monitors.
  static constexpr std::uint64_t kTurnPauseUs = 10'000;
  static constexpr std::uint64_t kLongestRunUs = 250'000;
  std::uint64_t PauseUs() noexcept;
  // Whether there is work waiting that can be done now (Screen::WorkWaiting()).
  bool WorkWaiting() const noexcept;

  // Whether the next Tick() has no work to do: the panel is at rest and no
  // check is working. The caller of Tick() can then make the next pause
  // longer, and a device that can sleep may sleep through it. The buttons
  // do not affect the answer: a port wakes its caller when it has an event.
  // Neither does output that waits for the serial line, which never drains
  // on a device with nothing listening: the application sends it at
  // whatever rate the turns come. Where a screen replaces the test pattern,
  // the application is idle only while the screen waits for nothing but a
  // press (Screen::Idle()), which only the book viewer does. Where the
  // device sleeps lightly while the book viewer waits, the application is
  // also not idle while USB power is present or for kAwakeAtStartUs after
  // the start, so that a computer can reach the device.
  bool Idle() const noexcept;

  // How long after its start the application keeps the device awake, where
  // it would otherwise sleep lightly while the book viewer waits for a
  // press: long enough for a computer to reach it after a restart.
  static constexpr std::uint64_t kAwakeAtStartUs = 60'000'000;
  // How often the application logs the light sleep done, where the device
  // sleeps lightly and has slept since it last looked.
  static constexpr std::uint64_t kSleepLogIntervalUs = 60'000'000;
  // Whether the device sleeps lightly while the book viewer waits for a
  // press: the application asked its port at the start, and the port can.
  bool SleepsLightly() const noexcept { return lightSleep_; }

  // Sends whatever trace is still buffered, for an orderly exit.
  void Flush() noexcept;

  // Holding Power puts the device to sleep, if the device can sleep
  // (core/power.h) and no device check owns the button. Once the panel is
  // at rest, with its voltages off and its controller asleep, the
  // application sends the trace and puts the device to sleep, where a
  // device stays until it starts again. Where sleep returns (on the
  // desktop), this returns true and Tick() does nothing more: the run is over.
  bool Asleep() const noexcept { return asleep_; }

  // Microseconds since Start(); 0 before it.
  std::uint64_t UptimeUs() const noexcept;

  const PatternViewer& Viewer() const noexcept { return viewer_; }

  // Tests storage (reader/storage_check.h): once at start, and again
  // whenever the Power button is pressed. A press first starts storage
  // again, which finds a card that someone has put in, or taken out and put
  // back, since the last look. Call before Start().
  void CheckStorage() noexcept;
  // The check, if CheckStorage() was called; null otherwise.
  const StorageCheck* StorageChecker() const noexcept { return storageCheck_; }

  // Reads every book on the card from end to end (reader/book_check.h):
  // once at start, and again whenever the Power button is pressed. A press
  // first starts storage again, as for CheckStorage(). Call before
  // Start(). Do not combine it with CheckStorage(): the two checks would
  // interfere with each other on the card. With `brief`, the check opens
  // each book and reads none of them through.
  void CheckBooks(bool brief = false) noexcept;
  // The check, if CheckBooks() was called; null otherwise.
  const BookCheck* BookChecker() const noexcept { return bookCheck_; }

  // Times the layout code (reader/layout_check.h) and lays out the text on
  // the card: once at start, and again whenever the Power button is
  // pressed, as the book check does. Call before Start(). Do not combine it
  // with CheckStorage() or CheckBooks(), which would use the card while
  // this check is being timed.
  void CheckLayout() noexcept;
  // The check, if CheckLayout() was called; null otherwise.
  const LayoutCheck* LayoutChecker() const noexcept { return layoutCheck_; }

  // Lays out the chapters of the bundles on the card in pages, in each way
  // that someone reading can reach a page, and times the work
  // (reader/pages_check.h): once at start, and again whenever the Power
  // button is pressed, as the book check does. Call before Start(). Do not
  // combine it with the other checks, which would use the card while this
  // check is being timed.
  void CheckPages() noexcept;
  // The check, if CheckPages() was called; null otherwise.
  const PagesCheck* PagesChecker() const noexcept { return pagesCheck_; }

  // Makes a bundle of every book on the card, imports every chapter of it,
  // and times the work (reader/import_check.h): once at start, and again
  // whenever the Power button is pressed, as the book check does. The check
  // makes the bundles in `folder`, or in its default folder if `folder` is
  // empty. Call before Start(). Do not combine it with the other checks,
  // which would use the card while this check is being timed.
  void CheckImport(std::string_view folder = {}) noexcept;
  // The check, if CheckImport() was called; null otherwise.
  const ImportCheck* ImportChecker() const noexcept { return importCheck_; }

  // Shows the drawings in `folder` on storage, one at a time, in place of
  // the test pattern (reader/drawing_viewer.h). Start() then starts storage
  // before the panel, and the first drawing appears once the panel is ready.
  // Call before Start(). Do not combine it with the checks, which would use
  // the card while the viewer reads drawings from it.
  // With `tour`, the viewer shows the drawings twice by itself
  // (DrawingViewer::Tour()).
  void ViewDrawings(std::string_view folder, bool tour = false) noexcept;
  // The viewer, if ViewDrawings() was called; null otherwise.
  const DrawingViewer* DrawingsViewer() const noexcept { return drawingViewer_; }

  // Shows the text of the card's /layout/paragraphs.txt, laid out in the
  // faces of the fonts image (the services' `fonts`), a page at a time, in
  // place of the test pattern (reader/text_viewer.h). Call before Start().
  // Do not combine it with the checks or the drawing viewer. With `tour`,
  // the viewer pages through the text by itself (TextViewer::Tour()).
  void ViewText(bool tour = false) noexcept;
  // The viewer, if ViewText() was called; null otherwise.
  const TextViewer* TextsViewer() const noexcept { return textViewer_; }

  // Shows a page of controls that sets nothing, laid out in the faces of
  // the fonts image (the services' `fonts`), in place of the test pattern
  // (reader/controls_viewer.h). Call before Start(). Do not combine it with
  // the checks or the other viewers.
  void ViewControls() noexcept;
  // The viewer, if ViewControls() was called; null otherwise.
  const ControlsViewer* ControlsShown() const noexcept { return controlsViewer_; }

  // Shows the books in the card's /books, a page at a time,
  // laid out in the faces of the fonts image (the services' `fonts`), in
  // place of the test pattern (reader/book_viewer.h). Call before Start().
  // Do not combine it with the checks or the other viewers. With `tour`,
  // the viewer turns some pages of each book by itself
  // (BookViewer::Tour()). The viewer starts by justifying lines as
  // `justify` names: "ragged", "book" (as the book specifies) or
  // "justified", whatever its settings keep; where `justify` is empty, as
  // its settings keep, and ragged where it keeps none. For any other name,
  // ViewBook() returns false and shows nothing. The viewer leaves `margin`
  // pixels around a page's text, limited to a quarter of the panel's
  // narrower side (BookViewer::MostMargin()). Without `margin`, it leaves
  // the application's default: 8. With `lines` false, its pages have no
  // lines above and below their text (BookViewer::PageLines()).
  [[nodiscard]] bool ViewBook(bool tour = false, std::string_view justify = {},
                              std::optional<std::uint32_t> margin = {}, bool lines = true) noexcept;
  // The viewer, if ViewBook() was called; null otherwise.
  const BookViewer* BooksViewer() const noexcept { return bookViewer_; }

  // Records what the device does with its battery (reader/power_check.h),
  // from the start onward. Call before Start(). It combines with any of the
  // other checks, though a check that keeps the device working leaves
  // little to record. It does not combine with the viewers, since the
  // refreshes it records are the test pattern's.
  void CheckPower(const PowerCheck::Settings& settings) noexcept;
  // The check, if CheckPower() was called; null otherwise.
  const PowerCheck* PowerChecker() const noexcept { return powerCheck_; }

 private:
  void SampleMemory() noexcept;
  void SendCrashReport() noexcept;
  void StartStorage() noexcept;
  void BeginChecks() noexcept;
  // A press of Power (`held` false) runs the checks again, where there are
  // any; Power held (core::InputEventKind::kHold) puts the device to sleep,
  // where there are none.
  void OnPower(std::uint64_t pressedAtUs, bool held) noexcept;
  void GoToSleep() noexcept;
  // Reads the battery, updates its level and logs the level if it changed.
  void ReadBattery() noexcept;
  // Asks the device's port to sleep lightly when the application is idle,
  // and starts the port, which then reads USB power; logs whether it can.
  void StartLightSleep() noexcept;
  // Logs how long the device slept lightly since it last looked, and in how
  // many sleeps, if it slept at all.
  void LogLightSleep(std::uint64_t now) noexcept;

  Services services_;
  std::array<core::TraceRecord, kTraceRecordCount> traceStorage_{};
  core::Tracer tracer_;
  core::TraceStream stream_;
  PatternViewer viewer_;
  // The checks, each allocated on the heap and only when requested: the
  // storage check is 9 KB, the book check 109 KB, the layout check 93 KB,
  // the pages check 60 KB, the import check 177 KB (plus 20 KB that it
  // allocates beside itself) and the power check 1.6 KB. The application
  // stores each one twice. These pointers serve the accessors above,
  StorageCheck* storageCheck_ = nullptr;
  BookCheck* bookCheck_ = nullptr;
  LayoutCheck* layoutCheck_ = nullptr;
  PagesCheck* pagesCheck_ = nullptr;
  ImportCheck* importCheck_ = nullptr;
  PowerCheck* powerCheck_ = nullptr;
  // and these point to the same checks, as the application uses them: it
  // calls a check's code only through DeviceCheck, so that a build that
  // requests no check contains none.
  std::array<DeviceCheck*, 6> checks_{};
  // In place of the test pattern, if requested: the drawing viewer, which
  // the application stores twice for the same reason as the checks, and
  // which itself uses 94 KB of memory.
  DrawingViewer* drawingViewer_ = nullptr;
  TextViewer* textViewer_ = nullptr;
  ControlsViewer* controlsViewer_ = nullptr;
  BookViewer* bookViewer_ = nullptr;
  Screen* screen_ = nullptr;
  bool storageReady_ = false;
  std::uint64_t startedAtUs_ = 0;
  std::uint64_t nextHeartbeatUs_ = 0;
  std::uint64_t nextMetricsUs_ = 0;
  std::uint64_t lastPauseUs_ = 0;                   // When PauseUs() last returned a pause.
  const core::CrashReport* crashReport_ = nullptr;  // The report being sent; null if none, or once all of it is sent.
  std::size_t crashSent_ = 0;                       // Bytes of its encoded form sent so far.
  bool started_ = false;
  // Whether and when Power was pressed to sleep; whether the device is asleep.
  bool sleepAsked_ = false;
  std::uint64_t sleepPressedAtUs_ = 0;
  bool asleep_ = false;
  // The battery's level, and the reading of it: started only on a device
  // whose port knows its battery.
  BatteryLevel battery_;
  bool powerStarted_ = false;  // The power port's Start() has been called, whatever it returned.
  bool batteryStarted_ = false;
  // Whether the device sleeps lightly when the application is idle; whether
  // it must stay awake now, for USB power or the first minute; and what the
  // log of the light sleep last counted, and when.
  bool lightSleep_ = false;
  bool awakeForUsb_ = true;
  core::SleepStats sleepLogged_;
  std::uint64_t sleepLoggedAtUs_ = 0;
  std::uint64_t nextBatteryUs_ = 0;
  // What the log last said of the level.
  bool batteryLogged_ = false;
  std::optional<std::uint8_t> batteryLoggedPercent_;
  BatteryLevel::Basis batteryLoggedFrom_ = BatteryLevel::Basis::kNone;
};

// Version of this build, for example "0.1.0-dev+5e068ca".
const char* Version() noexcept;

}  // namespace bn::reader
