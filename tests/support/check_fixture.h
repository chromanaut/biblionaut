#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "clock_fakes.h"
#include "core/storage.h"
#include "core/trace.h"
#include "core/trace_stream.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

// What the tests of the device checks that log to the stream share.

namespace bn::test {

// A check with a card that is present and started, as it is in the application
// by the time a check begins, and with a clock that moves each time the check
// reads it. The trace keeps `TraceRecords` records.
template <typename Check, std::size_t TraceRecords = 64>
struct CheckFixture {
  // More turns than any test's check takes, so that a check that never ends
  // fails its test instead of hanging it.
  static constexpr int kMostTurns = 2'000'000;

  // What RunMeasured() found.
  struct Turns {
    int count = 0;
    int withoutAPause = 0;  // Turns after which the check had more to do at once.
    std::uint64_t longestUs = 0;
    // The most bytes the check logged in turns that followed one another
    // without a pause.
    std::size_t mostBytesBeforeAPause = 0;
  };

  CheckFixture() { EXPECT_EQ(storage.Start(), core::StorageStatus::kOk); }

  // Runs turns until the check is no longer running. Returns how many it ran.
  // NOLINTNEXTLINE(readability-make-member-function-const): it changes the check, which is only pointed to.
  int RunToTheEnd() {
    int turns = 0;
    while (check->CurrentState() == Check::State::kRunning && turns < kMostTurns) {
      check->Tick();
      ++turns;
    }
    return turns;
  }

  // The same, and measures each turn. The serial line gets time to send what
  // the check logs only while the loop pauses.
  Turns RunMeasured() {
    Turns turns;
    std::size_t bytesSinceAPause = 0;
    while (check->CurrentState() == Check::State::kRunning && turns.count < kMostTurns) {
      const std::uint64_t before = clock.now;
      const std::size_t sent = sink.received.size();
      check->Tick();
      turns.longestUs = std::max(turns.longestUs, clock.now - before);
      bytesSinceAPause += sink.received.size() - sent;
      turns.mostBytesBeforeAPause = std::max(turns.mostBytesBeforeAPause, bytesSinceAPause);
      if (check->WorkWaiting()) {
        ++turns.withoutAPause;
      } else {
        bytesSinceAPause = 0;
      }
      ++turns.count;
    }
    return turns;
  }

  // Every line of text sent so far.
  std::vector<std::string> Lines() const { return TextLines(sink.received); }
  // The first line that has `part` in it, or "".
  std::string LineWith(const std::string& part) const {
    for (const std::string& line : Lines()) {
      if (line.find(part) != std::string::npos) {
        return line;
      }
    }
    return {};
  }
  std::string AllLines() const {
    std::string all;
    for (const std::string& line : Lines()) {
      all += line + "\n";
    }
    return all;
  }

  // What the trace holds under `id`, in order.
  std::vector<std::uint32_t> Recorded(core::SpanId id) {
    EXPECT_EQ(trace.tracer.DroppedCount(), 0U) << "the trace is too small for what the check recorded";
    return ArgsOf(trace, id);
  }

  TraceFixture<TraceRecords> trace;
  FakeSink sink;
  core::TraceStream stream{trace.tracer, sink};
  FakeStorage storage;
  SteppingClock clock{50};
  // On the heap, where the application keeps it.
  std::unique_ptr<Check> check = std::make_unique<Check>(storage, clock, stream);
};

}  // namespace bn::test
