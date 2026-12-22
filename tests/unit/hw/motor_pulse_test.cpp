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

// A motor's line: it records every write, and fails the next `failures`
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
  // The readings every 5 ms leave the motor running until 28 ms have passed.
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
  // One write switched it on and one off; the readings after write nothing.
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
  // Turned on again, a touch buzzes.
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
  // A touch while the motor is to be switched off does not switch it on.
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
  // The write failed, but the line may have taken it.
  line.failures = 1;
  pulse.Touch(0, drive);
  EXPECT_TRUE(pulse.Running());
  pulse.Tick(kReadUs, drive);
  EXPECT_FALSE(pulse.Running());
  EXPECT_EQ(line.writes, (std::vector<bool>{true, false}));
}

// One thread turns the buzz on and off while another touches and reads, as
// the application's task and the input's do on two cores. Whatever the order,
// the motor ends switched off once the touches stop and the buzz has run out.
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
