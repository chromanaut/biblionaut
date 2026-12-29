#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bn::core {
class ByteMap;
class TraceStream;
}  // namespace bn::core
namespace bn::reader {
class Shell;
}

namespace bn::firmware {

// Selects the comparison at the tour prompt for this boot only.
bool SelectGlyphTrial(std::string_view request) noexcept;
std::string_view GlyphTrialCommand() noexcept;
// A resume comparison uses the ordinary reader and its saved place.
bool GlyphTrialResumes() noexcept;
#ifdef BN_RUNTIME_SIZES
// Body size and its position in the trial pack's installed ladder.
struct TrialSize {
  std::uint16_t pixels;
  std::uint8_t step;
};
TrialSize GlyphTrialSize() noexcept;
bool UsesDemandSizes() noexcept;
#endif
#ifdef BN_RUNTIME_BOOK
// Measure the runtime face and return the fonts map the shell should open.
core::ByteMap* PrepareRuntimeFonts() noexcept;
#endif
void StartGlyphTrial(reader::Shell& shell, core::TraceStream& stream, std::size_t heapPsramBytes) noexcept;

}  // namespace bn::firmware
