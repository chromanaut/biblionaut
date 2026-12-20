#pragma once

#include <cstdint>
#include <iosfwd>
#include <map>

#include "core/trace.h"
#include "trace/decoder.h"

namespace bn::trace_tool {

// Keep counts for distinct durations in the current boot. Flush on the
// next boot so a long capture need not retain its earlier runs.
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
