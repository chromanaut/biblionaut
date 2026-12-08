#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

#include "core/metrics.h"
#include "thread_progress.h"

namespace {

using bn::core::Counter;
using bn::core::Gauge;
using bn::core::MetricRegistry;
using bn::test::Progress;

// A gauge as the metrics line shows it: "name=last[lowest..highest]".
struct ShownGauge {
  std::uint32_t last = 0;
  std::uint32_t lowest = 0;
  std::uint32_t highest = 0;
};

// Reads the number at the start of `text` into `value`, and returns the
// text after it, or nothing if `text` does not start with a number.
std::optional<std::string_view> ReadNumber(std::string_view text, std::uint32_t& value) {
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{}) {
    return std::nullopt;
  }
  text.remove_prefix(static_cast<std::size_t>(end - text.data()));
  return text;
}

// Returns false if `text` does not start with `prefix`, and otherwise
// removes the prefix.
bool Skip(std::string_view& text, std::string_view prefix) {
  if (!text.starts_with(prefix)) {
    return false;
  }
  text.remove_prefix(prefix.size());
  return true;
}

// Returns the gauge that a metrics line of one gauge called "level" shows,
// or nothing if the gauge has no value or the line is not in that form.
std::optional<ShownGauge> ShownLevel(std::string_view line) {
  ShownGauge shown;
  if (!Skip(line, "level=")) {
    return std::nullopt;
  }
  std::optional<std::string_view> rest = ReadNumber(line, shown.last);
  if (!rest || !Skip(*rest, "[")) {
    return std::nullopt;
  }
  rest = ReadNumber(*rest, shown.lowest);
  if (!rest || !Skip(*rest, "..")) {
    return std::nullopt;
  }
  rest = ReadNumber(*rest, shown.highest);
  if (!rest || *rest != "]") {
    return std::nullopt;
  }
  return shown;
}

// Several tasks add to one counter at once while another reads it. The
// total must count every addition, and a reading must never go back. Every
// 1,000 additions, each adder waits until the reader has made a whole pass,
// so the reader reads while the adders add however busy the computer is.
TEST(Counter, CountsEveryAdditionWhileSeveralTasksAddAtOnce) {
  constexpr std::uint32_t kAdders = 4;
  constexpr std::uint32_t kAdds = 50000;
  constexpr std::uint32_t kAddsBetweenWaits = 1000;
  MetricRegistry registry;
  Counter counter("adds", registry);
  std::atomic<std::uint32_t> finished{0};
  Progress readings;

  std::vector<std::thread> adders;
  adders.reserve(kAdders);
  for (std::uint32_t adder = 0; adder < kAdders; ++adder) {
    adders.emplace_back([&counter, &finished, &readings, adder] {
      for (std::uint32_t add = 0; add < kAdds; ++add) {
        counter.Add(add % 2 == 0 ? 1 : adder + 1);
        if ((add + 1) % kAddsBetweenWaits == 0 && add + 1 < kAdds) {
          readings.WaitForAPass();
        }
      }
      finished.fetch_add(1, std::memory_order_release);
    });
  }
  std::uint32_t lastSeen = 0;
  std::size_t wentBack = 0;
  std::array<char, 64> line{};
  while (finished.load(std::memory_order_acquire) < kAdders) {
    const std::uint32_t seen = counter.Value();
    wentBack += seen < lastSeen ? 1 : 0;
    lastSeen = seen;
    (void)registry.FormatLine(line);
    readings.Passed();
  }
  for (std::thread& thread : adders) {
    thread.join();
  }

  // Half of each adder's additions add 1, and the other half its number.
  std::uint32_t expected = 0;
  for (std::uint32_t adder = 0; adder < kAdders; ++adder) {
    expected += (kAdds / 2) * (1 + adder + 1);
  }
  EXPECT_EQ(counter.Value(), expected);
  EXPECT_EQ(wentBack, 0u);
}

