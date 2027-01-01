#pragma once

#include <cstddef>
#include <iosfwd>
#include <optional>
#include <string_view>

#include "core/memory_probe.h"
#include "trace/decoder.h"

namespace bn::trace_tool {

// Summarizes the heap samples around imports (docs/trace-memory.md). Prints a
// line as soon as the viewer has restored the page memory that it released for
// an import. Keeps only the current baseline and the totals of each heap in the
// current boot.
class MemorySummary {
 public:
  void Add(const Event& event, std::ostream& out);
  void Finish(std::ostream& out);
  bool Seen() const noexcept { return seen_; }

 private:
  struct Heap {
    std::size_t samples = 0;
    core::HeapStats minima{};
    std::optional<core::HeapStats> before;
    bool releasedAll = false;
    std::size_t restored = 0;
    std::size_t unpaired = 0;
    std::size_t allocationFailures = 0;
    std::size_t restoreFailures = 0;

    void BreakPair();
    void Record(std::string_view point, const core::HeapStats& stats);
    void Write(std::ostream& out, int boot, std::string_view name) const;
  };

  int boot_ = 0;
  Heap internal_;
  Heap psram_;
  bool seen_ = false;
};

}  // namespace bn::trace_tool
