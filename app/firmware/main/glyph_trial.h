#pragma once

#include <cstddef>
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
std::string_view GlyphTrialCommand() noexcept;
// A resume comparison uses the ordinary reader and its saved place.
bool GlyphTrialResumes() noexcept;
void StartGlyphTrial(reader::Shell& shell, core::TraceStream& stream, std::size_t heapPsramBytes) noexcept;

}  // namespace bn::firmware
