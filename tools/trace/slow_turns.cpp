#include "trace/slow_turns.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <ostream>
#include <set>
#include <utility>
#include <vector>

#include "books/trace_ids.h"
#include "core/trace_ids.h"
#include "hw/trace_ids.h"
#include "trace/names.h"
#include "ui/trace_ids.h"

namespace bn::trace_tool {
namespace {

// Returns whether to omit a span from the breakdown. Some spans measure the
// time since an earlier request, sometimes across several turns, and do not
// show what occupied the loop. The generic slice spans overlap the named span
// of the operation that ran the slice.
bool Excluded(core::SpanId id) {
  if (id == hw::kSpanJobQueue || id == core::kSpanJobWait || id == core::kSpanSliceStop ||
      id == core::kSpanSliceDeadline || id == core::kSpanSliceLimit || id == core::kSpanSliceInput) {
    return true;
  }
  return id == reader::kSpanPressToDispatch || id == reader::kSpanHoldToDispatch || id == ui::kSpanPressToRefresh ||
         id == ui::kSpanPressToShown || id == reader::kSpanPressToSleep || id == ui::kSpanAskedToRefresh ||
         id == ui::kSpanAskedToShown || id == hw::kSpanButtonPress || id == hw::kSpanButtonRelease;
}

struct Edge {
  std::uint64_t time;
  std::size_t index;
  bool start;
};

}  // namespace

void SlowTurns::Add(const Event& event, std::ostream& out) {
  if (event.boot != boot_) {
    boot_ = event.boot;
    spans_.clear();
    incomplete_ = false;
  }
  if (event.kind == EventKind::kDropped) {
    incomplete_ = true;
  }
  if (event.kind != EventKind::kSpan) {
    return;
  }
  if (event.id == reader::kSpanAppTurn) {
    seen_ = true;
    if (event.durationUs > thresholdUs_) {
      Report(event, out);
    }
    spans_.clear();
    incomplete_ = false;
    return;
  }
  // A live capture below trace level 3 has no app_turn spans, so limit the
  // list.
  constexpr std::size_t kMaxSpans = 4096;
  if (event.durationUs != 0 && !Excluded(event.id)) {
    if (spans_.size() == kMaxSpans) {
      incomplete_ = true;
    } else {
      spans_.push_back({event.timeUs, event.durationUs, event.id, event.task});
    }
  }
}

void SlowTurns::Report(const Event& turn, std::ostream& out) const {
  std::vector<Edge> edges;
  for (std::size_t i = 0; i < spans_.size(); ++i) {
    const Span& span = spans_.at(i);
    if (span.task == turn.task && span.start >= turn.timeUs &&
        span.start + span.duration <= turn.timeUs + turn.durationUs) {
      edges.push_back({span.start, i, true});
      edges.push_back({span.start + span.duration, i, false});
    }
  }
  std::ranges::sort(edges, {}, &Edge::time);

  // Count each interval once, for the shortest active span, so that nested work
  // counts for the inner operation. If two spans are equally long, count the
  // interval for the span that completed first.
  std::set<std::pair<std::uint64_t, std::size_t>> active;
  std::map<core::SpanId, std::uint64_t> times;
  std::uint64_t last = turn.timeUs;
  std::uint64_t other = turn.durationUs;
  for (const Edge& edge : edges) {
    if (!active.empty() && edge.time > last) {
      times[spans_.at(active.begin()->second).id] += edge.time - last;
      other -= edge.time - last;
    }
    const auto key = std::pair{spans_.at(edge.index).duration, edge.index};
    if (edge.start) {
      active.insert(key);
    } else {
      active.erase(key);
    }
    last = edge.time;
  }

  out << "boot=" << boot_ << " start_us=" << turn.timeUs << " turn_us=" << turn.durationUs << " screen_us=" << turn.arg
      << " other_us=" << other;
  if (incomplete_) {
    out << " incomplete";
  }
  for (const auto& [id, duration] : times) {
    const auto info = Describe(id);
    out << " " << info.part << '/' << info.name << "=" << duration;
  }
  out << '\n';
}

}  // namespace bn::trace_tool