// Several tasks set one gauge at once while another formats the metrics
// line, as a task that records a measurement and the loop that sends the
// line out do. Each setter's values alternate between new lowest and new
// highest values, so nearly every Set() moves one of the two. Every line
// that shows the gauge must show its value between its lowest and highest
// values, and those must never move inward. At the end, the lowest and
// highest values must be the lowest and highest set. ThreadSanitizer (the
// threads preset) reports any access that nothing orders; the gauge's are
// all atomic, so the test checks their orderings by the line's values
// alone. Every 1,000 sets, each setter waits until the reader has formatted
// a whole line, so lines are formatted while the setters work however busy
// the computer is.
TEST(Gauge, ShowsItsValueBetweenTheLowestAndHighestWhileSeveralTasksSetIt) {
  constexpr std::uint32_t kSetters = 3;
  constexpr std::uint32_t kSets = 40000;
  constexpr std::uint32_t kSetsBetweenWaits = 1000;
  constexpr std::uint32_t kMiddle = 1U << 30U;
  MetricRegistry registry;
  Gauge gauge("level", registry);
  std::atomic<bool> go{false};
  std::atomic<std::uint32_t> finished{0};
  Progress lines;
  // Each setter's lowest, highest and last values, which only that setter
  // writes.
  std::array<std::uint32_t, kSetters> lowestSet{};
  std::array<std::uint32_t, kSetters> highestSet{};
  std::array<std::uint32_t, kSetters> lastSet{};

  std::vector<std::thread> setters;
  setters.reserve(kSetters);
  for (std::uint32_t setter = 0; setter < kSetters; ++setter) {
    setters.emplace_back([&gauge, &go, &finished, &lines, &lowestSet, &highestSet, &lastSet, setter] {
      while (!go.load(std::memory_order_acquire)) {
        std::this_thread::yield();
      }
      std::uint32_t lowest = UINT32_MAX;
      std::uint32_t highest = 0;
      std::uint32_t value = 0;
      for (std::uint32_t set = 0; set < kSets; ++set) {
        const std::uint32_t step = (set * kSetters) + setter;
        value = set % 2 == 0 ? kMiddle - step : kMiddle + step;
        gauge.Set(value);
        lowest = std::min(lowest, value);
        highest = std::max(highest, value);
        if ((set + 1) % kSetsBetweenWaits == 0 && set + 1 < kSets) {
          lines.WaitForAPass();
        }
      }
      lowestSet[setter] = lowest;
      highestSet[setter] = highest;
      lastSet[setter] = value;
      finished.fetch_add(1, std::memory_order_release);
    });
  }

  std::array<char, 64> line{};
  std::size_t linesFormatted = 0;
  std::size_t shownWithValue = 0;
  std::size_t outside = 0;
  std::size_t movedInward = 0;
  std::size_t lostValue = 0;
  std::size_t unreadable = 0;
  std::optional<ShownGauge> previous;
  go.store(true, std::memory_order_release);
  while (finished.load(std::memory_order_acquire) < kSetters) {
    const std::size_t length = registry.FormatLine(line);
    lines.Passed();
    const std::string_view text(line.data(), length);
    ++linesFormatted;
    const std::optional<ShownGauge> shown = ShownLevel(text);
    if (!shown) {
      lostValue += previous ? 1 : 0;  // A gauge that had a value lost it.
      unreadable += text == "level=-" ? 0 : 1;
      continue;
    }
    ++shownWithValue;
    outside += shown->last < shown->lowest || shown->last > shown->highest ? 1 : 0;
    if (previous) {
      movedInward += shown->lowest > previous->lowest || shown->highest < previous->highest ? 1 : 0;
    }
    previous = shown;
  }
  for (std::thread& thread : setters) {
    thread.join();
  }

  EXPECT_EQ(outside, 0u) << "of " << shownWithValue << " lines that showed a value";
  EXPECT_EQ(movedInward, 0u);
  EXPECT_EQ(lostValue, 0u);
  EXPECT_EQ(unreadable, 0u);
  // The setters' waits ensure that more lines show a value than the one line
  // that may have been formatted after the last Set().
  EXPECT_GT(shownWithValue, 1u) << "of " << linesFormatted << " lines; no line was formatted while the setters ran";
  EXPECT_EQ(gauge.Min(), *std::min_element(lowestSet.begin(), lowestSet.end()));
  EXPECT_EQ(gauge.Max(), *std::max_element(highestSet.begin(), highestSet.end()));
  EXPECT_NE(std::find(lastSet.begin(), lastSet.end(), gauge.Last()), lastSet.end());
}

}  // namespace
