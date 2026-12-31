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

// Records what the device does with its battery, to find out on a device
// what one way of spending idle time costs compared with another. The
// device runs in one PowerMode from its battery, and afterward its record
// is compared with the record of another mode.
//
// The record is a text file on the card, /biblionaut-power/0001.log and so
// on: a new file at each start, with the first number not yet used. The
// diagnostic stream is no use for this, because a device on USB is
// charging and, in some modes, does not sleep. The file holds:
//
//   - a first line: the firmware, the mode, and why the device started;
//   - on a device, a second line with what the hardware reports of the
//     start beyond its cause (hw::StartDetail());
//   - a line at every interval (a minute, unless the settings say
//     otherwise) with the seconds since the start, whether USB power is
//     present, the battery's voltage, how long the device was asleep and
//     awake since the last line and how often it went to sleep, how many
//     turns the loop made and the longest gap between two, how often the
//     buttons were read and the longest gap between two readings, how
//     many changes one reading showed that the readings after it did not
//     confirm, and how many button events and refreshes there were;
//   - on a device whose battery has a gauge that measures its current
//     (core::Power::Current()), a line after each of those with that
//     current, which the check reads once a second: the mean of its readings
//     since the last line, the least and the most of them, how many there
//     were; and, from the last reading, the charge the gauge counts as
//     remaining, the charge it counts a full battery as holding, the
//     percentage it reports, and the charge it has counted out of the
//     battery; and, on a device whose port has a battery model
//     (core::Power::Model()), the level that the application works out
//     (settings/battery_level.h);
//   - on another device whose port has a battery model, a line after each
//     interval's with that level, and with the percentage that the
//     battery's gauge works out, if it has such a gauge
//     (core::Power::GaugePercent());
//   - a line for each button event when it happens, with how long after
//     the reading that first showed the event the application received it;
//   - a line for each refresh, with how long it took;
//   - a line when USB power is connected or disconnected, and when the
//     charger reports the charge done;
//   - with page turns or a busy processor (below), a line at the start of
//     each phase.
//
// With page turns in its settings, the check alternates two phases of the
// same length for as long as it runs: one in which it turns no page, and
// one in which it turns the test pattern's page at a set interval
// (PatternViewer::Turn()). It begins with a phase without page turns. The
// difference between the current the gauge measures in the two kinds of
// phase is what the refreshes cost, and one firmware measures both.
//
// Given a way to keep the processor busy (Settings::keepBusy), the check
// drains the battery faster, for a run that measures the battery
// (docs/battery-calibration.md). A battery reads a lower voltage under a
// heavier load, so the check keeps the processor busy for some lines and
// then leaves it idle for a few, whose voltages are those of a device in
// normal use. It does so only while the battery powers the device, and
// begins with the idle lines, so that the first voltages of a full battery
// are among them. It changes from one to the other just after it writes a
// line, so that each line covers only one of the two. The first line under
// the stop voltage ends the busy phases for the rest of the run, so that the
// last voltages are normal ones too.
//
// The check writes and syncs each line as it makes it, so a run that ends
// without warning loses at most one interval. The same lines go out on
// the stream, where anything is listening. At the start, so do the last
// lines of the previous file, so that what a run on battery recorded can
// be read as soon as the device is back on USB.
//
// For as long as USB power is present, and for the first minute after a
// start whatever the power, the check holds the device awake (Working()
// returns true): a device that sleeps cannot be reached over USB, and
// holding it awake keeps a computer able to reach it and to put other
// firmware on it.
//
// When the battery has read under the stop voltage for three lines in a
// row, the check records that in the file, closes the file and switches
// the device off, so that a run that nobody ends does not drain the cell.
// A line written while the check keeps the processor busy does not count.
// Where the panel works, the check first has the viewer show a screen all
// black (PatternViewer::Close()), which stays on the panel without power,
// so that anyone can see that the run has ended.
//
// It writes to the card only in /biblionaut-power, and removes nothing.
// Used by one task. It is about 1.7 KB.
class PowerCheck final : public reader::DeviceCheck {
 public:
  struct Settings {
    core::PowerMode mode = core::PowerMode::kAwake;
    // The check switches the device off after the battery reads under
    // this for kStopAfterLines lines in a row. 0: never.
    std::uint32_t stopMillivolts = 3400;
    // How often the check writes a line.
    std::uint64_t lineUs = 60'000'000;
    // How long after the start the check holds the device awake, whatever
    // its mode.
    std::uint64_t awakeAtStartUs = 60'000'000;
    // How often the check turns a page in a phase of page turns. 0: it
    // turns none, and has no phases.
    std::uint64_t turnEveryUs = 0;
    // How long each phase lasts.
    std::uint64_t phaseUs = 900'000'000;
    // Keeps the processor busy, or leaves it idle again, and returns false
    // if it cannot (hw::KeepProcessorBusy()). Null: the check never keeps it
    // busy.
    bool (*keepBusy)(bool busy) noexcept = nullptr;
    // How many lines the check leaves the processor idle for, and then keeps
    // it busy for, in turn. No busy lines: it never keeps it busy.
    std::uint32_t idleLines = 5;
    std::uint32_t busyLines = 25;
  };

  enum class State : std::uint8_t {
    kIdle,  // Never begun.
    kRunning,
    kClosing,      // The battery read too low, and the viewer is showing the screen all black.
    kSwitchedOff,  // The check switched the device off, on a device where switching off returns.
  };

