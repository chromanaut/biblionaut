#pragma once

#include <string_view>

namespace bn::core {
class TraceStream;
}
namespace bn::reader {
class Shell;
}

namespace bn::firmware {

// Selects the comparison at the tour prompt for this boot only.
bool SelectGlyphTrial(std::string_view request) noexcept;
void StartGlyphTrial(reader::Shell& shell, core::TraceStream& stream) noexcept;

}  // namespace bn::firmware
