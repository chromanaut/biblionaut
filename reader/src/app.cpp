#include "reader/app.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <new>
#include <utility>

#include "built_in_tables.h"
#include "core/metrics.h"
#include "epub/memory_budget.h"
#include "hw/platform.h"
#include "hyphenation/built_in.h"
#include "log_line.h"
#include "reader/actions.h"
#include "reader/book_check.h"
#include "reader/book_viewer.h"
#include "reader/controls_viewer.h"
#include "reader/drawing_viewer.h"
#include "reader/import_check.h"
#include "reader/layout_check.h"
#include "reader/pages_check.h"
#include "reader/text_viewer.h"
#include "reader/trace_ids.h"

namespace bn::reader {

namespace {

constexpr std::uint64_t kHeartbeatIntervalUs = 1'000'000;
constexpr std::uint64_t kMetricsIntervalUs = 5'000'000;
// Upper bound on Pump() calls in Flush(), in case the sink never has room.
constexpr int kMaxFlushRounds = 64;
// Pieces of a crash report sent by one Start() or Tick(), so a report does
// not crowd out the trace.
constexpr int kMaxCrashPiecesPerTick = 4;
// Most button events that one Tick() reads.
constexpr int kMaxInputEventsPerTick = 16;
// The power check's slot in checks_.
constexpr std::size_t kPowerCheckSlot = 5;

// The application's default language: the language it assumes for a book
// that names none, and for plain text, which has none. A built-in table of
// the same language, where there is one, hyphenates its text.
constexpr std::string_view kDefaultLanguage = "en";

// The margin the book viewer leaves around a page of a book's text, in
// pixels, on every side: narrow, since the X4's frame matches its paper.
constexpr std::uint16_t kBookMargin = 8;

core::Counter appTicks{"app_ticks"};
// Trace records overwritten in the ring before they could be sent.
core::Gauge traceDropped{"trace_dropped"};
// Log and metrics frames the serial line had no room for.
core::Gauge streamLost{"stream_lost"};

// The heap in the chip's own RAM: free now, the largest block that could be
// allocated now, and the least that was ever free. The system tracks the
// last, so it catches dips between samples.
core::Gauge heapFree{"heap_free"};
core::Gauge heapLargestBlock{"heap_largest_block"};
core::Gauge heapLowWater{"heap_low_water"};
// The same for the heap in PSRAM, on a device that has it.
core::Gauge psramFree{"psram_free"};
core::Gauge psramLargestBlock{"psram_largest_block"};
core::Gauge psramLowWater{"psram_low_water"};
// Stack that the task running the application has never used.
core::Gauge stackHeadroom{"stack_headroom"};
// 1 if the buttons can be read, 0 if not.
core::Gauge inputOk{"input_ok"};
// 1 if storage is ready for use, 0 if not: no card, or none that can be
// read.
core::Gauge storageOk{"storage_ok"};

}  // namespace

Services DefaultServices() noexcept {
  return Services{.clock = hw::SystemClock(),
                  .traceSync = hw::SystemTraceSync(),
                  .serial = hw::SystemSerial(),
                  .memory = hw::SystemMemoryProbe(),
                  .crash = hw::SystemCrashStore(),
                  .display = hw::SystemDisplay(),
                  .input = hw::SystemInput(),
                  .storage = hw::SystemStorage(),
                  .fonts = hw::SystemFonts(),
                  .power = hw::SystemPower(),
                  .light = hw::SystemLight(),
                  .startCause = hw::WhyStarted(),
                  .startDetail = hw::StartDetail(),
                  .heapPsramBytes = hw::HeapPsramBytes()};
}

App::App(const Services& services) noexcept
    : services_(services),
      tracer_(traceStorage_, services_.clock, services_.traceSync),
      stream_(tracer_, services_.serial),
      viewer_(services_.display, services_.clock),
      battery_(nullptr) {}

App::~App() {
  for (const DeviceCheck* check : checks_) {
    delete check;
  }
  delete screen_;
  if (core::ActiveTracer() == &tracer_) {
    core::SetActiveTracer(nullptr);
  }
}

void App::CheckStorage() noexcept {
  if (storageCheck_ == nullptr) {
    storageCheck_ = new (std::nothrow) StorageCheck(services_.storage);
    checks_[0] = storageCheck_;
  }
}

void App::CheckBooks(bool brief) noexcept {
  if (bookCheck_ == nullptr) {
    bookCheck_ = new (std::nothrow) BookCheck(services_.storage, services_.clock, stream_, brief);
    checks_[1] = bookCheck_;
  }
}

void App::CheckLayout() noexcept {
  if (layoutCheck_ == nullptr) {
    // Without a table on the card, the check uses the built-in table of the
    // default language, since its text names no language of its own.
    layoutCheck_ =
        new (std::nothrow) LayoutCheck(services_.storage, services_.clock, stream_, BuiltInTableOf(kDefaultLanguage));
    checks_[2] = layoutCheck_;
  }
}

void App::CheckPages() noexcept {
  if (pagesCheck_ == nullptr) {
    // The built-in tables hyphenate words.
    pagesCheck_ = new (std::nothrow)
        PagesCheck(services_.storage, services_.clock, stream_, hyphenation::BuiltIn(), kDefaultLanguage);
    checks_[3] = pagesCheck_;
  }
}

void App::CheckImport(std::string_view folder) noexcept {
  if (importCheck_ == nullptr) {
    importCheck_ = new (std::nothrow) ImportCheck(services_.storage, services_.clock, stream_, folder,
                                                  epub::BudgetForPsram(services_.heapPsramBytes), &services_.fonts);
    // The check does not run without the memory it allocates beside itself.
    if (importCheck_ != nullptr && !importCheck_->HasMemory()) {
      delete importCheck_;
      importCheck_ = nullptr;
    }
    checks_[4] = importCheck_;
  }
}

void App::ViewDrawings(std::string_view folder, bool tour) noexcept {
  if (screen_ == nullptr) {
    drawingViewer_ =
        new (std::nothrow) DrawingViewer(services_.display, services_.clock, services_.storage, stream_, folder);
    if (drawingViewer_ != nullptr && tour) {
      drawingViewer_->Tour();
    }
    screen_ = drawingViewer_;
  }
}

void App::ViewText(bool tour) noexcept {
  if (screen_ == nullptr) {
    textViewer_ = new (std::nothrow)
        TextViewer(services_.display, services_.clock, services_.storage, stream_, services_.fonts, kDefaultLanguage);
    if (textViewer_ != nullptr && tour) {
      textViewer_->Tour();
    }
    screen_ = textViewer_;
  }
}

void App::ViewControls() noexcept {
  if (screen_ == nullptr) {
    controlsViewer_ = new (std::nothrow) ControlsViewer(services_.display, services_.clock, stream_, services_.fonts);
    screen_ = controlsViewer_;
  }
}

bool App::ViewBook(bool tour, std::string_view justify, std::optional<std::uint32_t> margin, bool lines) noexcept {
  layout::Justification justification = layout::Justification::kRagged;
  if (justify == "book") {
    justification = layout::Justification::kAsTheBook;
  } else if (justify == "justified") {
    justification = layout::Justification::kJustified;
  } else if (!justify.empty() && justify != "ragged") {
    return false;
  }
  if (screen_ == nullptr) {
    const auto pixels = static_cast<std::uint16_t>(std::min<std::uint32_t>(margin.value_or(kBookMargin), 65535));
    bookViewer_ =
        new (std::nothrow) BookViewer(services_.display, services_.clock, services_.storage, stream_, services_.fonts,
                                      kDefaultLanguage, pixels, epub::BudgetForPsram(services_.heapPsramBytes));
    if (bookViewer_ != nullptr && tour) {
      bookViewer_->Tour();
    }
    if (bookViewer_ != nullptr) {
      bookViewer_->PageLines(lines);
      bookViewer_->ShowBattery(&battery_);
      bookViewer_->UseLight(services_.light);
    }
    if (bookViewer_ != nullptr) {
      // An alignment asked for wins over the one the settings keep.
      if (!justify.empty()) {
        bookViewer_->Justify(justification);
      }
      // Without PSRAM, the importer does not fit beside the viewer.
      if (services_.heapPsramBytes < epub::kLeastPsramBytes) {
        bookViewer_->GiveUpMemoryToImport();
      }
    }
    screen_ = bookViewer_;
  }
  return true;
}

void App::CheckPower(const PowerCheck::Settings& settings) noexcept {
  if (powerCheck_ == nullptr) {
    powerCheck_ = new (std::nothrow)
        PowerCheck(services_.storage, services_.clock, services_.power, services_.input, viewer_, stream_,
                   services_.startCause, settings, services_.startDetail != nullptr ? services_.startDetail : "");
    checks_[kPowerCheckSlot] = powerCheck_;
  }
}

bool App::Idle() const noexcept {
  if (!started_ || asleep_) {
    return true;
  }
  if (screen_ != nullptr) {
    if (!screen_->Idle() || (lightSleep_ && awakeForUsb_)) {
      return false;
    }
  } else if (!viewer_.Idle()) {
    return false;
  }
  return std::none_of(checks_.begin(), checks_.end(),
                      [](const DeviceCheck* check) { return check != nullptr && check->Working(); });
}

void App::StartStorage() noexcept {
  const std::uint32_t began = BN_TRACE_NOW();
  const core::StorageStatus status = services_.storage.Start();
  BN_TRACE_TOP_SPAN_SINCE(kSpanStorageStart, began, std::uint32_t{std::to_underlying(status)});
  storageReady_ = status == core::StorageStatus::kOk;
  storageOk.Set(storageReady_ ? 1 : 0);
}

void App::Start() noexcept {
  core::SetActiveTracer(&tracer_);
  startedAtUs_ = services_.clock.NowUs();
  nextHeartbeatUs_ = startedAtUs_ + kHeartbeatIntervalUs;
  nextMetricsUs_ = startedAtUs_ + kMetricsIntervalUs;
  started_ = true;

  {
    BN_TRACE_TOP_SCOPE(kSpanAppStart);
    stream_.SendHello(Version(), services_.startCause);
    if (services_.startDetail != nullptr && *services_.startDetail != '\0') {
      LogLine line;
      line.Text("start: ").Text(services_.startDetail);
      (void)stream_.SendText(line.View());
    }

    crashReport_ = services_.crash.Saved();
    services_.crash.SetVersion(Version());
    SendCrashReport();
  }
  inputOk.Set(services_.input.Start() ? 1 : 0);
  if (const core::BatteryModel* model = services_.power.Model()) {
    // Only a port that knows its battery is started here: on another
    // device, starting the power port could change how it detects USB
    // power, for no use.
    battery_ = BatteryLevel(model);
    batteryStarted_ = services_.power.Start();
    powerStarted_ = true;
    nextBatteryUs_ = startedAtUs_;
  }
  if (bookViewer_ != nullptr) {
    // Before the viewer starts and allocates the rest of its memory, since a
    // port may allocate some for light sleep: ESP-IDF on the X4 allocates
    // room to keep the processor's state while it sleeps.
    StartLightSleep();
  }
  if (screen_ != nullptr) {
    // What it shows comes from storage, which has to be ready first.
    StartStorage();
    screen_->Start();
    return;
  }
  viewer_.Start();
  // Starts storage after the panel has received its first picture, which
  // the panel takes seconds to show: finding the card then delays nothing
  // that anyone can see.
  StartStorage();
  if (storageReady_) {
    BeginChecks();
  } else if (checks_[kPowerCheckSlot] != nullptr) {
    // The power check begins whether or not there is a card: without one
    // it still reports what it finds on the stream.
    checks_[kPowerCheckSlot]->Begin();
  }
}

void App::BeginChecks() noexcept {
  for (DeviceCheck* check : checks_) {
    if (check != nullptr) {
      check->Begin();
    }
  }
}

bool App::WorkWaiting() const noexcept { return started_ && !asleep_ && screen_ != nullptr && screen_->WorkWaiting(); }

std::uint64_t App::PauseUs() noexcept {
  const std::uint64_t now = services_.clock.NowUs();
  if (!WorkWaiting() || now - lastPauseUs_ >= kLongestRunUs) {
    lastPauseUs_ = now;
    return kTurnPauseUs;
  }
  return 0;
}

void App::Tick() noexcept {
  if (!started_ || asleep_) {
    return;
  }
  appTicks.Add();

  const std::uint64_t now = services_.clock.NowUs();
  if (now >= nextHeartbeatUs_) {
    BN_TRACE_INSTANT(kInstantHeartbeat, static_cast<std::uint32_t>((now - startedAtUs_) / 1'000'000));
    nextHeartbeatUs_ = now + kHeartbeatIntervalUs;
  }

  SendCrashReport();
  if (batteryStarted_ && now >= nextBatteryUs_) {
    nextBatteryUs_ = now + kBatteryIntervalUs;
    ReadBattery();
  }
  if (lightSleep_) {
    // A computer cannot reach a sleeping device over USB.
    awakeForUsb_ = now - startedAtUs_ < kAwakeAtStartUs || services_.power.ExternalPower();
    if (now - sleepLoggedAtUs_ >= kSleepLogIntervalUs) {
      LogLightSleep(now);
    }
  }

  core::InputEvent taken{};
  for (int count = 0; count < kMaxInputEventsPerTick && services_.input.Next(taken); ++count) {
    // A screen that reads buttons and not touches, the test pattern among
    // them, receives a touch as the press and the release of the button it
    // stands for, and nothing of the finger's moves or its lift.
    std::array<core::InputEvent, 2> events = {taken};
    std::size_t eventCount = 1;
    if (core::IsFinger(taken.kind) && (screen_ == nullptr || !screen_->TakesTouches())) {
      eventCount = 0;
      if (taken.kind == core::InputEventKind::kTouch) {
        const core::Button button = TouchButton(taken.across, taken.down);
        events[0] = {.timeUs = taken.timeUs, .button = button, .kind = core::InputEventKind::kPress};
        events[1] = {.timeUs = taken.timeUs, .button = button, .kind = core::InputEventKind::kRelease};
        eventCount = 2;
      }
    }
    for (std::size_t at = 0; at < eventCount; ++at) {
      const core::InputEvent& event = events[at];
      if (event.button == core::Button::kPower &&
          (event.kind == core::InputEventKind::kPress || event.kind == core::InputEventKind::kHold)) {
        OnPower(event.timeUs, event.kind == core::InputEventKind::kHold);
      }
      if (screen_ != nullptr) {
        screen_->OnInput(event);
      } else {
        viewer_.OnInput(event);
      }
      for (DeviceCheck* check : checks_) {
        if (check != nullptr) {
          check->OnInput(event);
        }
      }
    }
  }
  bool resting = false;
  if (screen_ != nullptr) {
    screen_->Tick();
    resting = screen_->Resting();
  } else {
    viewer_.Tick();
    resting = viewer_.CurrentState() == PatternViewer::State::kAsleep ||
              viewer_.CurrentState() == PatternViewer::State::kFailed;
  }
  if (sleepAsked_ && resting) {
    // The panel is at rest and asleep, or the application can do nothing
    // more with it.
    GoToSleep();
    return;
  }
  for (DeviceCheck* check : checks_) {
    if (check != nullptr) {
      check->Tick();
    }
  }

  const bool metricsDue = now >= nextMetricsUs_;
  if (metricsDue) {
    traceDropped.Set(tracer_.DroppedCount());
    streamLost.Set(stream_.LostFrames());
    SampleMemory();
  }

  // Trace goes out before the metrics, so what reaches the serial line stays
  // in time order: the metrics are stamped now, after every record above.
  stream_.Pump();

  if (metricsDue) {
    stream_.SendMetrics(core::DefaultMetrics());
    nextMetricsUs_ = now + kMetricsIntervalUs;
  }
}

void App::OnPower(std::uint64_t pressedAtUs, bool held) noexcept {
  const bool hasChecks =
      std::any_of(checks_.begin(), checks_.end(), [](const DeviceCheck* check) { return check != nullptr; });
  if (hasChecks) {
    if (held) {
      return;  // The checks run again at the press.
    }
    // The checks own the button. A card may have been put in since the
    // last look, or taken out and put back. Starting storage again finds
    // the card in either case, and changes nothing if the card that was
    // there still answers.
    StartStorage();
    BeginChecks();
    return;
  }
  // Only a hold puts the device to sleep, so that a bump of the button, in a
  // bag or as the device is held, does not.
  if (held && !sleepAsked_ && services_.power.CanSleep()) {
    sleepAsked_ = true;
    sleepPressedAtUs_ = pressedAtUs;
    if (screen_ != nullptr) {
      screen_->Sleep();
    } else {
      viewer_.Sleep();
    }
  }
}

void App::GoToSleep() noexcept {
  // Trace times are the low half of the clock that timed the press.
  BN_TRACE_TOP_SPAN_SINCE(kSpanPressToSleep, static_cast<std::uint32_t>(sleepPressedAtUs_), 0);
  // Sends everything first: on a device, nothing returns from sleep.
  Flush();
  asleep_ = true;
  services_.power.Sleep();
}

void App::ReadBattery() noexcept {
  const core::BatteryCurrent current = services_.power.Current();
  const core::BatteryReading voltage = services_.power.Battery();
  if (!current.ok || !voltage.ok) {
    return;
  }
  battery_.Update({.countedOutMah = current.countedOutMah,
                   .millivolts = voltage.millivolts,
                   .external = services_.power.ExternalPower(),
                   .chargeDone = services_.power.ChargeDone()});
  const std::optional<std::uint8_t> percent = battery_.Percent();
  const BatteryLevel::Basis from = battery_.From();
  if (batteryLogged_ && percent == batteryLoggedPercent_ && from == batteryLoggedFrom_) {
    return;
  }
  batteryLogged_ = true;
  batteryLoggedPercent_ = percent;
  batteryLoggedFrom_ = from;

  LogLine line;
  line.Text("battery: ");
  if (!percent) {
    line.Text("no level until the charge is done or USB power goes");
  } else {
    line.Number(*percent).Text(" percent, from ");
    line.Text(from == BatteryLevel::Basis::kFull ? "the last full charge" : "the voltage at the start");
    line.Text("; ").Number(battery_.UsedMah()).Text(" mAh used since full");
  }
  line.Text("; a count of ").Signed(current.countedOutMah).Text(" mAh, ").Number(voltage.millivolts).Text(" mV");
  line.Text("; the gauge reports ").Number(current.percent).Text(" percent");
  (void)stream_.SendText(line.View());
}

void App::StartLightSleep() noexcept {
  // A port that cannot sleep lightly refuses, and the device stays awake.
  if (!services_.power.SetMode(core::PowerMode::kLightSleep)) {
    (void)stream_.SendText("power: the device stays awake while the book viewer waits for a press");
    return;
  }
  // The port reads USB power once it has started, whatever its battery
  // reading does.
  if (!powerStarted_) {
    (void)services_.power.Start();
    powerStarted_ = true;
  }
  lightSleep_ = true;
  sleepLogged_ = services_.power.Sleeping();
  sleepLoggedAtUs_ = startedAtUs_;
  (void)stream_.SendText(
      "power: the device sleeps lightly while the book viewer waits for a press, except on USB power and in the "
      "first minute");
}

void App::LogLightSleep(std::uint64_t now) noexcept {
  const core::SleepStats stats = services_.power.Sleeping();
  // Nothing for a minute without sleep, such as every minute on USB power.
  if (stats.sleeps != sleepLogged_.sleeps) {
    LogLine line;
    line.Text("power: asleep ")
        .Number((stats.asleepUs - sleepLogged_.asleepUs) / 1'000'000)
        .Text(" s of the last ")
        .Number((now - sleepLoggedAtUs_) / 1'000'000)
        .Text(" s, in ")
        .Count(stats.sleeps - sleepLogged_.sleeps, " light sleep", " light sleeps");
    (void)stream_.SendText(line.View());
  }
  sleepLogged_ = stats;
  sleepLoggedAtUs_ = now;
}

void App::SampleMemory() noexcept {
  // Traced because reading the largest free block walks the heap; how long
  // that takes is worth seeing.
  BN_TRACE_SCOPE(kSpanSampleMemory);
  if (const std::optional<core::HeapStats> heap = services_.memory.Heap()) {
    heapFree.Set(heap->freeBytes);
    heapLargestBlock.Set(heap->largestFreeBlock);
    heapLowWater.Set(heap->lowestFreeBytes);
  }
  if (const std::optional<core::HeapStats> psram = services_.memory.Psram()) {
    psramFree.Set(psram->freeBytes);
    psramLargestBlock.Set(psram->largestFreeBlock);
    psramLowWater.Set(psram->lowestFreeBytes);
  }
  if (const std::optional<std::uint32_t> headroom = services_.memory.StackHeadroom()) {
    stackHeadroom.Set(*headroom);
  }
}

void App::SendCrashReport() noexcept {
  for (int pieces = 0; crashReport_ != nullptr && pieces < kMaxCrashPiecesPerTick; ++pieces) {
    const std::size_t sent = stream_.SendCrashPiece(*crashReport_, crashSent_);
    if (sent == 0) {
      // Either the serial line is full, and the next tick tries again, or
      // the whole report has been sent.
      if (crashSent_ >= core::EncodedCrashReportSize(*crashReport_)) {
        crashReport_ = nullptr;
      }
      return;
    }
    crashSent_ += sent;
  }
}

void App::Flush() noexcept {
  for (int round = 0; round < kMaxFlushRounds && crashReport_ != nullptr; ++round) {
    SendCrashReport();
  }
  for (int round = 0; round < kMaxFlushRounds; ++round) {
    if (stream_.Pump() == 0) {
      return;
    }
  }
}

std::uint64_t App::UptimeUs() const noexcept { return started_ ? services_.clock.NowUs() - startedAtUs_ : 0; }

const char* Version() noexcept { return BN_VERSION_STRING; }

}  // namespace bn::reader
