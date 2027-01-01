#include "hw/motor_pulse.h"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

namespace {

using bn::hw::MotorPulse;

constexpr std::uint64_t kLengthUs = 28'000;
constexpr std::uint64_t kReadUs = 5'000;

// The line of a motor. It records every write, and fails the next `failures`
// writes.
struct Line {
  std::vector<bool> writes;
  bool running = false;
  int failures = 0;

  bool Write(bool on) {
    writes.push_back(on);
    if (failures > 0) {
      --failures;
      return false;
    }
    running = on;
    return true;
  }
};

TEST(MotorPulse, RetriesStoppingAMotorLeftRunningAtStartupEvenWithVibrationDisabled) {
  MotorPulse pulse(kLengthUs);
  Line line;
  line.running = true;
  line.failures = 2;
  const auto drive = [&line](bool on) { return line.Write(on); };
  pulse.Stop(drive);
  EXPECT_TRUE(pulse.Running());
  pulse.Touch(0, drive);
  pulse.SetOn(false);
  pulse.Tick(kReadUs, drive);
  EXPECT_TRUE(line.running);
  pulse.Tick(2 * kReadUs, drive);
  EXPECT_FALSE(line.running);
  EXPECT_FALSE(pulse.Running());
  pulse.Tick(3 * kReadUs, drive);
  EXPECT_EQ(line.writes, (std::vector<bool>{false, false, false}));
}

TEST(MotorPulse, BuzzesFromTheTouchUntilTheFirstReadingAfterItsLength) {
  MotorPulse pulse(kLengthUs);
  Line line;
  const auto drive = [&line](bool on) { return line.Write(on); };
  EXPECT_TRUE(pulse.On());
  pulse.Touch(1'000, drive);
  EXPECT_TRUE(line.running);
  EXPECT_TRUE(pulse.Running());
  // A reading every 5 ms does not stop the motor until kLengthUs has passed.
  std::uint64_t now = 1'000;
  while (now + kReadUs - 1'000 < kLengthUs) {
    now += kReadUs;
    pulse.Tick(now, drive);
    EXPECT_TRUE(line.running) << now;
  }
  now += kReadUs;
  pulse.Tick(now, drive);
  EXPECT_FALSE(line.running);
  EXPECT_FALSE(pulse.Running());
  EXPECT_EQ(now, 31'000U);
  // One write switched the motor on and one switched it off. Later readings
  // write nothing.
  pulse.Tick(now + kReadUs, drive);
  EXPECT_EQ(line.writes, (std::vector<bool>{true, false}));
}

TEST(MotorPulse, TimesTheBuzzAgainFromATouchWhileTheMotorRuns) {
  MotorPulse pulse(kLengthUs);
  Line line;
  const auto drive = [&line](bool on) { return line.Write(on); };
  pulse.Touch(0, drive);
  pulse.Touch(20'000, drive);
  pulse.Tick(30'000, drive);
  EXPECT_TRUE(line.running);
  pulse.Tick(48'000, drive);
  EXPECT_FALSE(line.running);
  EXPECT_EQ(line.writes, (std::vector<bool>{true, false}));
}

TEST(MotorPulse, LeavesTheMotorStillWhileTheBuzzIsOff) {
  MotorPulse pulse(kLengthUs);
  Line line;
  const auto drive = [&line](bool on) { return line.Write(on); };
  pulse.SetOn(false);
  EXPECT_FALSE(pulse.On());
  pulse.Touch(0, drive);
  pulse.Tick(kLengthUs, drive);
  EXPECT_TRUE(line.writes.empty());
  EXPECT_FALSE(pulse.Running());
  // After SetOn(true), a touch starts a buzz again.
  pulse.SetOn(true);
  pulse.Touch(100'000, drive);
  EXPECT_TRUE(line.running);
}

TEST(MotorPulseSwitch, TurnsItsPulseOffAndOnForTheApplication) {
  MotorPulse pulse(kLengthUs);
  bn::hw::MotorPulseSwitch buzz(pulse);
  bn::core::Haptics& haptics = buzz;
  EXPECT_TRUE(haptics.On());
  haptics.SetOn(false);
  EXPECT_FALSE(haptics.On());
  EXPECT_FALSE(pulse.On());
  Line line;
  const auto drive = [&line](bool on) { return line.Write(on); };
  pulse.Touch(0, drive);
  EXPECT_TRUE(line.writes.empty());
  haptics.SetOn(true);
  EXPECT_TRUE(pulse.On());
  pulse.Touch(1, drive);
  EXPECT_TRUE(line.running);
}

TEST(MotorPulse, EndsABuzzUnderWayAtItsUsualTimeAfterTheBuzzIsTurnedOff) {
  MotorPulse pulse(kLengthUs);
  Line line;
  const auto drive = [&line](bool on) { return line.Write(on); };
  pulse.Touch(0, drive);
  pulse.SetOn(false);
  pulse.Tick(kLengthUs - 1, drive);
  EXPECT_TRUE(line.running);
  pulse.Tick(kLengthUs, drive);
  EXPECT_FALSE(line.running);
  EXPECT_FALSE(pulse.Running());
}

TEST(MotorPulse, SwitchesTheMotorOffAtEachReadingUntilAWriteSucceeds) {
  MotorPulse pulse(kLengthUs);
  Line line;
  const auto drive = [&line](bool on) { return line.Write(on); };
  pulse.Touch(0, drive);
  line.failures = 2;
  pulse.Tick(kLengthUs, drive);
  EXPECT_TRUE(pulse.Running());
  // A touch does not start the motor while a write to switch it off is
  // outstanding.
  pulse.Touch(kLengthUs + 1'000, drive);
  pulse.Tick(kLengthUs + kReadUs, drive);
  EXPECT_TRUE(pulse.Running());
  pulse.Tick(kLengthUs + 2 * kReadUs, drive);
  EXPECT_FALSE(pulse.Running());
  EXPECT_FALSE(line.running);
  EXPECT_EQ(line.writes, (std::vector<bool>{true, false, false, false}));
}

TEST(MotorPulse, SwitchesTheMotorOffAfterAWriteThatFailedToSwitchItOn) {
  MotorPulse pulse(kLengthUs);
  Line line;
  const auto drive = [&line](bool on) { return line.Write(on); };
  // The write failed, but the line may have changed.
  line.failures = 1;
  pulse.Touch(0, drive);
  EXPECT_TRUE(pulse.Running());
  pulse.Tick(kReadUs, drive);
  EXPECT_FALSE(pulse.Running());
  EXPECT_EQ(line.writes, (std::vector<bool>{true, false}));
}

// One thread turns the buzz on and off while another thread makes touches and
// readings, as the application's task and the input's task do on two cores. In
// any order, the motor must be off after the touches have stopped and the buzz
// has ended.
TEST(MotorPulse, EndsWithTheMotorOffWhileAnotherThreadTurnsTheBuzzOnAndOff) {
  MotorPulse pulse(kLengthUs);
  Line line;
  const auto drive = [&line](bool on) { return line.Write(on); };
  std::atomic<bool> done{false};
  std::thread setter([&] {
    bool on = false;
    while (!done.load(std::memory_order_relaxed)) {
      pulse.SetOn(on);
      on = !on;
    }
  });
  std::uint64_t now = 0;
  for (int reading = 0; reading < 20'000; ++reading) {
    now += kReadUs;
    if (reading % 7 == 0) {
      pulse.Touch(now, drive);
    }
    pulse.Tick(now, drive);
  }
  done.store(true, std::memory_order_relaxed);
  setter.join();
  pulse.Tick(now + kLengthUs, drive);
  EXPECT_FALSE(line.running);
  EXPECT_FALSE(pulse.Running());
}

}  // namespace
