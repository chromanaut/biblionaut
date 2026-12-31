#pragma once

#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <optional>

#include "core/input.h"
#include "hw/touch_gate.h"

// A timer samples each board's keys and any polled touch panel every
// few milliseconds. The Eegoread's touch task uses the same
// event queue but wakes on an interrupt.
//
// A board's input derives from PolledInput. Its Start() sets up what it
// reads and then calls StartReading(); its Read() takes one reading. A board
// with buttons gives the buttons that the reading shows to SampleButtons(),
// and a board that follows a finger on its touch panel gives the finger's
// events to QueueFinger().
//
// ESP-IDF's timer task calls Read() and SampleButtons(). Either the timer
// or a board's touch task calls QueueFinger() once StartReading() succeeds.
// The application's task calls Start(), Next(), TakeTouches(), Stats() and
// StopReading().
//
// A board passes what it reads from the glass through Gate(), which ignores
// all of it until the application calls TakeTouches() (hw/touch_gate.h).

namespace bn::hw {

class PolledInput : public core::Input {
 public:
  // How often the timer reads. Since two readings must agree, the sampler
  // accepts a press 5 ms after it is first seen, and dates the press from
  // when it was first seen.
  static constexpr std::uint64_t kReadPeriodUs = 5'000;

  // The number of events that can wait to be collected. A press and its
  // release are two events.
  static constexpr UBaseType_t kQueueLength = 16;
  // A finger's moves leave this many places in the queue free (QueueFinger()).
  static constexpr UBaseType_t kRoomForMoves = 4;

  PolledInput(const PolledInput&) = delete;
  PolledInput& operator=(const PolledInput&) = delete;

  [[nodiscard]] bool Pending() const noexcept final;
  [[nodiscard]] bool Next(core::InputEvent& event) noexcept final;
  void TakeTouches() noexcept final { gate_.Open(); }
  [[nodiscard]] core::InputStats Stats() noexcept final;

 protected:
  PolledInput() = default;
  ~PolledInput() = default;  // Never destroyed through this class.

  // Whether StartReading() has started the timer.
  bool Started() const noexcept { return started_; }

  // Makes the queue and starts the timer, which ESP-IDF lists as `name` (a
  // string literal). Returns false if either could not be made or started; a
  // later call tries again.
  [[nodiscard]] bool StartReading(const char* name) noexcept;

  // Stops the timer, and returns once a reading under way has finished, so
  // that nothing reads the keys or the touch panel after it. Call it from the
  // application's task. Changes nothing if the timer was never started; Start()
  // starts it again.
  void StopReading() noexcept;

  // Gives the sampler the buttons that a reading at `nowUs` showed down.
  // Queues the events that the sampler returns, records a trace span for each
  // press and release, and wakes the loop if there are any. A board with
  // buttons calls it once in each Read().
  void SampleButtons(core::ButtonSet reading, std::uint64_t nowUs) noexcept;

  // The sampler, for a board that acts on whether a button is down or
  // changing. Read it only in Read().
  const core::InputSampler& Sampler() const noexcept { return sampler_; }

  // Whether to act on a finger yet. Only the task that follows the finger
  // asks it.
  TouchGate& Gate() noexcept { return gate_; }

  // Queues one of a finger's events (hw/touch_turns.h, TouchTrail), if there
  // is one, and wakes the loop. A move is left out while fewer than
  // kRoomForMoves places in the queue are free, so that the lift and the
  // touches after it still fit; the next move says where the finger is.
  void QueueFinger(const std::optional<core::InputEvent>& event) noexcept;

 private:
  // Takes one reading at `nowUs`, the time on ESP-IDF's timer. Runs in the
  // timer's task, every kReadPeriodUs. Each board's input defines it.
  virtual void Read(std::uint64_t nowUs) noexcept = 0;

  static void OnTimer(void* self) noexcept;

  esp_timer_handle_t timer_ = nullptr;
  QueueHandle_t queue_ = nullptr;
  StaticQueue_t queueControl_ = {};
  std::array<std::uint8_t, kQueueLength * sizeof(core::InputEvent)> queueStorage_{};
  core::InputSampler sampler_;
  TouchGate gate_;
  // Only the timer's task uses it.
  std::uint64_t lastReadUs_ = 0;
  // Written by the timer's task, and read from the application's.
  std::atomic<std::uint32_t> readings_{0};
  std::atomic<std::uint32_t> unsettled_{0};
  std::atomic<std::uint32_t> longestGapUs_{0};
  bool started_ = false;
};

}  // namespace bn::hw
