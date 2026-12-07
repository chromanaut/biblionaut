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

// A spell whose every value is made from `id`, so that one read half from
// one spell and half from another shows.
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

TEST(BusyWatch, OnlyTheHandlerOrTheTaskHasASpellsEnd) {
  BusyWatch watch;
  BusySpell taken;
  EXPECT_EQ(watch.Now(), State::kNone);
  EXPECT_FALSE(watch.TakeEnd(taken));  // Nothing expected.
  EXPECT_FALSE(watch.StopExpecting());

  // The handler takes it: the task's giving up then finds nothing.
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

  // Announcing another gives up one still expected.
  watch.Expect(SpellOf(7));
  watch.Expect(SpellOf(8));
  ASSERT_TRUE(watch.TakeEnd(taken));
  EXPECT_TRUE(IsSpellOf(taken, 8));
  watch.Reported();
}

TEST(BusyWatch, ASpellIsPendingWhileItsEndIsToComeAndNotOverdue) {
  BusyWatch watch;
  EXPECT_FALSE(watch.Pending(0));
  watch.Expect(BusySpell{.span = {}, .argument = 0, .sinceTrace = 0, .sinceUs = 1'000, .maxUs = 500});
  EXPECT_TRUE(watch.Pending(1'000));
  EXPECT_TRUE(watch.Pending(1'500));
  // Overdue: given up, and not pending again.
  EXPECT_FALSE(watch.Pending(1'501));
  EXPECT_EQ(watch.Now(), State::kNone);
  EXPECT_FALSE(watch.Pending(1'000));

  // Being reported, it is pending whatever the time.
  watch.Expect(BusySpell{.span = {}, .argument = 0, .sinceTrace = 0, .sinceUs = 1'000, .maxUs = 500});
  BusySpell taken;
  ASSERT_TRUE(watch.TakeEnd(taken));
  EXPECT_TRUE(watch.Pending(9'000));
  watch.Reported();
  EXPECT_FALSE(watch.Pending(9'000));
}

// The panel's driver and its BUSY interrupt's handler on two threads, as
// on a chip with two cores. The driver announces spell after spell, and
// goes on in one of the three ways a driver does: it gives up waiting as
// soon as it has announced the spell, racing the handler for its end, and
// goes on without the handler's signal if the handler has it, as
// WaitUntilIdle() does; it waits for the handler's signal, as for the
// semaphore; or it asks the watch until the end has been reported, as
// Busy() does. The handler takes every end it can, signals with the spell
// it took, and lets the end go. Every
// spell's end must be had by exactly one of the two, the handler must read
// each spell whole, and the driver must never take a signal for one spell
// as another's, nor wait in vain for one. Under ThreadSanitizer (the
// threads preset), a read or a write that nothing orders fails the test as
// well.
//
// The handler reads the spell's fields where it uses them, into arrays
// made before it starts: a handler that copied the spell somewhere it
// keeps, with one memcpy, hid from ThreadSanitizer the orderings that its
// planted faults took away (docs/checks.md, Two tasks at once).
TEST(BusyWatch, ATaskAndAHandlerOnTwoThreadsNeverBothHaveASpellsEnd) {
  constexpr std::uint32_t kSpells = 5000;
  // How long the driver waits for a signal before it takes the spell for
  // lost: far more than the handler ever takes.
  constexpr auto kLostAfter = std::chrono::seconds(5);
  BusyWatch watch;
  // The handler's signal, as its semaphore: the spell whose end it
  // reported, or 0 for none since the driver last forgot it.
  std::atomic<std::uint32_t> signal{0};
  std::atomic<bool> finished{false};
  // Which spells each side had, and the handler's spells read wrong: the
  // handler's alone, and the driver's, until the handler is joined.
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
    // As a driver announces a spell: past any handler still reporting the
    // last, its signal forgotten, then the spell.
    watch.Clear();
    signal.store(0, std::memory_order_relaxed);
    watch.Expect(SpellOf(id));
    const auto lostAt = std::chrono::steady_clock::now() + kLostAfter;
    switch (id % 3) {
      case 0:
        // Given up at once, or the handler's already.
        stopped[id] = watch.StopExpecting() ? 1 : 0;
        break;
      case 1: {
        // The handler's signal, which is this spell's.
        std::uint32_t got = 0;
        while (!lost && (got = signal.load(std::memory_order_acquire)) == 0) {
          lost = std::chrono::steady_clock::now() > lostAt;
          std::this_thread::yield();
        }
        wrongSignals += got == id || lost ? 0 : 1;
        break;
      }
      default:
        // The end reported, by the watch alone.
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

  EXPECT_FALSE(lost) << "the driver waited in vain for a spell's end";
  // Each spell's end had by one of the two, and only one.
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
