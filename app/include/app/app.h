#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "app/device_check.h"
#include "books/work_policy.h"
#include "core/byte_map.h"
#include "core/byte_sink.h"
#include "core/clock.h"
#include "core/crash.h"
#include "core/display.h"
#include "core/haptics.h"
#include "core/input.h"
#include "core/job.h"
#include "core/light.h"
#include "core/memory_probe.h"
#include "core/power.h"
#include "core/start.h"
#include "core/storage.h"
#include "core/trace.h"
#include "core/trace_stream.h"
#include "core/wall_clock.h"
#include "settings/battery_level.h"
#include "trials/pattern_viewer.h"

namespace bn::ui {
class Screen;
}  // namespace bn::ui

namespace bn::reader {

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
  // The vibration motor's buzz (core/haptics.h); null on a device without
  // one.
  core::Haptics* haptics = nullptr;
  // The clock that keeps the date and the time of day (core/wall_clock.h);
  // null on a device without one.
  core::WallClock* wallClock = nullptr;
  // Optional shared executor. It outlives the app. When supplied, the
  // clock must also be readable by the worker.
  core::JobExecutor* jobs = nullptr;
#ifdef BN_IMPORT_JOBS
  // The same worker, independently enabled for chapter imports.
  core::JobExecutor* importJobs = nullptr;
#endif
  // Whether the device has a row of four buttons below the page
  // (hw::HasButtonRow()), which a menu labels.
  bool buttonRow = false;
  // The maker and the model of the device (hw::DeviceName()), and the number
  // that tells it from others of its model (hw::SerialNumber()), which the
  // menu's About list shows. An empty one has no row. They must outlive the
  // application.
  const char* deviceName = "";
  const char* serialNumber = "";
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
  // Allow the usual fast menu refresh when switching books from the library.
  bool fastBookSelection = false;
  // Show the first page of another chapter as a page turned
  // (BookViewer::UseFastChapters()).
  bool fastChapters = false;
  // Whether a half refresh shows the first page of a book or of the library, in
  // place of a full one.
  bool halfAtStart = false;
  std::uint16_t pixelsPerInch = 217;  // The default simulated panel.
};

// The reader keeps its 4 KiB ring even in a profiling build.
#ifdef BN_DESKTOP_PROFILE
inline constexpr std::size_t kTraceRecordCount = 1024;
#else
inline constexpr std::size_t kTraceRecordCount = 256;
#endif