  static constexpr int kStopAfterLines = 3;
  // The check numbers files from 1 to this. When all of them exist, it
  // writes no more.
  static constexpr std::uint32_t kMaxFiles = 9999;
  // How much of the end of the previous file the check sends on the
  // stream.
  static constexpr std::size_t kTailBytes = 1024;
  static constexpr std::string_view kFolder = "/biblionaut-power";
  // How often the check reads the battery's gauge: as often as the gauge
  // measures.
  static constexpr std::uint64_t kCurrentEveryUs = 1'000'000;
  // How long the check waits for the screen all black before it switches
  // the device off anyway.
  static constexpr std::uint64_t kClosingAtMostUs = 60'000'000;

  // `startDetail` is what the hardware reports of the start beyond its
  // cause (hw::StartDetail()), which the check writes in the line after
  // the first. It must outlive the check.
  PowerCheck(core::Storage& storage, core::Clock& clock, core::Power& power, core::Input& input,
             reader::PatternViewer& viewer, core::TraceStream& stream, core::StartCause startCause,
             const Settings& settings, std::string_view startDetail = {}) noexcept;

  PowerCheck(const PowerCheck&) = delete;
  PowerCheck& operator=(const PowerCheck&) = delete;
  ~PowerCheck() override;

  // Begins the record, unless it has begun. If it has begun but has no
  // file, because there was no card, looks for the card again.
  void Begin() noexcept override;

  void Tick() noexcept override;

  // True while the check holds the device awake (see above), and while it
  // waits for the screen all black.
  bool Working() const noexcept override {
    return (state_ == State::kRunning && holdingAwake_) || state_ == State::kClosing;
  }

  // The check begins without a card: it still reports what it finds on the
  // stream.
  bool BeginsWithoutStorage() const noexcept override { return true; }

  void OnInput(const core::InputEvent& event) noexcept override;

  State CurrentState() const noexcept { return state_; }
  // The number of the file being written, 0 if there is none.
  std::uint32_t FileNumber() const noexcept { return file_ == core::kNoFile ? 0 : number_; }
  // How many interval lines the check has made so far.
  std::uint32_t Lines() const noexcept { return lines_; }

 private:
  // Finds the first unused number, keeps the end of the file before it,
  // and creates the file.
  void OpenFile() noexcept;
  void KeepTailOf(std::uint32_t number) noexcept;
  void SendSomeOfTheTail() noexcept;
  void WriteIntervalLine(std::uint64_t now) noexcept;
  // Falls back to sleep if the device stays on and the panel is at rest.
  void SwitchOff() noexcept;
  // Starts a phase when one is due, and turns a page when one is due.
  void TurnPages(std::uint64_t now) noexcept;
  // After each interval line: chooses whether the processor is busy until
  // the next one.
  void ChooseLoad(std::uint64_t now) noexcept;
  // Reads the gauge, if there is one, and adds its reading to the counts.
  void ReadCurrent() noexcept;
  // After the interval line: one of these on a device whose gauge measures
  // the current, and the other on any other device.
  void WriteGaugeLine(std::uint64_t now, const core::BatteryReading& battery) noexcept;
  void WriteLevelLine(std::uint64_t now, const core::BatteryReading& battery) noexcept;
  // Writes a line to the file, if there is one, and sends it on the stream.
  void Put(std::string_view line) noexcept;
  // Sends a line on the stream only.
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
  std::uint32_t offset_ = 0;  // Where the next line goes in the file.
  std::uint64_t beganUs_ = 0;
  std::uint64_t lastLineUs_ = 0;
  std::uint64_t nextLineUs_ = 0;
  std::uint64_t lastTickUs_ = 0;
  std::uint32_t lines_ = 0;
  int lowLines_ = 0;      // Consecutive lines with the battery under the stop voltage.
  bool turning_ = false;  // In a phase of page turns.
  std::uint64_t nextTurnUs_ = 0;
  bool busy_ = false;                 // The check keeps the processor busy.
  bool nearlyEmpty_ = false;          // The battery has read low, which ends the busy phases.
  std::uint32_t linesOnBattery_ = 0;  // Consecutive lines with the battery powering the device.
  std::uint64_t closingSinceUs_ = 0;

  // Since the last line.
  std::uint32_t turns_ = 0;
  std::uint64_t longestTurnGapUs_ = 0;
  std::uint32_t events_ = 0;
  std::uint32_t refreshes_ = 0;
  // The gauge's readings since the last line.
  std::int64_t currentSum_ = 0;
  std::uint32_t currentAsks_ = 0;
  std::uint32_t currentReadings_ = 0;  // Of those requests, the ones the gauge answered.
  std::int16_t leastMilliamps_ = 0;
  std::int16_t mostMilliamps_ = 0;
  core::BatteryCurrent lastCurrent_;  // The last of them.
  // The level, as the application works it out.
  reader::BatteryLevel level_;
  bool hasGauge_ = false;  // The gauge has returned a current since the start.
  std::uint64_t nextCurrentUs_ = 0;
  // Their values at the last line, or when the check last looked.
  core::SleepStats sleepBefore_;
  core::InputStats inputBefore_;
  std::uint32_t refreshesSeen_ = 0;

  // Button events received since the last Tick(), and when each arrived.
  struct Pending {
    core::InputEvent event{};
    std::uint64_t seenUs = 0;
  };
  std::array<Pending, 16> pending_{};
  std::size_t pendingCount_ = 0;

  // The end of the previous file, waiting to go out on the stream.
  std::array<std::uint8_t, kTailBytes> tail_{};
  std::size_t tailLength_ = 0;
  std::size_t tailSent_ = 0;
  std::uint32_t tailNumber_ = 0;
};

}  // namespace bn::checks
