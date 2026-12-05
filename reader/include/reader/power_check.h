#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/clock.h"
#include "core/input.h"
#include "core/power.h"
#include "core/start.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "reader/device_check.h"
#include "reader/pattern_viewer.h"

namespace bn::reader {

// Keeps a record of what the device does with its battery, to find out on
// a device what one way of spending idle time costs against another. The
// device is put into one PowerMode and left to run from its battery, and
// what is recorded is set beside the record of another mode afterwards.
//
// The record is a file of text on the card, /biblionaut-power/0001.log
// and so on, a new one at each start with the first number not yet used:
// the diagnostic stream is no use for this, because a device on USB is
// charging and, in some modes, does not sleep. It holds:
//
//   - a first line: the firmware, the mode, why the device started;
//   - a line at every interval (a minute, unless told otherwise) with the
//     seconds since the start, whether USB power is there, the battery's
//     voltage, how long the device was asleep and awake since the last
//     line and how often it went to sleep, how many turns the loop made
//     and the longest it went between two, how often the buttons were
//     read and the longest between two readings, how many changes a
//     reading showed that came to nothing, and how many button events and
//     refreshes there were;
//   - on a device whose battery has a gauge (core::Power::Current()), a
//     line after each of those with what the gauge measured of the
//     current, asked once a second: the mean of its readings since the
//     last line, the least and the most of them, how many there were, and
//     the charge the gauge counts as left;
//   - a line for each button event when it happens, with how long after
//     the reading that first showed it the application had it;
//   - a line for each refresh, with how long it took;
//   - a line when USB power comes or goes.
//
// Each line is written and synced as it is made, so a run that ends
// without warning has lost one interval at the most. The same lines go
// out on the stream, where there is anything to hear them; and at the
// start, so do the last lines of the file before, so that what a run on
// battery recorded can be read as soon as the device is back on USB.
//
// For as long as USB power is there, and for the first minute after a
// start whatever the power, it holds the device awake (Working() says
// so): a device that sleeps cannot be reached over USB, and this is what
// keeps a computer able to reach it, and to put other firmware on it.
//
// When the battery has read under the stop voltage three lines running,
// it says so in the file, closes it and switches the device off, so that
// a run nobody ends does not empty the cell.
//
// It writes to the card only in /biblionaut-power, and removes nothing.
// Used by one task. It is 1.6 KB.
class PowerCheck final : public DeviceCheck {
 public:
  struct Settings {
    core::PowerMode mode = core::PowerMode::kAwake;
    // Under this for kStopAfterLines lines running, the device is
    // switched off. 0: never.
    std::uint32_t stopMillivolts = 3400;
    // How often a line is written.
    std::uint64_t lineUs = 60'000'000;
    // How long after the start the device is held awake whatever its mode.
    std::uint64_t awakeAtStartUs = 60'000'000;
  };

  enum class State : std::uint8_t {
    kIdle,  // Never begun.
    kRunning,
    kSwitchedOff,  // It switched the device off, and the device is one on which that returns.
  };

  static constexpr int kStopAfterLines = 3;
  // Files are numbered from 1 to this. With all of them there, nothing
  // more is written.
  static constexpr std::uint32_t kMaxFiles = 9999;
  // How much of the end of the file before is sent on the stream.
  static constexpr std::size_t kTailBytes = 1024;
  static constexpr std::string_view kFolder = "/biblionaut-power";
  // How often the battery's gauge is asked what it measured: as often as
  // it measures.
  static constexpr std::uint64_t kCurrentEveryUs = 1'000'000;

  PowerCheck(core::Storage& storage, core::Clock& clock, core::Power& power, core::Input& input,
             const PatternViewer& viewer, core::TraceStream& stream, core::StartCause startCause,
             const Settings& settings) noexcept;

  PowerCheck(const PowerCheck&) = delete;
  PowerCheck& operator=(const PowerCheck&) = delete;
  ~PowerCheck() override;

  // Begins the record, unless it is begun. If it is begun but has no file,
  // because there was no card, looks for the card again.
  void Begin() noexcept override;

  void Tick() noexcept override;

  // True while it is holding the device awake: see above.
  bool Working() const noexcept override { return state_ == State::kRunning && holdingAwake_; }

  void OnInput(const core::InputEvent& event) noexcept override;

  State CurrentState() const noexcept { return state_; }
  // The number of the file being written, 0 if there is none.
  std::uint32_t FileNumber() const noexcept { return file_ == core::kNoFile ? 0 : number_; }
  // Lines made so far at the interval.
  std::uint32_t Lines() const noexcept { return lines_; }

 private:
  // Finds the first number not used, keeps the end of the file before it,
  // and makes the file.
  void OpenFile() noexcept;
  void KeepTailOf(std::uint32_t number) noexcept;
  void SendSomeOfTheTail() noexcept;
  void WriteIntervalLine(std::uint64_t now) noexcept;
  // Asks the gauge, if there is one, and counts what it says.
  void ReadCurrent() noexcept;
  // After the interval line, on a device that has a gauge.
  void WriteGaugeLine(std::uint64_t now) noexcept;
  // Writes a line to the file, if there is one, and sends it on the stream.
  void Put(std::string_view line) noexcept;
  // Only on the stream.
  void Say(std::string_view line) noexcept;
  std::uint64_t Seconds(std::uint64_t now) const noexcept { return (now - beganUs_) / 1'000'000; }

  core::Storage& storage_;
  core::Clock& clock_;
  core::Power& power_;
  core::Input& input_;
  const PatternViewer& viewer_;
  core::TraceStream& stream_;
  core::StartCause startCause_;
  Settings settings_;

  State state_ = State::kIdle;
  bool holdingAwake_ = false;
  bool external_ = false;
  core::FileHandle file_ = core::kNoFile;
  std::uint32_t number_ = 0;
  std::uint32_t offset_ = 0;  // Where the next line goes in the file.
  std::uint64_t beganUs_ = 0;
  std::uint64_t lastLineUs_ = 0;
  std::uint64_t nextLineUs_ = 0;
  std::uint64_t lastTickUs_ = 0;
  std::uint32_t lines_ = 0;
  int lowLines_ = 0;  // Lines running with the battery under the stop voltage.

  // Since the last line.
  std::uint32_t turns_ = 0;
  std::uint64_t longestTurnGapUs_ = 0;
  std::uint32_t events_ = 0;
  std::uint32_t refreshes_ = 0;
  // The gauge's readings since the last line.
  std::int64_t currentSum_ = 0;
  std::uint32_t currentAsks_ = 0;
  std::uint32_t currentReadings_ = 0;  // Of those asks, the ones it answered.
  std::int16_t leastMilliamps_ = 0;
  std::int16_t mostMilliamps_ = 0;
  std::uint16_t remainingMah_ = 0;  // As the last reading had it.
  bool hasGauge_ = false;           // A reading has come back since the start.
  std::uint64_t nextCurrentUs_ = 0;
  // As they stood at the last line, or at the last look.
  core::SleepStats sleepBefore_;
  core::InputStats inputBefore_;
  std::uint32_t refreshesSeen_ = 0;

  // Button events taken in since the last Tick(), and when each was.
  struct Pending {
    core::InputEvent event{};
    std::uint64_t seenUs = 0;
  };
  std::array<Pending, 16> pending_{};
  std::size_t pendingCount_ = 0;

  // The end of the file before this one, waiting to go out on the stream.
  std::array<std::uint8_t, kTailBytes> tail_{};
  std::size_t tailLength_ = 0;
  std::size_t tailSent_ = 0;
  std::uint32_t tailNumber_ = 0;
};

}  // namespace bn::reader
