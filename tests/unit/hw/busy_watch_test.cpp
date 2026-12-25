#include "hw/busy_watch.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <thread>
#include <vector>

#include "core/trace.h"

namespace {

using bn::hw::BusySpell;
using bn::hw::BusyWatch;
using State = bn::hw::BusyWatch::State;

// A spell whose every value is derived from `id`, so that a spell read half
// from one spell and half from another shows.
BusySpell SpellOf(std::uint32_t id, std::int64_t maxUs = 1'000'000) {
  return BusySpell{.span = static_cast<bn::core::SpanId>(id % 200),
                   .argument = id,
                   .sinceTrace = id * 3,
                   .sinceUs = std::int64_t{id} * 7,
                   .maxUs = maxUs};
}

bool IsSpellOf(const BusySpell& spell, std::uint32_t id) {
  const BusySpell expected = SpellOf(id, spell.maxUs);
  return spell.span == expected.span && spell.argument == id && spell.sinceTrace == expected.sinceTrace &&
         spell.sinceUs == expected.sinceUs;
}

TEST(BusyWatch, LetsOnlyTheHandlerOrTheTaskTakeASpellsEnd) {
  BusyWatch watch;
  BusySpell taken;
  EXPECT_EQ(watch.Now(), State::kNone);
  EXPECT_FALSE(watch.TakeEnd(taken));  // Nothing expected.
  EXPECT_FALSE(watch.StopExpecting());

  // The handler takes the end: when the task then gives up, StopExpecting()
  // finds nothing.
  watch.Expect(SpellOf(5));
  EXPECT_EQ(watch.Now(), State::kExpecting);
  ASSERT_TRUE(watch.TakeEnd(taken));
  EXPECT_TRUE(IsSpellOf(taken, 5));
  EXPECT_EQ(watch.Now(), State::kEnding);
  EXPECT_FALSE(watch.TakeEnd(taken));
  EXPECT_FALSE(watch.StopExpecting());
  watch.Reported();
  EXPECT_EQ(watch.Now(), State::kNone);

  // The task gives up first: the handler then finds nothing.
  watch.Expect(SpellOf(6));
  EXPECT_TRUE(watch.StopExpecting());
  EXPECT_EQ(watch.Now(), State::kNone);
  EXPECT_FALSE(watch.TakeEnd(taken));

  // Announcing another spell abandons one that is still expected.
  watch.Expect(SpellOf(7));
  watch.Expect(SpellOf(8));
  ASSERT_TRUE(watch.TakeEnd(taken));
  EXPECT_TRUE(IsSpellOf(taken, 8));
  watch.Reported();
}

TEST(BusyWatch, ReportsASpellPendingUntilItsEndIsReportedOrItIsOverdue) {
  BusyWatch watch;
  EXPECT_FALSE(watch.Pending(0));
  watch.Expect(BusySpell{.span = {}, .argument = 0, .sinceTrace = 0, .sinceUs = 1'000, .maxUs = 500});
  EXPECT_TRUE(watch.Pending(1'000));
  EXPECT_TRUE(watch.Pending(1'500));
  // Once overdue, the spell is given up and is not pending again.
  EXPECT_FALSE(watch.Pending(1'501));
  EXPECT_EQ(watch.Now(), State::kNone);
  EXPECT_FALSE(watch.Pending(1'000));

  // While the handler is reporting it, the spell is pending whatever the time.
  watch.Expect(BusySpell{.span = {}, .argument = 0, .sinceTrace = 0, .sinceUs = 1'000, .maxUs = 500});
  BusySpell taken;
  ASSERT_TRUE(watch.TakeEnd(taken));
  EXPECT_TRUE(watch.Pending(9'000));
  watch.Reported();
  EXPECT_FALSE(watch.Pending(9'000));
}

// A BUSY line and the time, for a task that looks for a spell's beginning. Time
// passes only while the task waits.
struct Line {
  std::uint32_t nowUs = 0;
  std::uint32_t risesAtUs = 0;

  bool AwaitBegin(BusyWatch& watch, std::uint32_t mostUs) {
    return watch.AwaitBegin(mostUs, [this] { return nowUs >= risesAtUs; }, [this](std::uint32_t us) { nowUs += us; });
  }
};

TEST(BusyWatch, WaitsForASpellToBeginNoLongerThanTheSpellTakesTo) {
  BusyWatch watch;
  // BUSY shows the controller at work at the first look, soon after, and at
  // the last look of all.
  for (const std::uint32_t rises : {0U, 12U, 1'000U}) {
    watch.Expect(SpellOf(1));
    Line line{.nowUs = 0, .risesAtUs = rises};
    EXPECT_TRUE(line.AwaitBegin(watch, 1'000)) << rises;
    EXPECT_LT(line.nowUs, rises + 10) << rises;
    // The spell's end is still to come.
    EXPECT_EQ(watch.Now(), State::kExpecting) << rises;
  }
}

TEST(BusyWatch, GivesUpASpellThatNeverBegins) {
  BusyWatch watch;
  watch.Expect(SpellOf(1));
  Line line{.nowUs = 0, .risesAtUs = 5'000};
  EXPECT_FALSE(line.AwaitBegin(watch, 1'000));
  EXPECT_EQ(line.nowUs, 1'000U);
  EXPECT_EQ(watch.Now(), State::kNone);
  BusySpell taken;
  EXPECT_FALSE(watch.TakeEnd(taken));
}

TEST(BusyWatch, CountsASpellWhoseEndTheHandlerTookAsBegun) {
  BusyWatch watch;
  BusySpell taken;
  // The whole spell passed before the task looked, and the handler has
  // reported its end, or is reporting it.
  for (const bool reported : {true, false}) {
    watch.Expect(SpellOf(1));
    ASSERT_TRUE(watch.TakeEnd(taken));
    if (reported) {
      watch.Reported();
    }
    Line line{.nowUs = 0, .risesAtUs = 5'000};
    EXPECT_TRUE(line.AwaitBegin(watch, 1'000));
    EXPECT_EQ(line.nowUs, 0U);
    if (!reported) {
      watch.Reported();
    }
  }
  // The spell passes between two looks.
  watch.Expect(SpellOf(2));
  EXPECT_TRUE(watch.AwaitBegin(
      1'000, [] { return false; },
      [&watch, &taken](std::uint32_t us) {
        static_cast<void>(us);
        EXPECT_TRUE(watch.TakeEnd(taken));
        watch.Reported();
      }));
}

// The panel's driver and its BUSY interrupt's handler on two threads, as on a
// chip with two cores. The driver announces spell after spell, and then
// continues in one of the four ways a driver does. It gives up waiting as soon
// as it has announced the spell, racing the handler for its end, and continues
// without the handler's signal if the handler has the end, as WaitUntilIdle()
// does. Or it waits for the handler's signal, as for the semaphore. Or it polls
// the watch until the end has been reported, as Busy() does. Or it looks for
// the spell to begin and never sees BUSY show it, so that only the handler can
// tell it that the spell began. The handler takes
// every end it can, signals with the spell it took, and releases the end.
// Exactly one of the two must take each spell's end, the handler must read each
// spell whole, and the driver must never mistake a signal for one spell for
// another's, nor wait in vain for one. Under ThreadSanitizer (the threads
// preset), a read or a write that nothing orders fails the test as well.
//
// The handler reads the spell's fields where it uses them, into arrays that
// exist before it starts. When a handler copied the spell with one memcpy to
// its own storage, the copy hid from ThreadSanitizer the orderings that the
// planted faults removed (docs/checks.md, Two tasks at once).
TEST(BusyWatch, NeverLetsATaskAndAHandlerOnTwoThreadsBothTakeASpellsEnd) {
  constexpr std::uint32_t kSpells = 5000;
  // How long the driver waits for a signal before it treats the spell as
  // lost: far more than the handler ever takes.
  constexpr auto kLostAfter = std::chrono::seconds(5);
  BusyWatch watch;
  // The handler's signal, standing in for its semaphore: the spell whose end it
  // reported, or 0 if it has reported none since the driver last cleared the
  // signal.
  std::atomic<std::uint32_t> signal{0};
  std::atomic<bool> finished{false};
  // Which spells' ends each side took, and how many spells the handler read
  // wrong. Until the handler is joined, only the handler uses `handled` and
  // `torn`, and only the driver uses `stopped`.
  std::vector<std::uint8_t> handled(kSpells + 1, 0);
  std::vector<std::uint8_t> stopped(kSpells + 1, 0);
  std::uint32_t torn = 0;

  std::thread handler([&watch, &signal, &finished, &handled, &torn] {
    BusySpell spell;
    while (!finished.load(std::memory_order_acquire)) {
      if (!watch.TakeEnd(spell)) {
        std::this_thread::yield();
        continue;
      }
      const std::uint32_t id = spell.argument;
      const bool whole = spell.sinceTrace == id * 3 && spell.sinceUs == std::int64_t{id} * 7;
      torn += whole ? 0 : 1;
      if (id < handled.size()) {
        handled[id] = 1;
      }
      signal.store(id, std::memory_order_release);
      watch.Reported();
    }
  });

  std::uint32_t wrongSignals = 0;
  bool lost = false;
  for (std::uint32_t id = 1; id <= kSpells && !lost; ++id) {
    // As a driver announces a spell: it waits past any handler still reporting
    // the last spell, clears that spell's signal, and then announces the spell.
    watch.Clear();
    signal.store(0, std::memory_order_relaxed);
    watch.Expect(SpellOf(id));
    const auto lostAt = std::chrono::steady_clock::now() + kLostAfter;
    switch (id % 4) {
      case 0:
        // Given up at once, unless the handler already has the end.
        stopped[id] = watch.StopExpecting() ? 1 : 0;
        break;
      case 1: {
        // Waits for the handler's signal, which must be this spell's.
        std::uint32_t got = 0;
        while (!lost && (got = signal.load(std::memory_order_acquire)) == 0) {
          lost = std::chrono::steady_clock::now() > lostAt;
          std::this_thread::yield();
        }
        wrongSignals += got == id || lost ? 0 : 1;
        break;
      }
      case 2:
        // Given up after a few looks, unless the handler has the end by then.
        stopped[id] = watch.AwaitBegin(20, [] { return false; }, [](std::uint32_t) {}) ? 0 : 1;
        break;
      default:
        // Waits until the watch alone shows the end reported.
        while (!lost && watch.Now() != State::kNone) {
          lost = std::chrono::steady_clock::now() > lostAt;
          std::this_thread::yield();
        }
        break;
    }
  }
  if (!lost) {
    watch.Clear();
  }
  finished.store(true, std::memory_order_release);
  handler.join();

  EXPECT_FALSE(lost) << "the driver timed out waiting for a spell's end";
  // Exactly one of the two took each spell's end.
  std::size_t notOnce = 0;
  std::size_t byHandler = 0;
  std::size_t byDriver = 0;
  for (std::uint32_t id = 1; id <= kSpells; ++id) {
    notOnce += handled[id] + stopped[id] == 1 ? 0 : 1;
    byHandler += handled[id];
    byDriver += stopped[id];
  }
  EXPECT_EQ(notOnce, 0u);
  EXPECT_EQ(torn, 0u);
  EXPECT_EQ(wrongSignals, 0u);
  // Both kinds of ending happened, or the race was not run.
  EXPECT_GT(byDriver, 0u);
  EXPECT_GE(byHandler, std::size_t{kSpells / 2});
}

}  // namespace
