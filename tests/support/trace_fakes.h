#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/clock.h"
#include "core/trace.h"

namespace bn::test {

class FakeClock final : public core::Clock {
 public:
  std::uint64_t NowUs() noexcept override { return now; }
  std::uint64_t now = 0;
};

// Counts the locks, and how many of them are held, so that tests can check that
// the tracer guards every access to the ring and releases each lock.
class FakeSync final : public core::TraceSync {
 public:
  void Lock() noexcept override {
    ++lockCount;
    ++depth;
    if (depth > maxDepth) {
      maxDepth = depth;
    }
  }
  void Unlock() noexcept override { --depth; }
  std::uint8_t CurrentTask() noexcept override { return task; }

  int lockCount = 0;
  int depth = 0;
  int maxDepth = 0;
  std::uint8_t task = 0;
};

// A tracer with its own storage, which is the active tracer while the object
// exists.
template <std::size_t Capacity>
struct TraceFixture {
  TraceFixture() noexcept { core::SetActiveTracer(&tracer); }
  ~TraceFixture() { core::SetActiveTracer(nullptr); }

  TraceFixture(const TraceFixture&) = delete;
  TraceFixture& operator=(const TraceFixture&) = delete;

  FakeClock clock;
  FakeSync sync;
  std::array<core::TraceRecord, Capacity> storage{};
  core::Tracer tracer{storage, clock, sync};
};

// Drains the records from `trace`, and returns the arguments of the records of
// `id`, in order.
template <std::size_t Capacity>
std::vector<std::uint32_t> ArgsOf(TraceFixture<Capacity>& trace, core::SpanId id) {
  std::array<core::TraceRecord, Capacity> records{};
  const std::size_t count = trace.tracer.Drain(records);
  std::vector<std::uint32_t> args;
  for (std::size_t i = 0; i < count; ++i) {
    if (records.at(i).id == id) {
      args.push_back(records.at(i).arg);
    }
  }
  return args;
}

inline constexpr core::SpanId kSpanOuter = core::MakeSpanId(core::TracePart::kCore, 1);
inline constexpr core::SpanId kSpanInner = core::MakeSpanId(core::TracePart::kCore, 2);
inline constexpr core::SpanId kSpanMark = core::MakeSpanId(core::TracePart::kReader, 7);

}  // namespace bn::test
