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

// The parts of the device that the application uses. An entry point passes the
// implementations of the hardware layer that it links
// (app/default_services.h), and tests pass fakes. Everything that a member
// refers or points to must outlast the application.
struct Services {
  core::Clock& clock;
  core::TraceSync& traceSync;
  core::ByteSink& serial;
  core::MemoryProbe& memory;
  core::CrashStore& crash;
  core::Display& display;
  core::Input& input;
  core::Storage& storage;
  // The bytes of the fonts image (draw/font.h). Empty if there is no image.
  core::ByteMap& fonts;
  core::Power& power;
  // Each of these three is null on a device without the part.
  core::Light* light = nullptr;
  core::Haptics* haptics = nullptr;
  core::WallClock* wallClock = nullptr;
  // The executor for picture jobs, or null. If there is one, `clock` must also
  // be safe to read from its worker.
  core::JobExecutor* jobs = nullptr;
#ifdef BN_IMPORT_JOBS
  // The executor for chapter imports, or null. It may be the same as `jobs`.
  core::JobExecutor* importJobs = nullptr;
#endif
  // Whether the device has a row of four buttons below the page
  // (hw::HasButtonRow()). If it has, a menu labels them.
  bool buttonRow = false;
  // The rows of the About list in the library's settings: the maker and the
  // model (hw::DeviceName()), and the serial number (hw::SerialNumber()). The
  // list has no row for an empty text. Both must outlive the application.
  const char* deviceName = "";
  const char* serialNumber = "";
  // The cause of this start. Start() sends it in the stream's hello.
  core::StartCause startCause = core::StartCause::kUnknown;
  // More detail about the start from the hardware (hw::StartDetail()). Start()
  // logs it, unless it is empty.
  const char* startDetail = "";
  // How much PSRAM the heap uses for ordinary requests (hw::HeapPsramBytes()).
  // It selects the memory budget of an import (epub/memory_budget.h).
  std::size_t heapPsramBytes = 0;
  // Whether a fast refresh may show a book that the reader chooses in the
  // library.
  bool fastBookSelection = false;
  // Whether a fast refresh may show a turn to a page of another chapter
  // (BookViewer::UseFastChapters()).
  bool fastChapters = false;
  // Whether a half refresh, and not a full one, shows the first page of a book
  // or of the library.
  bool halfAtStart = false;
  std::uint16_t pixelsPerInch = 217;  // The default simulated panel.
};

// Records in the trace ring. A desktop build for profiling needs more
// (app/CMakeLists.txt).
#ifdef BN_DESKTOP_PROFILE
inline constexpr std::size_t kTraceRecordCount = 1024;
#else
inline constexpr std::size_t kTraceRecordCount = 256;
#endif

// The application. It runs a screen or the device checks, and passes them the
// input. It sends the diagnostics over the serial line: the trace, the log, the
// metrics, and a saved crash report. It also decides when the device sleeps
// (docs/power.md).
//
// Before Start(), give it a screen (Show()), such as the book viewer, or checks
// (Add()), but not both, because both would use the card. Without a screen, it
// shows the test pattern (trials/pattern_viewer.h).
//
// Call Start() once. Then call Tick() in a loop, and wait between two calls if
// PauseUs() returns more than 0 (docs/architecture.md, One loop, in slices).
// Used by one task.
class App {
 public:
  explicit App(const Services& services) noexcept;
  ~App();

  App(const App&) = delete;
  App& operator=(const App&) = delete;

  // Starts the diagnostics, the input, storage, and the screen or the test
  // pattern, and begins the checks. Tick() sends what is left of a crash
  // report. Call once.
  void Start() noexcept;
  bool Started() const noexcept { return started_; }

  // Runs one turn: handles the input, does the next part of the work of the
  // screen and the checks, and sends the diagnostics that are due. Never waits.
  void Tick() noexcept;

