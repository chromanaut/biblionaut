#pragma once

#include <atomic>
#include <cstdint>

#include "core/trace.h"

// The end of a spell of a panel controller's BUSY line, watched for the
// task that drives the panel by the interrupt handler that BUSY's edge
// calls: a refresh, a switch-off, a reset.
//
// Just before the command that begins a spell, the task announces it
// (Expect()), with what the handler is to record of it: a trace span from
// then until the spell ends. When BUSY says the spell is over, the handler
// takes its end (TakeEnd()); but the task may give up waiting for it
// (StopExpecting()), when the spell has gone on too long or its command was
// not sent, at the very moment the handler takes it. Only one of the two
// can have it, and whichever has it acts on it: the handler records the
// span and signals the task, then lets the end go (Reported()); or the task
// goes on without it.
//
// The spell's values are the task's to write while nothing is expected and
// nothing is being reported, and the handler's to read once it has taken
// the end: Expect() releases them and TakeEnd() acquires them, and Clear(),
// which Expect() begins with, waits for a handler still reporting the last
// spell before anything is written for the next.
//
// One task and one interrupt handler, which on a chip with two cores run at
// the same moment on both: the X4's and the X3's panels (x4/display.cpp,
// x3/display.cpp). Its tests race the two on two threads, which a build with
// ThreadSanitizer watches (docs/checks.md).

namespace bn::hw {

// A spell of BUSY as it was announced.
struct BusySpell {
  core::SpanId span{};           // Recorded by the handler from sinceTrace to the end.
  std::uint32_t argument = 0;    // The span's argument.
  std::uint32_t sinceTrace = 0;  // BN_TRACE_NOW() as it was announced.
  std::int64_t sinceUs = 0;      // The task's clock as it was announced.
  std::int64_t maxUs = 0;        // How long the task waits for its end.
};

class BusyWatch {
 public:
  enum class State : std::uint8_t {
    kNone,       // Nothing is expected.
    kExpecting,  // The task has announced a spell; its end is to come.
    kEnding,     // The handler has taken the end and is reporting it.
  };

  // The task: gives up waiting for any spell still expected, and waits for
  // a handler still reporting one to be done, which takes it microseconds
  // and, on one core, never happens: the handler runs to its end first.
  // Then nothing is expected or reported until the next Expect(), and
  // whatever the handler signalled before it is over.
  void Clear() noexcept {
    (void)StopExpecting();
    while (state_.load(std::memory_order_acquire) == State::kEnding) {
    }
  }

  // The task: announces `spell`, its end to come. Clears first.
  void Expect(const BusySpell& spell) noexcept {
    Clear();
    spell_ = spell;
    // Last: the handler reads the spell once it has seen this.
    state_.store(State::kExpecting, std::memory_order_release);
  }

  // The task: stops waiting for the spell's end, unless the handler has
  // taken it. True if it was still to come, and is now given up.
  bool StopExpecting() noexcept {
    State expected = State::kExpecting;
    return state_.compare_exchange_strong(expected, State::kNone, std::memory_order_acq_rel, std::memory_order_acquire);
  }

  // The task: whether the spell's end is still to come at `nowUs`, on the
  // clock the spell was announced by: being reported, or expected and not
  // yet overdue. One overdue is given up: it is not going to be reported.
  bool Pending(std::int64_t nowUs) noexcept {
    const State state = Now();
    if (state == State::kEnding) {
      return true;
    }
    if (state == State::kExpecting) {
      if (nowUs - spell_.sinceUs <= spell_.maxUs) {
        return true;
      }
      (void)StopExpecting();
    }
    return false;
  }

  // Either side: where the watch is.
  State Now() const noexcept { return state_.load(std::memory_order_acquire); }

  // The handler: takes the spell's end, if one is expected, into `spell`;
  // it is then the handler's to report until Reported(). False, taking
  // nothing, if none is expected.
  bool TakeEnd(BusySpell& spell) noexcept {
    State expected = State::kExpecting;
    const bool taken =
        state_.compare_exchange_strong(expected, State::kEnding, std::memory_order_acquire, std::memory_order_relaxed);
    if (taken) {
      spell = spell_;
    }
    return taken;
  }

  // The handler: the end it took has been reported; what it wrote before
  // this, its signal among it, is the task's to see.
  void Reported() noexcept { state_.store(State::kNone, std::memory_order_release); }

 private:
  BusySpell spell_;
  std::atomic<State> state_{State::kNone};
};

}  // namespace bn::hw