// The application. So far it owns the diagnostics: the tracer every part
// records into, the stream that carries trace, log text and metrics to the
// serial line, and passing on the report of a crash that ended an earlier
// run. It shows a test pattern that the buttons step through
// (trials/pattern_viewer.h), unless it is given a screen to show in its
// place (Show()), such as the book viewer. It gets storage ready, and
// runs the checks it is given (Add()).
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
  // records to the serial line. On a device whose port has a battery model
  // (core::Power::Model()), it also reads the battery once a minute, works
  // out how much charge is left (settings/battery_level.h), and logs the
  // level whenever it changes. Call it often; it never waits.
  void Tick() noexcept;

  // How often the application reads the battery.
  static constexpr std::uint64_t kBatteryIntervalUs = 60'000'000;
  // How many readings in a row under the port's voltage switch the device
  // off, so that a moment of heavy load does not.
  static constexpr int kLowReadings = 3;
  // How much charge the battery has left; never a level on a device whose
  // port has no battery model.
  const BatteryLevel& Battery() const noexcept { return battery_; }

  // Returns how long the loop should pause before the next Tick(). That is
  // kTurnPauseUs, the longest a button press waits before the application
  // handles it, or zero while work is waiting that can be done now, so that
  // a drawing or a check does not take one pause per slice of work. Even
  // then, it returns a pause at least every kLongestRunUs, for whatever runs
  // only while the application waits: on the device, the idle task, which
  // the watchdog monitors.
  static constexpr std::uint64_t kTurnPauseUs = WorkPolicy::kPauseUs;
  static constexpr std::uint64_t kLongestRunUs = WorkPolicy::kLongestRunUs;
  std::uint64_t PauseUs() noexcept;
  // Whether input, the screen or a device check has work ready now.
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
  // device sleeps lightly while a screen waits, the application is
  // also not idle while USB power is present or for kAwakeAtStartUs after
  // the start, so that a computer can reach the device.
  bool Idle() const noexcept;

  // How long after its start the application keeps the device awake, where
  // it would otherwise sleep lightly while a screen waits for a press: long
  // enough for a computer to reach it after a restart.
  static constexpr std::uint64_t kAwakeAtStartUs = 60'000'000;
  // How often the application logs the light sleep done, where the device
  // sleeps lightly and has slept since it last looked.
  static constexpr std::uint64_t kSleepLogIntervalUs = 60'000'000;
  // Whether the device sleeps lightly while the screen waits for a press:
  // the screen wants it (Screen::WantsLightSleep(), which only the book
  // viewer does), the application asked its port at the start, and the
  // port can.
  bool SleepsLightly() const noexcept { return lightSleep_; }

  // Sends whatever trace is still buffered, for an orderly exit.
  void Flush() noexcept;

  // Holding Power puts the device to sleep, if the device can sleep
  // (core/power.h) and no device check owns the button. Once the panel is
  // at rest, with its voltages off and its controller asleep, the
  // application sends the trace and puts the device to sleep, where a
  // device stays until it starts again. Where sleep returns (on the
  // desktop), this returns true and Tick() does nothing more: the run is over.
  //
  // The application puts the device to sleep by itself, in the same way, once
  // nobody has pressed a button or touched the panel for as long as the screen
  // says (Screen::SleepAfterUs(), which the screen switcher gets from the book
  // viewer). It does not while USB power is present, so that a computer can
  // reach the device, and the count begins again once the power goes.
  //
  // The application also switches the device off by itself, on a device
  // whose port names a voltage for it (core::Power::SwitchOffUnderMv()),
  // once the battery has read under that voltage kLowReadings times in a
  // row, a minute apart, without USB power. The screen goes to sleep first,
  // as when Power is held, so that the book's place is saved, and says that
  // the battery is empty (Screen::SleepOnEmptyBattery()). The application does
  // not do this in a firmware with a check, since the power check has its own
  // rule.
  bool Asleep() const noexcept { return asleep_; }

  // Microseconds since Start(); 0 before it.
  std::uint64_t UptimeUs() const noexcept;

  const PatternViewer& Viewer() const noexcept { return viewer_; }
  // The same viewer, for a check that drives it (checks/power_check.h).
  PatternViewer& Viewer() noexcept { return viewer_; }

  // The services the application was given, for whatever sets up a check or
  // a screen for it (checks/setup.h, app/viewers.h).
  const Services& Device() const noexcept { return services_; }
  // The stream that carries trace, log text and metrics to the serial line.
  // The checks and the screens log through it.
  core::TraceStream& Stream() noexcept { return stream_; }

  // The most checks an application runs.
  static constexpr std::size_t kMostChecks = 6;
  // Gives the application a check to run (app/device_check.h): once at
  // start, and again whenever the Power button is pressed. A press first
  // starts storage again, which finds a card that someone has put in, or
  // taken out and put back, since the last look. At start, the application
  // begins a check only if storage is ready, unless the check begins without
  // it (DeviceCheck::BeginsWithoutStorage()). The application begins and
  // runs its checks in the order it was given them. It owns the check from
  // this call on, and destroys the check when it is destroyed itself.
  // Returns false if `check` is null. Returns false, and destroys the check,
  // if the application already has kMostChecks checks. Call before Start().
  // checks/setup.h sets up each of the checks this way.
  [[nodiscard]] bool Add(DeviceCheck* check) noexcept;

  // Gives the application a screen to show in place of the test pattern
  // (ui/screen.h). Start() then starts storage before the panel, since
  // what a screen shows comes from storage. The application owns the screen
  // from this call on, and destroys the screen when it is destroyed itself.
  // Returns false if `screen` is null. Returns false, and destroys the
  // screen, if the application already has a screen. Call before Start(). Do
  // not combine a screen with the checks, which would use the card while the
  // screen reads from it. app/viewers.h sets up each of the viewers this
  // way.
  [[nodiscard]] bool Show(ui::Screen* screen) noexcept;

 private:
  void SampleMemory() noexcept;
  void SendCrashReport() noexcept;
  void StartStorage() noexcept;
  // Begins every check; with `withoutStorage`, only the checks that begin
  // without storage.
  void BeginChecks(bool withoutStorage = false) noexcept;
  // A press of Power (`held` false) runs the checks again, where there are
  // any; Power held (core::InputEventKind::kHold) puts the device to sleep,
  // where there are none.
  void OnPower(std::uint64_t pressedAtUs, bool held) noexcept;
  bool HasChecks() const noexcept;
  // Begins putting the device to sleep, if it can sleep and is not on its
  // way there already: asks whatever has the panel to put it to sleep, after
  // which Tick() calls GoToSleep(). `askedAtUs` is when Power was pressed for
  // it, or when the application decided by itself.
  void BeginSleep(std::uint64_t askedAtUs) noexcept;
  // Puts the screen to sleep, after which Tick() calls GoToSleep().
  void RestScreen(std::uint64_t askedAtUs) noexcept;
  // Begins putting the device to sleep once nobody has used it for as long
  // as the screen says.
  void SleepIfUnused(std::uint64_t now) noexcept;
  // Reads the battery's voltage once a minute, and begins switching the
  // device off once it has read too low kLowReadings times in a row.
  void SwitchOffIfLow(std::uint64_t now) noexcept;
  void GoToSleep() noexcept;
  // Starts the power port once. Only a scheduled voltage reading retries
  // a failed start, so polling USB power never retries on every turn.
  bool StartPower(bool retry = false) noexcept;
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
  // The checks it was given, in the order it was given them, and null in
  // the slots it has not filled. It calls a check's code only through
  // DeviceCheck, so that a build that requests no check contains none.
  std::array<DeviceCheck*, kMostChecks> checks_{};
  // In place of the test pattern, if it was given one.
  ui::Screen* screen_ = nullptr;
  bool storageReady_ = false;
  std::uint64_t startedAtUs_ = 0;
  std::uint64_t nextHeartbeatUs_ = 0;
  std::uint64_t nextMetricsUs_ = 0;
  std::uint64_t lastPauseUs_ = 0;                   // When PauseUs() last returned a pause.
  const core::CrashReport* crashReport_ = nullptr;  // The report being sent; null if none, or once all of it is sent.
  std::size_t crashSent_ = 0;                       // Bytes of its encoded form sent so far.
  bool started_ = false;
  bool takesTouches_ = false;  // The input reports touches (core::Input::TakeTouches()).
  // Whether the device is on its way to sleep, and since when: the press of
  // Power, or when the application decided by itself. Whether it is asleep.
  bool sleepAsked_ = false;
  // Whether the device is to switch off instead, because its battery is low;
  // how many readings in a row were too low; and when the next one is due.
  bool switchOff_ = false;
  int lowReadings_ = 0;
  std::uint64_t nextLowReadingUs_ = 0;
  std::uint64_t sleepAskedAtUs_ = 0;
  bool asleep_ = false;
  // When someone last used the device, as SleepIfUnused() counts it: the last
  // press or touch, or the last turn at which the device was not to sleep by
  // itself, such as one on USB power.
  std::uint64_t usedAtUs_ = 0;
  // The battery's level, and the reading of it: started only on a device
  // whose port has a battery model.
  BatteryLevel battery_;
  bool powerStarted_ = false;  // The power port's Start() has been called,
  bool powerReady_ = false;    // and returned this.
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

}  // namespace bn::reader
