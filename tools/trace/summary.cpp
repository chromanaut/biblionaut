#include "trace/summary.h"

#include <cstdint>
#include <map>
#include <ostream>

#include "books/trace_ids.h"
#include "trace/names.h"

namespace bn::trace_tool {
namespace {

using Durations = std::map<std::uint64_t, std::uint64_t>;

// Returns a percentile by the nearest-rank method, including durations of zero.
std::uint64_t Percentile(const Durations& samples, std::uint64_t count, std::uint64_t percent) {
  const auto rank = (count * percent + 99) / 100;
  std::uint64_t seen = 0;
  for (const auto& [duration, times] : samples) {
    seen += times;
    if (seen >= rank) {
      return duration;
    }
  }
  return samples.rbegin()->first;
}

void WriteRow(std::ostream& out, const Durations& samples) {
  std::uint64_t count = 0;
  std::uint64_t overFive = 0;
  std::uint64_t overTwenty = 0;
  for (const auto& [duration, times] : samples) {
    count += times;
    if (duration > 5000) {
      overFive += times;
    }
    if (duration > 20000) {
      overTwenty += times;
    }
  }
  out << '\t' << count << '\t' << Percentile(samples, count, 50) << '\t' << Percentile(samples, count, 95) << '\t'
      << Percentile(samples, count, 99) << '\t' << samples.rbegin()->first << '\t' << overFive << '\t' << overTwenty
      << '\n';
}

}  // namespace

void TimingSummary::Add(const Event& event, std::ostream& out) {
  if (event.boot != boot_) {
    Finish(out);
    boot_ = event.boot;
  }
  if (event.kind == EventKind::kSpan) {
    ++spans_[event.id][event.durationUs];
    if (event.id == reader::kSpanAppTurn) {
      ++screen_[event.arg];
    }
  }
}

void TimingSummary::Finish(std::ostream& out) {
  if (spans_.empty()) {
    return;
  }
  out << "=== boot " << boot_ << " timings ===\n"
      << "span\tcount\tp50_us\tp95_us\tp99_us\tmax_us\tover_5ms\tover_20ms\n";
  for (const auto& [id, durations] : spans_) {
    const auto info = Describe(id);
    out << info.part << '/' << info.name;
    WriteRow(out, durations);
    if (id == reader::kSpanAppTurn) {
      out << "reader/screen_tick";
      WriteRow(out, screen_);
    }
  }
  spans_.clear();
  screen_.clear();
}

}  // namespace bn::trace_tool
