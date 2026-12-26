#include "hw/touch_gate.h"

#include <gtest/gtest.h>

#include <atomic>
#include <thread>

namespace {

using bn::hw::TouchGate;

TEST(TouchGate, TakesNoFingerUntilItOpens) {
  TouchGate gate;
  for (int tap = 0; tap < 3; ++tap) {
    EXPECT_FALSE(gate.Takes(true));
    EXPECT_FALSE(gate.Takes(false));
  }
  gate.Open();
  EXPECT_TRUE(gate.Takes(true));
  EXPECT_TRUE(gate.Takes(true));
  EXPECT_TRUE(gate.Takes(false));
  EXPECT_TRUE(gate.Takes(true));
}

TEST(TouchGate, IgnoresAFingerAlreadyDownAsItOpensUntilItLifts) {
  TouchGate gate;
  EXPECT_FALSE(gate.Takes(true));
  gate.Open();
  EXPECT_FALSE(gate.Takes(true));
  EXPECT_FALSE(gate.Takes(true));
  EXPECT_FALSE(gate.Takes(false)) << "the lift of a landing that the application never saw";
  EXPECT_TRUE(gate.Takes(true));
}

// A port that reads its panel on an interrupt reads nothing while nothing
// touches the glass.
TEST(TouchGate, TakesTheFirstFingerWithNoReadingBeforeIt) {
  TouchGate gate;
  gate.Open();
  EXPECT_TRUE(gate.Takes(true));
}

TEST(TouchGate, ClosesAgainForTheNextRun) {
  TouchGate gate;
  gate.Open();
  EXPECT_TRUE(gate.Takes(true));
  gate.Close();
  EXPECT_FALSE(gate.Takes(true));
  EXPECT_FALSE(gate.Takes(false));
  EXPECT_FALSE(gate.Takes(true));
  gate.Open();
  EXPECT_FALSE(gate.Takes(false));
  EXPECT_TRUE(gate.Takes(true));
}

// The application's task opens the gate while the input's task follows a
// finger, on two cores. Whenever that happens, the first thing taken is a
// landing, never the rest of a contact that began before.
TEST(TouchGate, OpensBetweenContactsWhileAnotherThreadFollowsAFinger) {
  for (int run = 0; run < 2'000; ++run) {
    TouchGate gate;
    std::atomic<bool> following{false};
    std::thread application([&] {
      while (!following.load(std::memory_order_relaxed)) {
        std::this_thread::yield();
      }
      gate.Open();
    });
    bool taken = false;
    bool wasDown = false;
    for (int reading = 0; !taken; ++reading) {
      // Three readings of a finger, and then three of none.
      const bool down = reading % 6 < 3;
      taken = gate.Takes(down);
      ASSERT_FALSE(taken && wasDown) << "run " << run << ", reading " << reading;
      wasDown = down;
      following.store(true, std::memory_order_relaxed);
    }
    application.join();
  }
}

}  // namespace
