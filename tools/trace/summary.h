#pragma once

#include <cstdint>
#include <iosfwd>
#include <map>

#include "core/trace.h"
#include "trace/decoder.h"

namespace bn::trace_tool {

// Counts the spans of each duration in the current boot, and writes a table of
// percentiles when the next boot begins (docs/trace-summary.md). It therefore
// need not keep the earlier runs of a long capture.
class TimingSummary {
 public:
  void Add(const Event& event, std::ostream& out);
  void Finish(std::ostream& out);

 private:
  using Durations = std::map<std::uint64_t, std::uint64_t>;
  int boot_ = 0;
  std::map<core::SpanId, Durations> spans_;
  Durations screen_;
};

}  // namespace bn::trace_tool
