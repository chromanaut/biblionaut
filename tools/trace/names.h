#pragma once

#include <string>
#include <string_view>

#include "core/trace.h"

namespace bn::trace_tool {

// What the tool knows about a trace id.
struct SpanInfo {
  std::string_view part;      // "reader", "layout", ...
  std::string name;           // The id's name, or "#<index>" if this tool does not know it.
  std::string_view argument;  // What the record's argument means, or empty if it has none.
  bool known = false;
};

// Returns the name of a part, as the output shows it.
std::string_view PartName(core::TracePart part) noexcept;

// Looks up an id in the table made from each part's list of ids.
SpanInfo Describe(core::SpanId id);

// Returns the number of known ids, for the tests.
std::size_t KnownSpanCount() noexcept;

}  // namespace bn::trace_tool
