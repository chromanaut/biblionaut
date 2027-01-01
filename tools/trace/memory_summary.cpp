#include "trace/memory_summary.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <ostream>
#include <string_view>
#include <system_error>

namespace bn::trace_tool {
namespace {

// Reads one named field from the start of `text`, and removes it.
bool Field(std::string_view& text, std::string_view prefix, std::uint32_t& value) {
  if (!text.starts_with(prefix)) {
    return false;
  }
  text.remove_prefix(prefix.size());
  const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
  if (result.ec != std::errc{}) {
    return false;
  }
  text.remove_prefix(static_cast<std::size_t>(result.ptr - text.data()));
  return true;
}

}  // namespace

void MemorySummary::Heap::BreakPair() {
  if (before) {
    ++unpaired;
    before.reset();
  }
  releasedAll = false;
}

void MemorySummary::Heap::Record(std::string_view point, const core::HeapStats& stats) {
  if (samples == 0) {
    minima = stats;
  }
  ++samples;
  minima.freeBytes = std::min(minima.freeBytes, stats.freeBytes);
  minima.largestFreeBlock = std::min(minima.largestFreeBlock, stats.largestFreeBlock);
  minima.lowestFreeBytes = std::min(minima.lowestFreeBytes, stats.lowestFreeBytes);

  if (point == "before_release_pages") {
    BreakPair();
    before = stats;
  } else if (point == "before_release_all") {
    // If the importer still does not fit, the viewer also releases the panel's
    // memory. Keep the sample from before the first release.
    if (releasedAll) {
      BreakPair();
    }
    if (!before) {
      before = stats;
    }
    releasedAll = true;
  } else if (point == "allocate_failed" || point == "importer_failed" || point == "retry_failed") {
    ++allocationFailures;
  } else if (point == "restore_failed") {
    ++restoreFailures;
    before.reset();
    releasedAll = false;
  } else if (point == "open_book" || point == "before_sleep" || point == "before_allocate") {
    BreakPair();
  }
}

void MemorySummary::Add(const Event& event, std::ostream& out) {
  if (event.boot != boot_) {
    Finish(out);
    boot_ = event.boot;
  }
  if (event.kind == EventKind::kDropped) {
    internal_.BreakPair();
    psram_.BreakPair();
  }
  constexpr std::string_view kPrefix = "book: memory ";
  std::string_view text = event.text;
  if (event.kind != EventKind::kText || !text.starts_with(kPrefix)) {
    return;
  }
  text.remove_prefix(kPrefix.size());
  const auto point = text.substr(0, text.find(' '));
  text.remove_prefix(point.size());
  const bool external = text.starts_with(" psram ");
  if (point.empty() || (!external && !text.starts_with(" heap "))) {
    internal_.BreakPair();
    psram_.BreakPair();
    return;
  }
  const std::string_view name = external ? "psram" : "heap";
  Heap& heap = external ? psram_ : internal_;
  text.remove_prefix(name.size() + 1);
  core::HeapStats stats{};
  if (!Field(text, " free=", stats.freeBytes) || !Field(text, " largest=", stats.largestFreeBlock) ||
      !Field(text, " low=", stats.lowestFreeBytes) || !text.empty()) {
    heap.BreakPair();
    return;
  }
  seen_ = true;
  heap.Record(point, stats);
  if (point == "restored") {
    ++heap.restored;
    if (!heap.before) {
      ++heap.unpaired;
      return;
    }
    out << "boot=" << boot_ << " " << name << " restored_us=" << event.timeUs << " free=" << stats.freeBytes
        << " largest=" << stats.largestFreeBlock
        << " free_delta=" << static_cast<std::int64_t>(stats.freeBytes) - heap.before->freeBytes
        << " largest_delta=" << static_cast<std::int64_t>(stats.largestFreeBlock) - heap.before->largestFreeBlock
        << '\n';
    heap.before.reset();
    heap.releasedAll = false;
  }
}

void MemorySummary::Heap::Write(std::ostream& out, int boot, std::string_view name) const {
  if (samples != 0) {
    out << "boot=" << boot << " " << name << " samples=" << samples << " min_free=" << minima.freeBytes
        << " min_largest=" << minima.largestFreeBlock << " low=" << minima.lowestFreeBytes << " restored=" << restored
        << " allocation_failures=" << allocationFailures << " restore_failures=" << restoreFailures
        << " unpaired=" << (unpaired + (before ? 1U : 0U)) << '\n';
  }
}

void MemorySummary::Finish(std::ostream& out) {
  internal_.Write(out, boot_, "heap");
  psram_.Write(out, boot_, "psram");
  internal_ = {};
  psram_ = {};
}

}  // namespace bn::trace_tool
