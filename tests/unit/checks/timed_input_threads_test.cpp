#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <thread>

#include "checks/timed_input.h"
#include "core/input.h"

namespace {

using bn::checks::TimedInput;
using bn::core::Button;
using bn::core::InputEvent;
using bn::core::InputEventKind;

// The clock that both threads read, as the firmware's loop and its timer task
// both read ESP-IDF's.
std::uint64_t NowUs() {
  const auto now = std::chrono::steady_clock::now().time_since_epoch();
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(now).count());
}

constexpr std::array kButtons = {Button::kBack,  Button::kConfirm, Button::kLeft,
                                 Button::kRight, Button::kUp,      Button::kDown};

// The step at `index` of the script for `round`: another button and another
// kind of event than in the round before. The steps of some rounds are all
// due at once, and those of others are a microsecond or two apart, so that
// the application reads the first while the timer still adds the rest.
TimedInput::Step StepOf(std::uint32_t round, std::size_t index) {
  return {.afterUs = static_cast<std::uint32_t>(index) * (round % 3),
          .button = kButtons[(round + index) % kButtons.size()],
          .kind = (round + index) % 2 == 0 ? InputEventKind::kPress : InputEventKind::kRelease};
}

// One thread arms scripts and reads their events, as the firmware's loop does,
// while another samples the clock, as the timer task does, each on its own
// core. Only TimedInput orders what they share: the script, which the loop
// writes and the timer reads, and the events, which the timer writes and the
// loop reads. The loop writes the next script over the last one. Under
// ThreadSanitizer (the threads preset), a read or a write that nothing orders
// is reported and fails the test, whether or not it went wrong this time.
//
// The test cannot show everything. The flag that arms a script and the count
// of its events each order the script by themselves, so nothing is reported
// when only the flag's orderings are missing. And Arm() must wait until the
// timer has cleared the flag, which it does a moment after it counts the last
// event: too short a moment for a test to arrive in. Check both by reading
// Arm() and Sample().
TEST(TimedInput, DeliversEachScriptThatOneThreadArmsWhileAnotherSamples) {
  constexpr std::uint32_t kRounds = 3000;
  // Far longer than the rounds take on a busy computer. A script that is lost
  // fails the test then, instead of keeping it waiting.
  constexpr std::uint64_t kLimitUs = 60'000'000;
  const std::uint64_t giveUpAt = NowUs() + kLimitUs;
  TimedInput input;
  // The timer task runs for as long as the firmware does. This only ends the
  // thread, after the last round.
  std::atomic<bool> over{false};
  std::uint32_t wakes = 0;  // How often the timer would have woken the loop.
  std::thread timer([&input, &over, &wakes] {
    while (!over.load(std::memory_order_relaxed)) {
      if (input.Sample(NowUs())) {
        ++wakes;
      }
      std::this_thread::yield();
    }
  });

  std::array<TimedInput::Step, TimedInput::kCapacity> script{};
  std::uint32_t wrong = 0;
  std::uint32_t delivered = 0;  // Scripts whose events all came.
  bool lost = false;
  for (std::uint32_t round = 0; round < kRounds && !lost; ++round) {
    const std::size_t count = 1 + (round % TimedInput::kCapacity);
    for (std::size_t i = 0; i < count; ++i) {
      script[i] = StepOf(round, i);
    }
    // The timer may not have finished with the last script yet, even though
    // the loop has read all of its events: the loop then tries again.
    std::uint64_t armedAt = NowUs();
    while (!lost && !input.Arm(armedAt, std::span<const TimedInput::Step>(script).first(count))) {
      std::this_thread::yield();
      armedAt = NowUs();
      lost = armedAt > giveUpAt;
    }
    std::uint64_t last = armedAt;
    for (std::size_t i = 0; i < count && !lost;) {
      InputEvent event{};
      if (!input.Next(event)) {
        std::this_thread::yield();
        lost = NowUs() > giveUpAt;
        continue;
      }
      // An event never carries a time before its step was due, or before the
      // event that came first.
      const bool right = event.button == script[i].button && event.kind == script[i].kind &&
                         event.timeUs >= armedAt + script[i].afterUs && event.timeUs >= last;
      wrong += right ? 0U : 1U;
      last = event.timeUs;
      ++i;
    }
    InputEvent extra{};
    wrong += input.Next(extra) ? 1U : 0U;
    delivered += lost ? 0U : 1U;
  }
  over.store(true, std::memory_order_relaxed);
  timer.join();
  EXPECT_EQ(delivered, kRounds) << "a script was lost";
  EXPECT_EQ(wrong, 0U);
  EXPECT_TRUE(input.Idle());
  // Each script has at least one event, and each Sample() that added events
  // asked for the loop to be woken.
  EXPECT_GE(wakes, kRounds);
}

}  // namespace
