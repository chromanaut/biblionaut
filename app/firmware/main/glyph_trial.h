#pragma once

#include <cstdint>
#include <string_view>

namespace bn::firmware {

// USB commands are accepted only in a build with an isolated sample book.
bool CheckBuiltinFonts() noexcept;
bool SelectGlyphTrial(std::string_view request) noexcept;
std::string_view GlyphTrialCommand() noexcept;
bool GlyphTrialResumes() noexcept;
bool ResetTrialCaches() noexcept;
std::uint16_t GlyphTrialSize() noexcept;
bool UsesSizeMenu() noexcept;

}  // namespace bn::firmware
