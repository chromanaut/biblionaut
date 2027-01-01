#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "app/device_check.h"
#include "core/clock.h"
#include "core/input.h"
#include "core/power.h"
#include "core/start.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "settings/battery_level.h"
#include "trials/pattern_viewer.h"

namespace bn::checks {

// Records the battery, the sleep, the loop, the buttons, and the refreshes of a
// device in one PowerMode, so that a run on the battery can be compared with a
// run in another mode. docs/power.md (Keeping a record of the battery)
// describes the runs, the fields of each line, and the rules below.
//
// At each start, the check creates a new text file in kFolder for the record.
// It writes and syncs each line immediately, so a run that loses its power
// loses at most one interval. The check also sends each line on the diagnostic
// stream. At each start, it also sends the last lines of the previous file. It
// never deletes a file.
//
// Working() returns true while USB power is present and for the first minute
// after each start, because a computer cannot reach a sleeping device over USB.
//
// The run ends when the battery reads under the stop voltage for
// kStopAfterLines lines in a row. The check then closes the file, shows a black
// screen if the panel works, and switches the device off, so that the run does
// not drain the battery.
//
// Used by one task.
class PowerCheck final : public reader::DeviceCheck {
 public:
  struct Settings {
    core::PowerMode mode = core::PowerMode::kAwake;
    // The check switches the device off after kStopAfterLines lines in a row
    // with the battery under this voltage. With USB power present, the voltage
    // must be much lower. 0: never.
    std::uint32_t stopMillivolts = 3400;
    // The time between two lines.
    std::uint64_t lineUs = 60'000'000;
    // How long the check keeps the device awake after the start, in every mode.
    std::uint64_t awakeAtStartUs = 60'000'000;
    // The time between two page turns in a phase of page turns. 0: the check
    // turns no pages and has no phases.
    std::uint64_t turnEveryUs = 0;
    // The length of each phase. The first phase has no page turns.
    std::uint64_t phaseUs = 900'000'000;
    // Keeps the processor busy or leaves it idle, and returns false if it
    // cannot (hw::KeepProcessorBusy()). The check calls it only after it writes
    // a line, so that each line covers one load. Null: the processor stays
    // idle.
    bool (*keepBusy)(bool busy) noexcept = nullptr;
    // On the battery, the check alternates: it leaves the processor idle for
    // idleLines lines, and then keeps it busy for busyLines lines. If busyLines
    // is 0, the processor stays idle.
    std::uint32_t idleLines = 5;
    std::uint32_t busyLines = 25;
  };

  enum class State : std::uint8_t {
    kIdle,  // Never begun.
    kRunning,
    kClosing,      // The battery read too low, and the viewer is showing the black screen.
    kSwitchedOff,  // The check tried to switch the device off, and the device stays on.
  };

  static constexpr int kStopAfterLines = 3;
  // The highest number of a file. If every number is in use, the check sends
  // its lines only on the stream.
  static constexpr std::uint32_t kMaxFiles = 9999;
  // How much of the end of the previous file the check sends on the stream.
  static constexpr std::size_t kTailBytes = 1024;
  static constexpr std::string_view kFolder = "/biblionaut-power";
  // The time between two readings of the battery's gauge. The gauge measures
  // the current this often.
  static constexpr std::uint64_t kCurrentEveryUs = 1'000'000;
  // How long the check waits for the black screen before it switches the device
  // off.
  static constexpr std::uint64_t kClosingAtMostUs = 60'000'000;

  // `startDetail` is the hardware's own report of the start
  // (hw::StartDetail()). The check writes it in the second line. Everything
  // passed in must outlast the check.
  PowerCheck(core::Storage& storage, core::Clock& clock, core::Power& power, core::Input& input,
             reader::PatternViewer& viewer, core::TraceStream& stream, core::StartCause startCause,
             const Settings& settings, std::string_view startDetail = {}) noexcept;

  PowerCheck(const PowerCheck&) = delete;
  PowerCheck& operator=(const PowerCheck&) = delete;
  ~PowerCheck() override;

  // Begins the record. If the record has begun but has no file, for example
  // because the device had no card, tries again to create one.
  void Begin() noexcept override;

  void Tick() noexcept override;

  // Returns whether the check keeps the device awake, or waits for the black
  // screen.
  bool Working() const noexcept override {
    return (state_ == State::kRunning && holdingAwake_) || state_ == State::kClosing;
  }

  // Returns true, because the check also reports on the stream.
  bool BeginsWithoutStorage() const noexcept override { return true; }

  void OnInput(const core::InputEvent& event) noexcept override;

