#pragma once

#include <string>
#include <string_view>

#include "core/trace.h"

namespace bn::trace_tool {

// The names for a trace ID.
struct SpanInfo {
  std::string_view part;      // "reader", "layout", ...
  std::string name;           // The ID's name, or "#<index>" if this tool does not know it.
  std::string_view argument;  // The meaning of the record's argument, or empty if it has none.
  bool known = false;
};

// Returns the name of a part, as the output shows it.
std::string_view PartName(core::TracePart part) noexcept;

// Looks up an ID in the table made from each part's list of IDs.
SpanInfo Describe(core::SpanId id);

// Returns the number of known IDs, for the tests.
std::size_t KnownSpanCount() noexcept;

}  // namespace bn::trace_tool
