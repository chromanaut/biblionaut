#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bn::core {
class ByteMap;
class TraceStream;
}  // namespace bn::core
namespace bn::reader {
class ScreenSwitcher;
}

namespace bn::firmware {

#ifdef BN_BUILTIN_FONTS
// Check the built-in reading files against desktop checksums at 28 px.
bool CheckBuiltinFonts() noexcept;
#endif
// Selects the comparison at the tour prompt for this boot only.
bool SelectGlyphTrial(std::string_view request) noexcept;
std::string_view GlyphTrialCommand() noexcept;
// A resume comparison uses the ordinary reader and its saved place.
bool GlyphTrialResumes() noexcept;
#ifdef BN_RUNTIME_SIZES
std::uint16_t GlyphTrialSize() noexcept;
bool UsesSizeMenu() noexcept;
// The adjustable source must supply the range before the screen switcher reads
// settings.
void AttachSizeMenu(reader::ScreenSwitcher& switcher, std::size_t heapPsramBytes) noexcept;
bool UsesDemandSizes() noexcept;
#endif
#ifdef BN_RUNTIME_BOOK
// Measure the runtime face and return the fonts map the switcher should open.
core::ByteMap* PrepareRuntimeFonts() noexcept;
#endif
void StartGlyphTrial(reader::ScreenSwitcher& switcher, core::TraceStream& stream, std::size_t heapPsramBytes) noexcept;

}  // namespace bn::firmware
