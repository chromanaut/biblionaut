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

// Returns a spell in which every value comes from `id`, so that a test can
// detect a read that mixes two spells.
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
  EXPECT_FALSE(watch.TakeEnd(taken));  // No spell is expected.
  EXPECT_FALSE(watch.StopExpecting());

  // The handler takes the end, so the task's later StopExpecting() returns
  // false.
  watch.Expect(SpellOf(5));
  EXPECT_EQ(watch.Now(), State::kExpecting);
  ASSERT_TRUE(watch.TakeEnd(taken));
  EXPECT_TRUE(IsSpellOf(taken, 5));
  EXPECT_EQ(watch.Now(), State::kEnding);
  EXPECT_FALSE(watch.TakeEnd(taken));
  EXPECT_FALSE(watch.StopExpecting());
  watch.Reported();
  EXPECT_EQ(watch.Now(), State::kNone);

  // The task stops waiting first, so the handler's later TakeEnd() returns
  // false.
  watch.Expect(SpellOf(6));
  EXPECT_TRUE(watch.StopExpecting());
  EXPECT_EQ(watch.Now(), State::kNone);
  EXPECT_FALSE(watch.TakeEnd(taken));

  // A new spell replaces one that the watch still expects.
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
  // Once the spell is overdue, the watch drops it, and it is never pending
  // again.
  EXPECT_FALSE(watch.Pending(1'501));
  EXPECT_EQ(watch.Now(), State::kNone);
  EXPECT_FALSE(watch.Pending(1'000));

  // While the handler reports the spell, it is pending at any time.
  watch.Expect(BusySpell{.span = {}, .argument = 0, .sinceTrace = 0, .sinceUs = 1'000, .maxUs = 500});
  BusySpell taken;
  ASSERT_TRUE(watch.TakeEnd(taken));
  EXPECT_TRUE(watch.Pending(9'000));
  watch.Reported();
  EXPECT_FALSE(watch.Pending(9'000));
}

// A BUSY line and the time, for a task that waits for a spell to begin. The
// time advances only while the task waits.
struct Line {
  std::uint32_t nowUs = 0;
  std::uint32_t risesAtUs = 0;

  bool AwaitBegin(BusyWatch& watch, std::uint32_t mostUs) {
    return watch.AwaitBegin(mostUs, [this] { return nowUs >= risesAtUs; }, [this](std::uint32_t us) { nowUs += us; });
  }
};

TEST(BusyWatch, WaitsForASpellToBeginNoLongerThanTheSpellTakesTo) {
  BusyWatch watch;
  // BUSY rises before the first check, soon after it, and just before the last.
  for (const std::uint32_t rises : {0U, 12U, 1'000U}) {
    watch.Expect(SpellOf(1));
    Line line{.nowUs = 0, .risesAtUs = rises};
    EXPECT_TRUE(line.AwaitBegin(watch, 1'000)) << rises;
    EXPECT_LT(line.nowUs, rises + 10) << rises;
    // The spell has not ended yet.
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
  // The spell ended before the task's first check, and the handler has reported
  // the end, or is reporting it.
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
  // The spell begins and ends between two checks.
  watch.Expect(SpellOf(2));
  EXPECT_TRUE(watch.AwaitBegin(
      1'000, [] { return false; },
      [&watch, &taken](std::uint32_t us) {
        static_cast<void>(us);
        EXPECT_TRUE(watch.TakeEnd(taken));
        watch.Reported();
      }));
}

// Runs the panel's driver and the handler of its BUSY interrupt on two threads,
// as on a chip with two cores. The driver announces many spells. After each
// one, it continues in one of four ways:
//
// - It stops waiting immediately, and so races the handler for the spell's end.
//   If the handler has the end, the driver continues without the handler's
//   signal, as in WaitUntilIdle().
// - It waits for the handler's signal, as a driver waits for the semaphore.
// - It polls the watch until the handler has reported the end, as in Busy().
// - It waits for the spell to begin, but BUSY never shows the spell, so only
//   the handler can show that the spell began.
//
// The handler takes every end that it can, signals with the spell's number, and
// releases the end. Exactly one side must take each end, the handler must read
// each spell whole, and the driver must receive the signal of the right spell.
// With ThreadSanitizer (the threads preset), a data race also fails the test.
//
// The handler reads the spell's fields where it uses them, into arrays that
// exist before it starts. A single memcpy of the spell into the handler's own
// storage hides missing memory orderings from ThreadSanitizer (docs/checks.md,
// Two tasks at once).
TEST(BusyWatch, NeverLetsATaskAndAHandlerOnTwoThreadsBothTakeASpellsEnd) {
  constexpr std::uint32_t kSpells = 5000;
  // How long the driver waits for a signal before it treats the spell as lost.
  // The handler needs far less.
  constexpr auto kLostAfter = std::chrono::seconds(5);
  BusyWatch watch;
  // Replaces the handler's semaphore: the number of the spell whose end the
  // handler reported, or 0 if it has reported none since the driver cleared the
  // signal.
  std::atomic<std::uint32_t> signal{0};
  std::atomic<bool> finished{false};
  // The spells whose ends each side took, and how many spells the handler read
  // incorrectly. Until the driver joins the handler's thread, only the handler
  // uses `handled` and `torn`, and only the driver uses `stopped`.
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
    // Announce a spell as a driver does: wait until the handler has reported
    // the last spell, clear that spell's signal, and announce the new one.
    watch.Clear();
    signal.store(0, std::memory_order_relaxed);
    watch.Expect(SpellOf(id));
    const auto lostAt = std::chrono::steady_clock::now() + kLostAfter;
    switch (id % 4) {
      case 0:
        // Stop waiting immediately, unless the handler already has the end.
        stopped[id] = watch.StopExpecting() ? 1 : 0;
        break;
      case 1: {
        // Wait for the handler's signal, which must be for this spell.
        std::uint32_t got = 0;
        while (!lost && (got = signal.load(std::memory_order_acquire)) == 0) {
          lost = std::chrono::steady_clock::now() > lostAt;
          std::this_thread::yield();
        }
        wrongSignals += got == id || lost ? 0 : 1;
        break;
      }
      case 2:
        // Stop waiting after a few checks, unless the handler has the end by
        // then.
        stopped[id] = watch.AwaitBegin(20, [] { return false; }, [](std::uint32_t) {}) ? 0 : 1;
        break;
      default:
        // Poll the watch until the handler has reported the end.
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
  // Exactly one side took each spell's end.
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
  // Without ends on both sides, the two threads did not race.
  EXPECT_GT(byDriver, 0u);
  EXPECT_GE(byHandler, std::size_t{kSpells / 2});
}

}  // namespace
