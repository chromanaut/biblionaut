#pragma once

#include <atomic>
#include <cstdint>

#include "core/trace.h"

// The end of a spell of a panel controller's BUSY line, such as a refresh, a
// switch-off or a reset. The interrupt handler that BUSY's edge calls
// watches for the end on behalf of the task that drives the panel.
//
// Just before the command that begins a spell, the task announces the spell
// (Expect()), with what the handler should record of it: a trace span from
// then until the spell ends. When BUSY shows that the spell is over, the
// handler takes its end (TakeEnd()). But the task may give up waiting for
// the end (StopExpecting()), because the spell has gone on too long or its
// command was not sent, at the same moment that the handler takes it. Only
// one of the two can take the end, and whichever takes it acts on it. Either
// the handler records the span, signals the task, and then releases the end
// (Reported()), or the task continues without it.
//
// The task may write the spell's values while nothing is expected and
// nothing is being reported, and the handler may read them once it has
// taken the end. Expect() releases the values and TakeEnd() acquires them.
// Clear(), which Expect() calls first, waits for a handler that is still
// reporting the last spell before the task writes anything for the next.
//
// It serves one task and one interrupt handler, which on a chip with two
// cores can run at the same moment, one on each core. The panels of the X4,
// the Metalio E-Ink 4, the X3 and the Eegoread A4 use it, through the link that
// their drivers share (parts/spi_panel_link.h). Its tests race the two on two
// threads, under a build with ThreadSanitizer (docs/checks.md).

namespace bn::hw {

// A spell of BUSY, as the task announced it.
struct BusySpell {
  core::SpanId span{};           // The handler records it from sinceTrace to the end.
  std::uint32_t argument = 0;    // The span's argument.
  std::uint32_t sinceTrace = 0;  // BN_TRACE_NOW() when it was announced.
  std::int64_t sinceUs = 0;      // The task's clock when it was announced.
  std::int64_t maxUs = 0;        // How long the task waits for its end.
};

class BusyWatch {
 public:
  enum class State : std::uint8_t {
    kNone,       // Nothing is expected.
    kExpecting,  // The task has announced a spell, and its end has not come yet.
    kEnding,     // The handler has taken the end and is reporting it.
  };

  // For the task: stops waiting for any spell still expected, and waits for
  // a handler that is still reporting one to finish. That wait takes
  // microseconds, and on one core it never happens, because the handler runs
  // to its end first. Afterwards nothing is expected or reported until the
  // next Expect(), and anything the handler signalled happened before this
  // returned.
  void Clear() noexcept {
    (void)StopExpecting();
    while (state_.load(std::memory_order_acquire) == State::kEnding) {
    }
  }

  // For the task: announces `spell`, whose end is still to come. Calls
  // Clear() first.
  void Expect(const BusySpell& spell) noexcept {
    Clear();
    spell_ = spell;
    // Store this last: the handler reads the spell only after it sees this.
    state_.store(State::kExpecting, std::memory_order_release);
  }

  // For the task, once it has sent the command that begins the announced
  // spell: waits for the spell to begin, and returns whether it did. A
  // controller that does not act on the command never begins a spell, so no end
  // ever comes. `busy` returns whether BUSY shows the controller at work, and
  // `delayUs` waits for the number of microseconds it is given. The spell has
  // begun once BUSY shows it, or once the handler has taken its end: a spell
  // can be over before a task that was kept from running looks. The look ends
  // as soon as the spell has begun. After `mostUs` it gives the spell up, and
  // nothing is expected any more. BUSY must have shown the controller idle
  // before the command.
  template <typename Busy, typename DelayUs>
  bool AwaitBegin(std::uint32_t mostUs, Busy busy, DelayUs delayUs) noexcept {
    constexpr std::uint32_t kLookEveryUs = 5;
    std::uint32_t waited = 0;
    while (!busy() && Now() == State::kExpecting) {
      if (waited >= mostUs) {
        // The handler may take the end even now. The spell then did begin.
        return !StopExpecting();
      }
      delayUs(kLookEveryUs);
      waited += kLookEveryUs;
    }
    return true;
  }

  // For the task: stops waiting for the spell's end, unless the handler has
  // taken it. Returns true if the end was still to come and the task has now
  // given it up.
  bool StopExpecting() noexcept {
    State expected = State::kExpecting;
    return state_.compare_exchange_strong(expected, State::kNone, std::memory_order_acq_rel, std::memory_order_acquire);
  }

  // For the task: whether the spell's end is still to come at `nowUs`, on
  // the clock used to announce the spell. The end is still to come if the
  // handler is reporting it, or if it is expected and not yet overdue. This
  // gives up an overdue spell: the handler is not going to report it.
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

  // For either side: the watch's current state.
  State Now() const noexcept { return state_.load(std::memory_order_acquire); }

  // For the handler: if a spell is expected, takes its end and copies the
  // spell into `spell`. The handler then owns the end, to report it, until
  // Reported(). Returns false, and takes nothing, if no spell is expected.
  bool TakeEnd(BusySpell& spell) noexcept {
    State expected = State::kExpecting;
    const bool taken =
        state_.compare_exchange_strong(expected, State::kEnding, std::memory_order_acquire, std::memory_order_relaxed);
    if (taken) {
      spell = spell_;
    }
    return taken;
  }

  // For the handler: marks the end it took as reported. The task can then
  // see everything the handler wrote before this call, including its signal.
  void Reported() noexcept { state_.store(State::kNone, std::memory_order_release); }

 private:
  BusySpell spell_;
  std::atomic<State> state_{State::kNone};
};

}  // namespace bn::hw