  // How often the application reads the battery.
  static constexpr std::uint64_t kBatteryIntervalUs = 60'000'000;
  // How many readings in a row must be too low before the application switches
  // the device off. One reading can be low because of a moment of heavy load.
  static constexpr int kLowReadings = 3;
  // Returns the battery's level. It has no percentage if the port has no
  // battery model (core::Power::Model()).
  const BatteryLevel& Battery() const noexcept { return battery_; }

  // Returns how long the loop should pause before the next Tick(): 0 while work
  // is waiting (WorkWaiting()), and otherwise kTurnPauseUs. Even while work is
  // waiting, returns a pause every kLongestRunUs, so that the device's idle
  // task can run.
  static constexpr std::uint64_t kTurnPauseUs = WorkPolicy::kPauseUs;
  static constexpr std::uint64_t kLongestRunUs = WorkPolicy::kLongestRunUs;
  std::uint64_t PauseUs() noexcept;
  // Returns whether there is input, or the screen or a check has work that it
  // can do now.
  bool WorkWaiting() const noexcept;

  // Returns whether the application waits only for input: the panel is at rest,
  // and neither the screen nor a check has work to do. The loop can then pause
  // for longer, and the device may sleep lightly, because the port ends the
  // pause when input arrives. Diagnostics that wait for the serial line do not
  // count, because the line never drains if no computer is listening.
  //
  // If the device sleeps lightly (SleepsLightly()), the application is not idle
  // while USB power is present, or for kAwakeAtStartUs after the start, so that
  // a computer can reach the device.
  bool Idle() const noexcept;

  // How long after the start the application keeps the device out of light
  // sleep.
  static constexpr std::uint64_t kAwakeAtStartUs = 60'000'000;
  // How often the application logs how long the device slept lightly.
  static constexpr std::uint64_t kSleepLogIntervalUs = 60'000'000;
  // Returns whether the device sleeps lightly while the application is idle:
  // the screen requests it (Screen::WantsLightSleep()), and the port supports
  // it.
  bool SleepsLightly() const noexcept { return lightSleep_; }

  // Sends the buffered trace and what is left of a crash report. Call it before
  // the program ends. It stops trying after a fixed number of rounds.
  void Flush() noexcept;

  // Returns whether the run is over because the device is asleep or switched
  // off. Tick() then does nothing. Only the desktop returns true: a device
  // restarts when it wakes.
  bool Asleep() const noexcept { return asleep_; }

  // Returns the microseconds since Start(), or 0 before it.
  std::uint64_t UptimeUs() const noexcept;

  const PatternViewer& Viewer() const noexcept { return viewer_; }
  // For the power check, which turns the test pattern's pictures.
  PatternViewer& Viewer() noexcept { return viewer_; }

  // For the functions that set up a check or a screen (checks/setup.h,
  // app/viewers.h).
  const Services& Device() const noexcept { return services_; }
  // The stream through which the checks and the screens log.
  core::TraceStream& Stream() noexcept { return stream_; }

  static constexpr std::size_t kMostChecks = 6;
  // Adds a check, which the application owns from then on. The application
  // begins its checks, in the order of these calls, at the start and at each
  // press of Power. At the start, it begins a check without a card only if
  // DeviceCheck::BeginsWithoutStorage() returns true.
  //
  // Returns false if `check` is null, or if there are already kMostChecks
  // checks, in which case it deletes `check`. Call it before Start().
  [[nodiscard]] bool Add(DeviceCheck* check) noexcept;

  // Sets the screen that the application shows instead of the test pattern. The
  // application owns the screen from then on.
  //
  // Returns false if `screen` is null, or if there is already a screen, in
  // which case it deletes `screen`. Call it before Start().
  [[nodiscard]] bool Show(ui::Screen* screen) noexcept;

