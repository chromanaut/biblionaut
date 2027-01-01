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

// The base class of every board's input. An ESP-IDF timer reads the board's
// keys and its touch panel, and a queue carries the events to the application's
// loop (docs/panel-and-buttons.md). The Eegoread's touch panel is different: a
// task that an interrupt wakes reads it, and adds its events to the same queue.
//
// A board's Start() sets up the hardware and then calls StartReading(). Its
// Read() reads them once, and passes the buttons to SampleButtons() and a
// finger's events to QueueFinger(). The board ignores the touch panel until
// Gate() opens, which happens when the application calls TakeTouches()
// (hw/touch_gate.h).
//
// ESP-IDF's timer task calls Read() and SampleButtons(). Either the timer's
// task or a board's touch task calls QueueFinger(), once StartReading() has
// succeeded. The application's task calls Start(), Next(), TakeTouches(),
// Stats(), and StopReading().

namespace bn::hw {

class PolledInput : public core::Input {
 public:
  // The interval between two readings. The sampler accepts a press when two
  // readings agree, one interval after the first. The press has the time of the
  // first.
  static constexpr std::uint64_t kReadPeriodUs = 5'000;

  // The number of events that the queue can hold. A press and its release are
  // two events.
  static constexpr UBaseType_t kQueueLength = 16;
  // QueueFinger() drops a finger's moves while fewer places than this are free.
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

  // Returns whether StartReading() has started the timer.
  bool Started() const noexcept { return started_; }

  // Creates the queue and starts the timer, which ESP-IDF lists as `name` (a
  // string literal). Returns false if either fails. A later call tries again.
  [[nodiscard]] bool StartReading(const char* name) noexcept;

  // Stops the timer, and waits for a reading in progress to finish, so the
  // timer reads nothing after this returns. Does nothing if the timer never
  // started. Start() starts the timer again. Call it from the application's
  // task.
  void StopReading() noexcept;

  // Passes the buttons that were down in a reading at `nowUs` to the sampler.
  // Queues the sampler's events, records a trace span for each press and
  // release, and wakes the loop if there are any events. A board with buttons
  // calls it once in each Read().
  void SampleButtons(core::ButtonSet reading, std::uint64_t nowUs) noexcept;

  // Returns the sampler, for a board that must know whether a button is down or
  // changing. Call it only in Read().
  const core::InputSampler& Sampler() const noexcept { return sampler_; }

  // Returns the gate that decides whether the board handles touches yet. Only
  // the task that reads the touch panel may call the gate's Takes().
  TouchGate& Gate() noexcept { return gate_; }

  // Queues a finger's event, if there is one (TouchTrail, hw/touch_turns.h),
  // and wakes the loop. Drops a move while fewer than kRoomForMoves places in
  // the queue are free, so that the lift and later touches still fit. The next
  // move has the finger's position.
  void QueueFinger(const std::optional<core::InputEvent>& event) noexcept;

 private:
  // Reads the board's keys, and its touch panel if the timer reads that too.
  // `nowUs` is the time on ESP-IDF's timer. The timer's task calls this
  // function every kReadPeriodUs. Each board's input defines it.
  virtual void Read(std::uint64_t nowUs) noexcept = 0;

  static void OnTimer(void* self) noexcept;

  esp_timer_handle_t timer_ = nullptr;
  QueueHandle_t queue_ = nullptr;
  StaticQueue_t queueControl_ = {};
  std::array<std::uint8_t, kQueueLength * sizeof(core::InputEvent)> queueStorage_{};
  core::InputSampler sampler_;
  TouchGate gate_;
  // The timer's task uses it while the timer runs.
  std::uint64_t lastReadUs_ = 0;
  // The timer's task writes these, and the application's task reads them.
  std::atomic<std::uint32_t> readings_{0};
  std::atomic<std::uint32_t> unsettled_{0};
  std::atomic<std::uint32_t> longestGapUs_{0};
  bool started_ = false;
};

}  // namespace bn::hw
