#include "app/app.h"

#include <algorithm>
#include <cstddef>
#include <string_view>
#include <utility>

#include "books/trace_ids.h"
#include "books/work_policy.h"
#include "core/log_line.h"
#include "core/metrics.h"
#include "settings/version.h"
#include "ui/screen.h"

namespace bn::reader {

namespace {

constexpr std::uint64_t kHeartbeatIntervalUs = 1'000'000;
constexpr std::uint64_t kMetricsIntervalUs = 5'000'000;
// Upper bound on Pump() calls in Flush(), in case the sink never has room.
constexpr int kMaxFlushRounds = 64;
// Pieces of a crash report sent by one Start() or Tick(), so a report does
// not crowd out the trace.
constexpr int kMaxCrashPiecesPerTick = 4;
// Most input events that one Tick() reads.
constexpr int kMaxInputEventsPerTick = 16;

core::Counter appTicks{"app_ticks"};
core::Counter turnYields{"turn_yields"};
core::Counter turnsOver5Ms{"turns_over_5ms"};
core::Counter turnsOver20Ms{"turns_over_20ms"};
core::Gauge turnTime{"turn_us"};
core::Gauge screenTime{"screen_us"};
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

// What the log says of where the battery's level comes from.
std::string_view BasisText(BatteryLevel::Basis basis) noexcept {
  switch (basis) {
    case BatteryLevel::Basis::kNone:
      return "nothing";
    case BatteryLevel::Basis::kVoltage:
      return "the voltage at the start";
    case BatteryLevel::Basis::kFull:
      return "the last full charge";
    case BatteryLevel::Basis::kVoltageAlone:
      return "the voltage alone";
    case BatteryLevel::Basis::kGauge:
      return "the gauge";
  }
  return "?";
}

// Measure active work only. A device may sleep indefinitely between turns.
// Keep the same unsigned microsecond arithmetic as the trace clock.
void FinishTurn(core::Clock& clock, std::uint64_t start, std::uint32_t screenUs) noexcept {
  const auto elapsed = static_cast<std::uint32_t>(clock.NowUs() - start);
  turnTime.Set(elapsed);
  screenTime.Set(screenUs);
  if (elapsed > 5'000) {
    turnsOver5Ms.Add();
  }
  if (elapsed > 20'000) {
    turnsOver20Ms.Add();
  }
#if BN_TRACE_LEVEL >= 3
  BN_TRACE_SPAN_SINCE(kSpanAppTurn, static_cast<std::uint32_t>(start), screenUs);
#endif
}

}  // namespace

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

bool App::Add(DeviceCheck* check) noexcept {
  if (check == nullptr) {
    return false;
  }
  for (DeviceCheck*& slot : checks_) {
    if (slot == nullptr) {
      slot = check;
      return true;
    }
  }
  delete check;
  return false;
}

bool App::Show(ui::Screen* screen) noexcept {
  if (screen == nullptr) {
    return false;
  }
  if (screen_ != nullptr) {
    delete screen;
    return false;
  }
  screen_ = screen;
  return true;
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
  return std::ranges::none_of(checks_, [](const DeviceCheck* check) { return check != nullptr && check->Working(); });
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
  usedAtUs_ = startedAtUs_;
  nextHeartbeatUs_ = startedAtUs_ + kHeartbeatIntervalUs;
  nextMetricsUs_ = startedAtUs_ + kMetricsIntervalUs;
  started_ = true;

  {
    BN_TRACE_TOP_SCOPE(kSpanAppStart);
    stream_.SendHello(Version(), services_.startCause);
    if (services_.startDetail != nullptr && *services_.startDetail != '\0') {
      core::LogLine line;
      line.Text("start: ").Text(services_.startDetail);
      (void)stream_.SendText(line.View());
    }

    crashReport_ = services_.crash.Saved();
    services_.crash.SetVersion(Version());
    SendCrashReport();
  }
  inputOk.Set(services_.input.Start() ? 1 : 0);
  if (const core::BatteryModel* model = services_.power.Model()) {
    // Only a port that has a battery model is started here: on another
    // device, starting the power port could change how it detects USB
    // power, for no use.
    battery_ = BatteryLevel(model);
    batteryStarted_ = StartPower();
    nextBatteryUs_ = startedAtUs_;
  }
  if (screen_ != nullptr && screen_->WantsLightSleep()) {
    // Before the screen starts and allocates the rest of its memory, since a
    // port may allocate some for light sleep: ESP-IDF allocates room to keep
    // the processor's state while the chip sleeps.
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
  // Without a card, only a check that begins without storage, as the power
  // check does: it still reports what it finds on the stream.
  BeginChecks(!storageReady_);
}

void App::BeginChecks(bool withoutStorage) noexcept {
  for (DeviceCheck* check : checks_) {
    if (check != nullptr && (!withoutStorage || check->BeginsWithoutStorage())) {
      check->Begin();
    }
  }
}

bool App::WorkWaiting() const noexcept {
  if (!started_ || asleep_) {
    return false;
  }
  if ((screen_ != nullptr && screen_->WorkWaiting()) || services_.input.Pending()) {
    return true;
  }
  return std::ranges::any_of(checks_,
                             [](const DeviceCheck* check) { return check != nullptr && check->WorkWaiting(); });
}

std::uint64_t App::PauseUs() noexcept {
  const std::uint64_t now = services_.clock.NowUs();
  const auto pause = WorkPolicy::NextPause(WorkWaiting(), now - lastPauseUs_);
  if (pause == WorkPolicy::Pause::kNone) {
    return 0;
  }
  if (pause == WorkPolicy::Pause::kYield) {
    turnYields.Add();
  }
  lastPauseUs_ = now;
  return kTurnPauseUs;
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

  core::InputEvent event{};
  for (int count = 0; count < kMaxInputEventsPerTick && services_.input.Next(event); ++count) {
    usedAtUs_ = now;
#if BN_TRACE_LEVEL >= 3
    // The port timestamps input independently of this loop. A response
    // starts at the same timestamp even if a busy turn delayed dispatch.
    if (event.kind == core::InputEventKind::kPress || event.kind == core::InputEventKind::kHold) {
      const auto id = event.kind == core::InputEventKind::kPress ? kSpanPressToDispatch : kSpanHoldToDispatch;
      BN_TRACE_SPAN_SINCE(id, static_cast<std::uint32_t>(event.timeUs),
                          std::uint32_t{std::to_underlying(event.button)});
    }
#endif
    if (event.button == core::Button::kPower &&
        (event.kind == core::InputEventKind::kPress || event.kind == core::InputEventKind::kHold)) {
      OnPower(event.timeUs, event.kind == core::InputEventKind::kHold);
    } else if (event.kind == core::InputEventKind::kBezelHold && services_.light != nullptr && !sleepAsked_) {
      const bool wasOn = services_.light->Level() != 0;
      const std::uint16_t level = services_.light->Toggle();
      if (screen_ != nullptr && (level != 0) != wasOn) {
        screen_->LightSwitched(level);
      }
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
  SwitchOffIfLow(now);
  SleepIfUnused(now);
  bool resting = false;
  const auto screenStart = services_.clock.NowUs();
  std::uint32_t screenUs = 0;
  if (screen_ != nullptr) {
    screen_->Tick();
    screenUs = static_cast<std::uint32_t>(services_.clock.NowUs() - screenStart);
    if (screen_->TakeSleepRequest() && !sleepAsked_ && !HasChecks() && services_.power.CanSleep() &&
        services_.power.ConfirmOnBattery()) {
      (void)stream_.SendText("power: the reader chose Sleep");
      BeginSleep(now);
    }
    resting = screen_->Resting();
  } else {
    viewer_.Tick();
    screenUs = static_cast<std::uint32_t>(services_.clock.NowUs() - screenStart);
    resting = viewer_.CurrentState() == PatternViewer::State::kAsleep ||
              viewer_.CurrentState() == PatternViewer::State::kFailed;
  }
  if (!takesTouches_ && (screen_ == nullptr || screen_->ReadyForTouch())) {
    takesTouches_ = true;
    services_.input.TakeTouches();
  }
  if (sleepAsked_ && resting) {
    // The panel is at rest and asleep, or the application can do nothing
    // more with it.
    FinishTurn(services_.clock, now, screenUs);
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
  // Include pumping and sending metrics. This turn is in the next report.
  FinishTurn(services_.clock, now, screenUs);
}

bool App::HasChecks() const noexcept {
  return std::ranges::any_of(checks_, [](const DeviceCheck* check) { return check != nullptr; });
}

bool App::StartPower(bool retry) noexcept {
  if (!powerStarted_ || (retry && !powerReady_)) {
    powerStarted_ = true;
    powerReady_ = services_.power.Start();
  }
  return powerReady_;
}

void App::OnPower(std::uint64_t pressedAtUs, bool held) noexcept {
  if (HasChecks()) {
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
  if (held) {
    BeginSleep(pressedAtUs);
  }
}

void App::BeginSleep(std::uint64_t askedAtUs) noexcept {
  if (sleepAsked_ || !services_.power.CanSleep()) {
    return;
  }
  RestScreen(askedAtUs);
}

void App::RestScreen(std::uint64_t askedAtUs) noexcept {
  sleepAsked_ = true;
  sleepAskedAtUs_ = askedAtUs;
  // Input may keep polling through sleep, as on USB power on the Metalio.
  // Waking starts a new run with the reader's saved choice.
  if (services_.haptics != nullptr) {
    services_.haptics->SetOn(false);
  }
  if (screen_ == nullptr) {
    viewer_.Sleep();
  } else if (switchOff_) {
    screen_->SleepOnEmptyBattery();
  } else {
    screen_->Sleep();
  }
}

void App::SleepIfUnused(std::uint64_t now) noexcept {
  const std::uint64_t after = screen_ != nullptr ? screen_->SleepAfterUs() : 0;
  if (sleepAsked_ || after == 0 || HasChecks() || !services_.power.CanSleep()) {
    usedAtUs_ = now;
    return;
  }
  // The port reads USB power only once it has started.
  (void)StartPower();
  if (services_.power.ExternalPower()) {
    usedAtUs_ = now;
    return;
  }
  if (now - usedAtUs_ < after) {
    return;
  }
  if (!services_.power.ConfirmOnBattery()) {
    usedAtUs_ = now;
    return;
  }
  core::LogLine line;
  line.Text("power: no press or touch for ")
      .Number((now - usedAtUs_) / 1'000'000)
      .Text(" s, so the device goes to sleep");
  (void)stream_.SendText(line.View());
  BeginSleep(now);
}

void App::SwitchOffIfLow(std::uint64_t now) noexcept {
  const std::uint16_t limitMv = services_.power.SwitchOffUnderMv();
  if (limitMv == 0 || sleepAsked_ || HasChecks()) {
    return;
  }
  if (now < nextLowReadingUs_) {
    // A cable can come and go between two readings.
    if (lowReadings_ != 0 && services_.power.ExternalPower()) {
      lowReadings_ = 0;
    }
    return;
  }
  nextLowReadingUs_ = now + kBatteryIntervalUs;
  if (!StartPower(true)) {
    return;
  }
  // A reading that failed says nothing about the battery, so it neither
  // counts nor begins the count again.
  const core::BatteryReading battery = services_.power.Battery();
  if (services_.power.ExternalPower() || (battery.ok && battery.millivolts >= limitMv)) {
    lowReadings_ = 0;
    return;
  }
  if (!battery.ok || ++lowReadings_ < kLowReadings) {
    return;
  }
  // Check before putting the screen to sleep. If SwitchOff() returns,
  // GoToSleep() will still put the device to sleep.
  if (!services_.power.ConfirmOnBattery()) {
    lowReadings_ = 0;
    return;
  }
  core::LogLine line;
  line.Text("power: the battery has read under ")
      .Number(limitMv)
      .Text(" mV ")
      .Number(kLowReadings)
      .Text(" times in a row, now ")
      .Number(battery.millivolts)
      .Text(" mV, so the device switches off");
  (void)stream_.SendText(line.View());
  switchOff_ = true;
  RestScreen(now);
}

void App::GoToSleep() noexcept {
  // Trace times are the low half of the clock that timed the press, or the
  // turn at which the application decided by itself.
  BN_TRACE_TOP_SPAN_SINCE(kSpanPressToSleep, static_cast<std::uint32_t>(sleepAskedAtUs_), 0);
  // Sends everything first: on a device, nothing returns from sleep.
  Flush();
  asleep_ = true;
  if (switchOff_) {
    services_.power.SwitchOff();
    // Still on: the device sleeps instead, where it can, which draws less
    // than staying awake.
  }
  services_.power.Sleep();
}

void App::ReadBattery() noexcept {
  // A device with no gauge, or whose gauge measures no current, has only the
  // voltage, and perhaps the gauge's percentage.
  const core::BatteryCurrent current = services_.power.Current();
  const core::BatteryReading voltage = services_.power.Battery();
  if (!voltage.ok) {
    return;
  }
  battery_.Update(BatteryLevel::ReadingOf(voltage, current, services_.power.GaugePercent(),
                                          services_.power.ExternalPower(), services_.power.ChargeDone()));
  const std::optional<std::uint8_t> percent = battery_.Percent();
  const BatteryLevel::Basis from = battery_.From();
  if (batteryLogged_ && percent == batteryLoggedPercent_ && from == batteryLoggedFrom_) {
    return;
  }
  batteryLogged_ = true;
  batteryLoggedPercent_ = percent;
  batteryLoggedFrom_ = from;

  core::LogLine line;
  line.Text("battery: ");
  if (!percent) {
    line.Text("no level until the charge is done or USB power goes");
  } else {
    line.Number(*percent).Text(" percent, from ").Text(BasisText(from));
    if (battery_.Counts()) {
      line.Text("; ").Number(battery_.UsedMah()).Text(" mAh used since full");
    }
  }
  if (current.ok) {
    line.Text("; a count of ").Signed(current.countedOutMah).Text(" mAh, ").Number(voltage.millivolts).Text(" mV");
    line.Text("; the gauge reports ").Number(current.percent).Text(" percent");
  } else {
    line.Text("; ").Number(voltage.millivolts).Text(" mV");
  }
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
  (void)StartPower();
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
    core::LogLine line;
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

}  // namespace bn::reader