  State CurrentState() const noexcept { return state_; }
  // The number of the current file, or 0 if there is none.
  std::uint32_t FileNumber() const noexcept { return file_ == core::kNoFile ? 0 : number_; }
  // How many interval lines the check has made.
  std::uint32_t Lines() const noexcept { return lines_; }

 private:
  // Finds the first unused number, reads the end of the file before it, and
  // creates the file.
  void OpenFile() noexcept;
  void KeepTailOf(std::uint32_t number) noexcept;
  void SendSomeOfTheTail() noexcept;
  void WriteIntervalLine(std::uint64_t now) noexcept;
  // Switches the device off. If the device stays on, puts it to sleep once the
  // panel is at rest, if it can sleep.
  void SwitchOff() noexcept;
  // Starts each phase, and turns each page, when it is due.
  void TurnPages(std::uint64_t now) noexcept;
  // Chooses after each interval line whether the processor is busy until the
  // next line.
  void ChooseLoad(std::uint64_t now) noexcept;
  // Reads the gauge, and adds its reading to the counts if there is one.
  void ReadCurrent() noexcept;
  // Each writes a second line after an interval line. WriteIntervalLine() calls
  // the first if the gauge has returned a current (hasGauge_), and the second
  // if not.
  void WriteGaugeLine(std::uint64_t now, const core::BatteryReading& battery) noexcept;
  void WriteLevelLine(std::uint64_t now, const core::BatteryReading& battery) noexcept;
  // Writes a line to the file, if there is one, and sends it on the stream.
  void Put(std::string_view line) noexcept;
  // Sends a line only on the stream.
  void Say(std::string_view line) noexcept;
  std::uint64_t Seconds(std::uint64_t now) const noexcept { return (now - beganUs_) / 1'000'000; }

  core::Storage& storage_;
  core::Clock& clock_;
  core::Power& power_;
  core::Input& input_;
  reader::PatternViewer& viewer_;
  core::TraceStream& stream_;
  core::StartCause startCause_;
  std::string_view startDetail_;
  Settings settings_;

  State state_ = State::kIdle;
  bool holdingAwake_ = false;
  bool external_ = false;
  bool chargeDone_ = false;
  core::FileHandle file_ = core::kNoFile;
  std::uint32_t number_ = 0;
  std::uint32_t offset_ = 0;  // The position of the next line in the file.
  std::uint64_t beganUs_ = 0;
  std::uint64_t lastLineUs_ = 0;
  std::uint64_t nextLineUs_ = 0;
  std::uint64_t lastTickUs_ = 0;
  std::uint32_t lines_ = 0;
  int lowLines_ = 0;      // Lines in a row with the battery under the stop voltage.
  bool turning_ = false;  // Whether the current phase has page turns.
  std::uint64_t nextTurnUs_ = 0;
  bool busy_ = false;                 // Whether the check keeps the processor busy.
  bool nearlyEmpty_ = false;          // Whether the battery has read low, which ends the busy phases.
  std::uint32_t linesOnBattery_ = 0;  // Lines in a row with the battery powering the device.
  std::uint64_t closingSinceUs_ = 0;

  // The counts since the last line.
  std::uint32_t turns_ = 0;
  std::uint64_t longestTurnGapUs_ = 0;
  std::uint32_t events_ = 0;
  std::uint32_t refreshes_ = 0;
  // The gauge's readings since the last line.
  std::int64_t currentSum_ = 0;
  std::uint32_t currentAsks_ = 0;
  std::uint32_t currentReadings_ = 0;  // The requests that the gauge answered.
  std::int16_t leastMilliamps_ = 0;
  std::int16_t mostMilliamps_ = 0;
  core::BatteryCurrent lastCurrent_;  // The gauge's last answer.
  // The level that the application calculates.
  reader::BatteryLevel level_;
  bool hasGauge_ = false;  // Whether the gauge has returned a current since the start.
  std::uint64_t nextCurrentUs_ = 0;
  // The values at the last line or the last turn, to calculate the differences.
  core::SleepStats sleepBefore_;
  core::InputStats inputBefore_;
  std::uint32_t refreshesSeen_ = 0;

  // Input events since the last Tick(), and the time of each one's arrival.
  struct Pending {
    core::InputEvent event{};
    std::uint64_t seenUs = 0;
  };
  std::array<Pending, 16> pending_{};
  std::size_t pendingCount_ = 0;

  // The end of the previous file, for the stream.
  std::array<std::uint8_t, kTailBytes> tail_{};
  std::size_t tailLength_ = 0;
  std::size_t tailSent_ = 0;
  std::uint32_t tailNumber_ = 0;
};

}  // namespace bn::checks
