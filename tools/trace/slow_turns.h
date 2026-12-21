#pragma once

#include <cstdint>
#include <iosfwd>
#include <vector>

#include "core/trace.h"
#include "trace/decoder.h"

namespace bn::trace_tool {

// Records arrive on completion, so the app_turn span closes the group
// of operations to examine. Retain no history across turns or boots.
class SlowTurns {
 public:
  explicit SlowTurns(std::uint32_t thresholdUs) : thresholdUs_(thresholdUs) {}
  void Add(const Event& event, std::ostream& out);
  bool Seen() const noexcept { return seen_; }

 private:
  struct Span {
    std::uint64_t start;
    std::uint64_t duration;
    core::SpanId id;
    std::uint8_t task;
  };
  void Report(const Event& turn, std::ostream& out) const;

  std::uint32_t thresholdUs_;
  int boot_ = 0;
  bool seen_ = false;
  bool incomplete_ = false;
  std::vector<Span> spans_;
};

}  // namespace bn::trace_tool