 private:
  void SampleMemory() noexcept;
  void SendCrashReport() noexcept;
  void StartStorage() noexcept;
  // Begins every check, or, if `withoutStorage` is true, only the checks that
  // need no card.
  void BeginChecks(bool withoutStorage = false) noexcept;
  // Handles a press of Power, which runs the checks again, or a hold (`held`),
  // which puts the device to sleep if there are no checks.
  void OnPower(std::uint64_t pressedAtUs, bool held) noexcept;
  bool HasChecks() const noexcept;
  // Calls RestScreen(), unless the device cannot sleep or this has already
  // begun. `askedAtUs` is the time of the press, or of the turn in which the
  // application decided to sleep.
  void BeginSleep(std::uint64_t askedAtUs) noexcept;
  // Tells the screen or the test pattern to put the panel to sleep. Tick()
  // calls GoToSleep() once the panel is at rest.
  void RestScreen(std::uint64_t askedAtUs) noexcept;
  // Calls BeginSleep() if nobody has used the device for
  // Screen::SleepAfterUs().
  void SleepIfUnused(std::uint64_t now) noexcept;
  // Reads the battery's voltage every kBatteryIntervalUs, and begins to switch
  // the device off after kLowReadings low readings in a row
  // (core::Power::SwitchOffUnderMv()).
  void SwitchOffIfLow(std::uint64_t now) noexcept;
  void GoToSleep() noexcept;
  // Starts the power port, if that has not been tried. With `retry`, tries
  // again after a failure. Callers that run in every turn do not retry.
  bool StartPower(bool retry = false) noexcept;
  // Reads the battery, and logs its level if it changed.
  void ReadBattery() noexcept;
  // Requests light sleep from the port, and logs whether the port supports it.
  void StartLightSleep() noexcept;
  // Logs how long, and how often, the device slept lightly since the last call.
  void LogLightSleep(std::uint64_t now) noexcept;

  Services services_;
  std::array<core::TraceRecord, kTraceRecordCount> traceStorage_{};
  core::Tracer tracer_;
  core::TraceStream stream_;
  PatternViewer viewer_;
  std::array<DeviceCheck*, kMostChecks> checks_{};  // Null in the unused slots.
  ui::Screen* screen_ = nullptr;                    // Null while the test pattern has the panel.
  bool storageReady_ = false;
  std::uint64_t startedAtUs_ = 0;
  std::uint64_t nextHeartbeatUs_ = 0;
  std::uint64_t nextMetricsUs_ = 0;
  std::uint64_t lastPauseUs_ = 0;                   // When PauseUs() last returned a pause.
  const core::CrashReport* crashReport_ = nullptr;  // The report being sent; null if none, or once all of it is sent.
  std::size_t crashSent_ = 0;                       // The bytes of its encoded form that have been sent.
  bool started_ = false;
  bool takesTouches_ = false;  // Whether the input reports touches (core::Input::TakeTouches()).
  bool sleepAsked_ = false;    // Whether RestScreen() has been called.
  bool switchOff_ = false;     // Whether to switch the device off instead, because its battery is low.
  int lowReadings_ = 0;        // The readings in a row that were too low.
  std::uint64_t nextLowReadingUs_ = 0;
  std::uint64_t sleepAskedAtUs_ = 0;
  bool asleep_ = false;
  // The time from which SleepIfUnused() counts: the last input, or the last
  // turn in which the device had to stay awake, such as one on USB power.
  std::uint64_t usedAtUs_ = 0;
  BatteryLevel battery_;
  bool powerStarted_ = false;    // Whether the power port's Start() has been called.
  bool powerReady_ = false;      // The result of the last such call.
  bool batteryStarted_ = false;  // Whether Tick() reads the battery's level.
  bool lightSleep_ = false;
  bool awakeForUsb_ = true;       // Whether the device must stay out of light sleep now.
  core::SleepStats sleepLogged_;  // The statistics at the last LogLightSleep().
  std::uint64_t sleepLoggedAtUs_ = 0;
  std::uint64_t nextBatteryUs_ = 0;
  // The level that the log last reported, if it has reported one.
  bool batteryLogged_ = false;
  std::optional<std::uint8_t> batteryLoggedPercent_;
  BatteryLevel::Basis batteryLoggedFrom_ = BatteryLevel::Basis::kNone;
};

}  // namespace bn::reader
