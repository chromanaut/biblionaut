#include "checks/power_check.h"

#include <algorithm>
#include <new>
#include <optional>
#include <span>

#include "added.h"
#include "checks/setup.h"
#include "reader/app.h"
#include "reader/log_line.h"

namespace bn::checks {

namespace {

// At this much under the stop voltage, the check switches the device off
// even while the device reports USB power: the report may be wrong.
constexpr std::uint32_t kStopWhateverUnderMv = 200;
// How many lines of the previous file the check sends on the stream in
// one Tick().
constexpr int kTailLinesPerTick = 2;

std::string_view ButtonName(core::Button button) noexcept {
  switch (button) {
    case core::Button::kBack:
      return "back";
    case core::Button::kConfirm:
      return "confirm";
    case core::Button::kLeft:
      return "left";
    case core::Button::kRight:
      return "right";
    case core::Button::kUp:
      return "up";
    case core::Button::kDown:
      return "down";
    case core::Button::kPower:
      return "power";
  }
  return "?";
}

std::string_view KindName(core::InputEventKind kind) noexcept {
  switch (kind) {
    case core::InputEventKind::kPress:
      return "press";
    case core::InputEventKind::kRelease:
      return "release";
    case core::InputEventKind::kHold:
      return "hold";
    case core::InputEventKind::kTouch:
      return "touch";
    case core::InputEventKind::kTouchMove:
      return "touch move";
    case core::InputEventKind::kTouchLift:
      return "touch lift";
    case core::InputEventKind::kTouchCancel:
      return "touch cancel";
    case core::InputEventKind::kBezelTap:
      return "bezel tap";
    case core::InputEventKind::kBezelHold:
      return "bezel hold";
  }
  return "?";
}

// Adds a length of time to `line`: in seconds if it is a whole number of
// them, as on a device, and otherwise in milliseconds.
void AddDuration(reader::LogLine& line, std::uint64_t us) noexcept {
  if (us % 1'000'000 == 0) {
    line.Number(us / 1'000'000).Text(" s");
  } else {
    line.Number(us / 1000).Text(" ms");
  }
}

// Adds the level that the application works out, or a dash while there is
// none.
void AddLevel(reader::LogLine& line, const reader::BatteryLevel& level) noexcept {
  if (const std::optional<std::uint8_t> percent = level.Percent()) {
    line.Text(" level=").Number(*percent);
  } else {
    line.Text(" level=-");
  }
}

// "/biblionaut-power/0007.log".
class FilePath {
 public:
  explicit FilePath(std::uint32_t number) noexcept {
    Add(PowerCheck::kFolder);
    Add("/");
    for (std::uint32_t place = 1000; place != 0; place /= 10) {
      const char digit = static_cast<char>('0' + ((number / place) % 10));
      Add(std::string_view(&digit, 1));
    }
    Add(".log");
  }
  std::string_view View() const noexcept { return {text_.data(), length_}; }

 private:
  void Add(std::string_view text) noexcept {
    for (const char ch : text) {
      if (length_ < text_.size()) {
        text_[length_++] = ch;
      }
    }
  }

