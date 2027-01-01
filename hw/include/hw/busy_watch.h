#pragma once

#include <atomic>
#include <cstdint>

#include "core/trace.h"

// Watches for the end of a spell: a period in which a panel controller reports
// on its BUSY line that it is working. A refresh, a switch-off, and a reset
// each cause a spell. A task drives the panel, and the interrupt handler of
// BUSY reports the end of each spell to the task. The drivers of controller
// chips use this class through hw/parts/spi_panel_link.h.
//
// Before the command that begins a spell, the task announces the spell with
// Expect() and states the trace span to record. When BUSY shows the end, the
// handler calls TakeEnd(), records the span, signals the task, and calls
// Reported(). The task may stop waiting at the same moment (StopExpecting()).
// Only one of the two can take the end.
//
// The task and the handler can run at the same time, one on each core. Expect()
// releases the spell's values, and TakeEnd() acquires them. Expect() first
// calls Clear(), which waits until the handler has reported the previous spell.
// So the task never overwrites values that the handler is reading. thread_tests
// runs both sides at once (docs/checks.md).

namespace bn::hw {

// A spell, as the task announces it.
struct BusySpell {
  core::SpanId span{};           // The span that the handler records, from sinceTrace to the end.
  std::uint32_t argument = 0;    // The span's argument.
  std::uint32_t sinceTrace = 0;  // BN_TRACE_NOW() at the announcement.
  std::int64_t sinceUs = 0;      // The task's clock at the announcement.
  std::int64_t maxUs = 0;        // How long the task waits for the end.
};

class BusyWatch {
 public:
  enum class State : std::uint8_t {
    kNone,       // The task expects no end.
    kExpecting,  // The task expects the end of a spell.
    kEnding,     // The handler is reporting the end.
  };

  // For the task: stops expecting an end, and waits the few microseconds until
  // the handler has reported any end that it took. Afterward, the handler has
  // given any signal for that end, and takes no other end until the next
  // Expect().
  void Clear() noexcept {
    (void)StopExpecting();
    while (state_.load(std::memory_order_acquire) == State::kEnding) {
    }
  }

  // For the task: calls Clear() and announces `spell`. Call it before the
  // command that begins the spell.
  void Expect(const BusySpell& spell) noexcept {
    Clear();
    spell_ = spell;
    // The handler reads spell_ only after it sees this state, so store it last.
    state_.store(State::kExpecting, std::memory_order_release);
  }

  // For the task, after the command: waits up to `mostUs` for the spell to
  // begin, and returns whether it did. Without this, the task would wait for
  // the end of a command that the controller ignored.
  //
  // `busy` returns whether BUSY shows that the controller is working, and
  // `delayUs` waits for a number of microseconds. BUSY must show an idle
  // controller before the command. A short spell can end before this task runs,
  // so a spell that the handler has already ended counts as begun. If the spell
  // does not begin, the task stops expecting its end.
  template <typename Busy, typename DelayUs>
  bool AwaitBegin(std::uint32_t mostUs, Busy busy, DelayUs delayUs) noexcept {
    constexpr std::uint32_t kLookEveryUs = 5;
    std::uint32_t waited = 0;
    while (!busy() && Now() == State::kExpecting) {
      if (waited >= mostUs) {
        // If the handler takes the end at this moment, the spell did begin.
        return !StopExpecting();
      }
      delayUs(kLookEveryUs);
      waited += kLookEveryUs;
    }
    return true;
  }

  // For the task: stops expecting the end. Returns false if there was none to
  // expect, or if the handler has taken it.
  bool StopExpecting() noexcept {
    State expected = State::kExpecting;
    return state_.compare_exchange_strong(expected, State::kNone, std::memory_order_acq_rel, std::memory_order_acquire);
  }

  // For the task: returns whether to keep waiting for the end at `nowUs`, on
  // the same clock as BusySpell::sinceUs. Stops expecting the end once the
  // spell has lasted longer than its maxUs.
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

  State Now() const noexcept { return state_.load(std::memory_order_acquire); }

  // For the handler: takes the end of the expected spell, and copies the spell
  // into `spell`. Returns false if the task expects no end. After true, the
  // handler must call Reported().
  bool TakeEnd(BusySpell& spell) noexcept {
    State expected = State::kExpecting;
    const bool taken =
        state_.compare_exchange_strong(expected, State::kEnding, std::memory_order_acquire, std::memory_order_relaxed);
    if (taken) {
      spell = spell_;
    }
    return taken;
  }

  // For the handler: ends the report, and publishes everything that the handler
  // wrote before this call.
  void Reported() noexcept { state_.store(State::kNone, std::memory_order_release); }

 private:
  BusySpell spell_;
  std::atomic<State> state_{State::kNone};
};

}  // namespace bn::hw