  std::array<char, 40> text_{};
  std::size_t length_ = 0;
};

}  // namespace

PowerCheck::PowerCheck(core::Storage& storage, core::Clock& clock, core::Power& power, core::Input& input,
                       reader::PatternViewer& viewer, core::TraceStream& stream, core::StartCause startCause,
                       const Settings& settings, std::string_view startDetail) noexcept
    : storage_(storage),
      clock_(clock),
      power_(power),
      input_(input),
      viewer_(viewer),
      stream_(stream),
      startCause_(startCause),
      startDetail_(startDetail),
      settings_(settings),
      level_(power.Model()) {}

PowerCheck::~PowerCheck() {
  if (file_ != core::kNoFile) {
    storage_.Close(file_);
  }
}

void PowerCheck::Begin() noexcept {
  if (state_ == State::kClosing || state_ == State::kSwitchedOff) {
    return;
  }
  const bool again = state_ == State::kRunning;
  if (again && file_ != core::kNoFile) {
    return;
  }
  const std::uint64_t now = clock_.NowUs();
  bool started = true;
  bool modeSet = true;
  if (!again) {
    state_ = State::kRunning;
    beganUs_ = now;
    lastLineUs_ = now;
    nextLineUs_ = now + settings_.lineUs;
    nextCurrentUs_ = now + kCurrentEveryUs;
    holdingAwake_ = true;
    started = power_.Start();
    modeSet = power_.SetMode(settings_.mode);
    external_ = power_.ExternalPower();
    sleepBefore_ = power_.Sleeping();
    inputBefore_ = input_.Stats();
    refreshesSeen_ = viewer_.Refreshes();
  }
  OpenFile();
  if (again && file_ == core::kNoFile) {
    return;  // Still no card: the check has already logged that.
  }

  reader::LogLine line;
  line.Text("power check: version ")
      .Text(reader::Version())
      .Text(", build ")
      .Text(core::PowerModeName(settings_.mode))
      .Text(", started by ")
      .Text(core::StartCauseName(startCause_))
      .Text(", a line every ")
      .Number(settings_.lineUs / 1'000'000)
      .Text(" s, off under ")
      .Number(settings_.stopMillivolts)
      .Text(" mV");
  Put(line.View());
  if (!startDetail_.empty()) {
    line.Clear();
    line.Text("power check: ").Text(startDetail_);
    Put(line.View());
  }
  if (settings_.turnEveryUs != 0) {
    line.Clear();
    line.Text("power check: alternately ");
    AddDuration(line, settings_.phaseUs);
    line.Text(" with no page turns and ");
    AddDuration(line, settings_.phaseUs);
    line.Text(" with a page turned every ");
    AddDuration(line, settings_.turnEveryUs);
    Put(line.View());
  }
  if (settings_.keepBusy != nullptr && settings_.busyLines != 0) {
    line.Clear();
    line.Text("power check: on the battery, in turn ")
        .Number(settings_.idleLines)
        .Text(" lines with the processor idle and ")
        .Number(settings_.busyLines)
        .Text(" with it kept busy");
    Put(line.View());
  }
  if (!started) {
    Put("power check: this device does not report its power: every reading is 0");
  }
  if (!modeSet) {
    line.Clear();
    line.Text("power check: this firmware does not support \"")
        .Text(core::PowerModeName(settings_.mode))
        .Text("\": it was built without power management, so the device stays awake");
    Put(line.View());
  }
}

void PowerCheck::OpenFile() noexcept {
  const auto complain = [this](std::string_view what, core::StorageStatus status) {
    reader::LogLine line;
    line.Text("power check: the check has no file on the card: ")
        .Text(what)
        .Text(" (")
        .Text(core::StorageStatusName(status))
        .Text("). It sends its lines only on the stream.");
    Say(line.View());
  };

  const core::StorageStatus made = storage_.MakeDirectory(kFolder);
  if (made != core::StorageStatus::kOk && made != core::StorageStatus::kExists) {
    complain("it cannot create its folder", made);
    return;
  }

  // Finds an unused number in a few lookups however many files there are.
  // It tries the numbers 1, 2, 4 and so on until one is free, and then
  // finds the first free number between that one and the last taken one by
  // halving the range.
  core::StorageStatus failed = core::StorageStatus::kOk;
  const auto taken = [this, &failed](std::uint32_t number) {
    core::FileInfo info{};
    const core::StorageStatus status = storage_.Stat(FilePath(number).View(), info);
    if (status != core::StorageStatus::kOk && status != core::StorageStatus::kNotFound) {
      failed = status;
    }
    return status == core::StorageStatus::kOk;
  };
  std::uint32_t used = 0;
  std::uint32_t free = 1;
  while (free <= kMaxFiles && taken(free)) {
    used = free;
    free *= 2;
  }
  free = std::min<std::uint32_t>(free, kMaxFiles + 1);
  while (free - used > 1) {
    const std::uint32_t middle = used + ((free - used) / 2);
    if (taken(middle)) {
      used = middle;
    } else {
      free = middle;
    }
  }
  if (failed != core::StorageStatus::kOk) {
    complain("it cannot look up the files in its folder", failed);
    return;
  }
  if (free > kMaxFiles) {
    complain("every file number is in use", core::StorageStatus::kExists);
    return;
  }

  if (used != 0) {
    KeepTailOf(used);
  }
  const core::StorageStatus opened = storage_.Open(FilePath(free).View(), core::OpenMode::kCreate, file_);
  if (opened != core::StorageStatus::kOk) {
    file_ = core::kNoFile;
    complain("it cannot create the file", opened);
    return;
  }
  number_ = free;
  offset_ = 0;
}

void PowerCheck::KeepTailOf(std::uint32_t number) noexcept {
  tailLength_ = 0;
  tailSent_ = 0;
  tailNumber_ = number;
  core::FileHandle before = core::kNoFile;
  if (storage_.Open(FilePath(number).View(), core::OpenMode::kRead, before) != core::StorageStatus::kOk) {
    return;
  }
  std::uint32_t size = 0;
  std::size_t read = 0;
  if (storage_.Size(before, size) == core::StorageStatus::kOk) {
    const std::uint32_t from = size > kTailBytes ? size - static_cast<std::uint32_t>(kTailBytes) : 0;
    if (storage_.ReadAt(before, from, tail_, read) == core::StorageStatus::kOk) {
      tailLength_ = std::min(read, tail_.size());
      if (from != 0) {
        // What the check kept begins partway through a line: it leaves
        // that line out.
        const std::span<const std::uint8_t> kept = std::span(tail_).first(tailLength_);
        const auto newline = std::find(kept.begin(), kept.end(), std::uint8_t{'\n'});
        tailSent_ = newline == kept.end() ? tailLength_ : static_cast<std::size_t>(newline - kept.begin()) + 1;
      }
    }
  }
  storage_.Close(before);
}

void PowerCheck::SendSomeOfTheTail() noexcept {
  for (int sent = 0; sent < kTailLinesPerTick && tailSent_ < tailLength_; ++sent) {
    reader::LogLine line;
    if (sent == 0 && tailNumber_ != 0) {
      line.Text("power check: the last lines of ").Text(FilePath(tailNumber_).View()).Text(":");
      Say(line.View());
      line.Clear();
      tailNumber_ = 0;
    }
    const std::span<const std::uint8_t> rest = std::span(tail_).first(tailLength_).subspan(tailSent_);
    const auto newline = std::find(rest.begin(), rest.end(), std::uint8_t{'\n'});
    const auto length = static_cast<std::size_t>(newline - rest.begin());
    line.Text("| ").Bytes(rest.first(length));
    Say(line.View());
    tailSent_ += newline == rest.end() ? length : length + 1;
  }
}

void PowerCheck::OnInput(const core::InputEvent& event) noexcept {
  if (state_ != State::kRunning) {
    return;
  }
  ++events_;
  // The check keeps the event for Tick() to write, so that writing to the
  // card does not come between a press and the application's response.
  if (pendingCount_ < pending_.size()) {
    pending_[pendingCount_++] = Pending{.event = event, .seenUs = clock_.NowUs()};
  }
}

void PowerCheck::Tick() noexcept {
  if (state_ == State::kClosing) {
    // The viewer is asleep once the panel has shown the screen, or has
    // failed; either way the panel has nothing more to do.
    if (viewer_.CurrentState() != reader::PatternViewer::State::kReady ||
        clock_.NowUs() - closingSinceUs_ >= kClosingAtMostUs) {
      SwitchOff();
    }
    return;
  }
  if (state_ != State::kRunning) {
    return;
  }
  const std::uint64_t now = clock_.NowUs();
  if (lastTickUs_ != 0 && now > lastTickUs_) {
    longestTurnGapUs_ = std::max(longestTurnGapUs_, now - lastTickUs_);
  }
  ++turns_;

  reader::LogLine line;
  const bool external = power_.ExternalPower();
  if (external != external_) {
    external_ = external;
    line.Text("t=").Number(Seconds(now)).Text(external ? " USB power connected" : " USB power disconnected");
    Put(line.View());
  }
  const bool chargeDone = power_.ChargeDone();
  if (chargeDone != chargeDone_) {
    chargeDone_ = chargeDone;
    if (chargeDone) {
      line.Clear();
      line.Text("t=").Number(Seconds(now)).Text(" the charger reports the charge done");
      Put(line.View());
    }
  }

  for (std::size_t i = 0; i < pendingCount_; ++i) {
    const Pending& pending = pending_[i];
    line.Clear();
    line.Text("t=").Number(Seconds(pending.seenUs)).Text(" ").Text(KindName(pending.event.kind));
    if (core::IsButton(pending.event.kind)) {
      line.Text(" ").Text(ButtonName(pending.event.button));
    }
    line.Text(", received by the loop ")
        .Number(pending.seenUs > pending.event.timeUs ? pending.seenUs - pending.event.timeUs : 0)
        .Text(" us after the reading that first showed it");
    Put(line.View());
  }
  pendingCount_ = 0;

  const std::uint32_t finished = viewer_.Refreshes();
  if (finished != refreshesSeen_) {
    refreshes_ += finished - refreshesSeen_;
    refreshesSeen_ = finished;
    line.Clear();
    line.Text("t=").Number(Seconds(now)).Text(" refresh ").Number(finished).Text(" took ");
    line.Number(viewer_.LastRefreshUs()).Text(" us");
    Put(line.View());
  }

  TurnPages(now);
  SendSomeOfTheTail();
  // Scheduled the same way as the lines, so that a line written every
  // second has a reading in it, taken before the line.
  if (now >= nextCurrentUs_) {
    ReadCurrent();
    nextCurrentUs_ += kCurrentEveryUs;
    if (nextCurrentUs_ <= now) {
      nextCurrentUs_ = now + kCurrentEveryUs;  // Readings were missed: the check does not make them up.
    }
  }
  if (now >= nextLineUs_) {
    WriteIntervalLine(now);
  }

  holdingAwake_ = external_ || now - beganUs_ < settings_.awakeAtStartUs || tailSent_ < tailLength_;
  // The check counts the gap between turns from the end of this one, so
  // that the gap measures the wait and not the writing above.
  lastTickUs_ = clock_.NowUs();
}

void PowerCheck::TurnPages(std::uint64_t now) noexcept {
  if (settings_.turnEveryUs == 0 || settings_.phaseUs == 0) {
    return;
  }
  const bool turning = ((now - beganUs_) / settings_.phaseUs) % 2 == 1;
  if (turning != turning_) {
    turning_ = turning;
    nextTurnUs_ = now;
    reader::LogLine line;
    line.Text("t=").Number(Seconds(now));
    if (turning) {
      line.Text(" the check turns a page every ");
      AddDuration(line, settings_.turnEveryUs);
      line.Text(" from now");
    } else {
      line.Text(" the check turns no pages from now");
    }
    Put(line.View());
  }
  if (turning_ && now >= nextTurnUs_) {
    viewer_.Turn();
    nextTurnUs_ += settings_.turnEveryUs;
    if (nextTurnUs_ <= now) {
      nextTurnUs_ = now + settings_.turnEveryUs;  // Turns were missed: the check does not make them up.
    }
  }
}

void PowerCheck::ChooseLoad(std::uint64_t now) noexcept {
  if (settings_.keepBusy == nullptr || settings_.busyLines == 0) {
    return;
  }
  // Where a gauge measures the current, that shows whether the battery powers
  // the device, even on a device that cannot tell whether USB power is
  // present.
  bool busy = false;
  if (external_ || (hasGauge_ && lastCurrent_.milliamps >= 0)) {
    linesOnBattery_ = 0;
    nearlyEmpty_ = false;
  } else {
    ++linesOnBattery_;
    busy = !nearlyEmpty_ && linesOnBattery_ % (settings_.idleLines + settings_.busyLines) >= settings_.idleLines;
  }
  if (busy == busy_) {
    return;
  }
  reader::LogLine line;
  line.Text("t=").Number(Seconds(now));
  if (!settings_.keepBusy(busy) && busy) {
    settings_.keepBusy = nullptr;
    line.Text(" the check cannot keep the processor busy, so it leaves it idle");
  } else {
    busy_ = busy;
    line.Text(busy ? " the check keeps the processor busy from now" : " the check leaves the processor idle from now");
  }
  Put(line.View());
}

void PowerCheck::WriteIntervalLine(std::uint64_t now) noexcept {
  const core::BatteryReading battery = power_.Battery();
  const core::SleepStats sleeping = power_.Sleeping();
  const core::InputStats input = input_.Stats();
  const std::uint64_t interval = now - lastLineUs_;
  const std::uint64_t asleep = std::min(sleeping.asleepUs - sleepBefore_.asleepUs, interval);

  reader::LogLine line;
  line.Text("t=").Number(Seconds(now)).Text(" usb=").Number(external_ ? 1 : 0);
  line.Text(" mv=").Number(battery.millivolts).Text(" lo=").Number(battery.least).Text(" hi=").Number(battery.most);
  line.Text(" asleep_ms=").Number(asleep / 1000).Text(" awake_ms=").Number((interval - asleep) / 1000);
  line.Text(" sleeps=").Number(sleeping.sleeps - sleepBefore_.sleeps);
  line.Text(" turns=").Number(turns_).Text(" turn_gap_us=").Number(longestTurnGapUs_);
  line.Text(" reads=").Number(input.readings - inputBefore_.readings);
  line.Text(" read_gap_us=").Number(input.longestGapUs);
  line.Text(" unsettled=").Number(input.unsettled - inputBefore_.unsettled);
  line.Text(" events=").Number(events_).Text(" refreshes=").Number(refreshes_);
  if (!battery.ok) {
    line.Text(" unread");
  } else if (!battery.calibrated) {
    line.Text(" uncalibrated");
  }
  Put(line.View());
  if (hasGauge_) {
    WriteGaugeLine(now, battery);
  } else {
    WriteLevelLine(now, battery);
  }

  ++lines_;
  lastLineUs_ = now;
  nextLineUs_ += settings_.lineUs;
  if (nextLineUs_ <= now) {
    nextLineUs_ = now + settings_.lineUs;  // Lines were missed: the check does not make them up.
  }
  sleepBefore_ = sleeping;
  inputBefore_ = input;
  turns_ = 0;
  longestTurnGapUs_ = 0;
  events_ = 0;
  refreshes_ = 0;

  // A run that nobody ends must not drain the battery.
  const std::uint32_t stop = settings_.stopMillivolts;
  const bool low = battery.ok && stop != 0 &&
                   (external_ ? battery.millivolts + kStopWhateverUnderMv < stop : battery.millivolts < stop);
  nearlyEmpty_ = nearlyEmpty_ || low;
  // The load of a busy processor lowers the voltage, so such a line does not
  // count.
  lowLines_ = low && !busy_ ? lowLines_ + 1 : 0;
  if (lowLines_ < kStopAfterLines) {
    ChooseLoad(now);
    return;
  }
  // A panel that works shows the screen all black first.
  const bool closing = viewer_.CurrentState() == reader::PatternViewer::State::kReady;
  line.Clear();
  line.Text("t=").Number(Seconds(now)).Text(" the battery has read too low on ").Number(kStopAfterLines);
  line.Text(closing ? " lines in a row: the check shows a black screen and switches the device off"
                    : " lines in a row: the check switches the device off");
  Put(line.View());
  if (file_ != core::kNoFile) {
    storage_.Close(file_);
    file_ = core::kNoFile;
  }
  if (closing) {
    state_ = State::kClosing;
    closingSinceUs_ = now;
    viewer_.Close();
    return;
  }
  SwitchOff();
}

void PowerCheck::SwitchOff() noexcept {
  power_.SwitchOff();
  // Still running. Sleep instead, as the application does at a low voltage.
  // If we reached the time limit with the panel still busy, give it more
  // time to finish before sleeping, and try switching off again in a minute.
  // A board with a wake-only key sleeps by switching off on battery.
  // On USB its Sleep() would restart the check each time it stopped.
  const bool canSleep = power_.CanSleep() && (!power_.WakeOnlyKey() || power_.ConfirmOnBattery());
  if (canSleep && viewer_.CurrentState() == reader::PatternViewer::State::kReady) {
    closingSinceUs_ = clock_.NowUs();
    return;
  }
  state_ = State::kSwitchedOff;
  if (canSleep) {
    power_.Sleep();
  }
}

void PowerCheck::ReadCurrent() noexcept {
  const core::BatteryCurrent current = power_.Current();
  ++currentAsks_;
  if (!current.ok) {
    return;
  }
  hasGauge_ = true;
  const bool first = currentReadings_ == 0;
  leastMilliamps_ = first ? current.milliamps : std::min(leastMilliamps_, current.milliamps);
  mostMilliamps_ = first ? current.milliamps : std::max(mostMilliamps_, current.milliamps);
  currentSum_ += current.milliamps;
  ++currentReadings_;
  lastCurrent_ = current;
}

void PowerCheck::WriteGaugeLine(std::uint64_t now, const core::BatteryReading& battery) noexcept {
  if (currentAsks_ == 0) {
    return;  // No request to the gauge since the last line.
  }
  reader::LogLine line;
  line.Text("t=").Number(Seconds(now)).Text(" gauge");
  if (currentReadings_ == 0) {
    line.Text(" unread");
  } else {
    // The mean to the nearest milliamp, rounding a half away from zero.
    const auto count = static_cast<std::int64_t>(currentReadings_);
    const std::int64_t mean = (currentSum_ >= 0 ? currentSum_ + (count / 2) : currentSum_ - (count / 2)) / count;
    line.Text(" ma=").Signed(mean).Text(" lo=").Signed(leastMilliamps_).Text(" hi=").Signed(mostMilliamps_);
    line.Text(" readings=").Number(currentReadings_).Text(" mah=").Number(lastCurrent_.remainingMah);
    line.Text(" full_mah=").Number(lastCurrent_.fullMah).Text(" percent=").Number(lastCurrent_.percent);
    line.Text(" counted_mah=").Signed(lastCurrent_.countedOutMah);
    if (battery.ok) {
      level_.Update(reader::BatteryLevel::ReadingOf(battery, lastCurrent_, std::nullopt, external_, chargeDone_));
    }
    AddLevel(line, level_);
  }
  Put(line.View());
  currentSum_ = 0;
  currentAsks_ = 0;
  currentReadings_ = 0;
}

void PowerCheck::WriteLevelLine(std::uint64_t now, const core::BatteryReading& battery) noexcept {
  const std::optional<std::uint8_t> gaugePercent = power_.GaugePercent();
  if (power_.Model() == nullptr && !gaugePercent) {
    return;
  }
  if (battery.ok) {
    level_.Update(reader::BatteryLevel::ReadingOf(battery, {}, gaugePercent, external_, chargeDone_));
  }
  reader::LogLine line;
  line.Text("t=").Number(Seconds(now)).Text(" battery");
  if (gaugePercent) {
    line.Text(" percent=").Number(*gaugePercent);
  }
  AddLevel(line, level_);
  Put(line.View());
}

void PowerCheck::Put(std::string_view line) noexcept {
  if (file_ != core::kNoFile) {
    std::array<std::uint8_t, core::kMaxTextLength + 1> bytes{};
    const std::size_t length = std::min(line.size(), core::kMaxTextLength);
    std::transform(line.begin(), line.begin() + static_cast<std::ptrdiff_t>(length), bytes.begin(),
                   [](char ch) { return static_cast<std::uint8_t>(ch); });
    bytes[length] = '\n';
    core::StorageStatus status = storage_.WriteAt(file_, offset_, std::span(bytes).first(length + 1));
    if (status == core::StorageStatus::kOk) {
      status = storage_.Sync(file_);
    }
    if (status == core::StorageStatus::kOk) {
      offset_ += static_cast<std::uint32_t>(length + 1);
    } else {
      storage_.Close(file_);
      file_ = core::kNoFile;
      reader::LogLine lost;
      lost.Text("power check: the check cannot write its file (")
          .Text(core::StorageStatusName(status))
          .Text("). It sends its lines only on the stream.");
      Say(lost.View());
    }
  }
  Say(line);
}

void PowerCheck::Say(std::string_view line) noexcept {
  // Lines of the record begin "t=". On the stream, the check marks them as
  // its own, as its other lines already are.
  if (line.starts_with("t=") || line.starts_with("| ")) {
    reader::LogLine marked;
    marked.Text("power: ").Text(line);
    (void)stream_.SendText(marked.View());
    return;
  }
  (void)stream_.SendText(line);
}

const PowerCheck* CheckPower(reader::App& app, const PowerCheck::Settings& settings) noexcept {
  const reader::Services& device = app.Device();
  return Added(app, new (std::nothrow) PowerCheck(device.storage, device.clock, device.power, device.input,
                                                  app.Viewer(), app.Stream(), device.startCause, settings,
                                                  device.startDetail != nullptr ? device.startDetail : ""));
}

}  // namespace bn::checks
