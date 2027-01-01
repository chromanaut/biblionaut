#pragma once

#include <cstdint>
#include <string_view>

namespace bn::firmware {

// The commands of the scripted reader (docs/render-check.md), which only a
// build with BN_GLYPH_TRIAL accepts.

// Runs `BN-FACES`: draws a few letters in each reading face and compares their
// checksum with the desktop's. Returns whether all match.
bool CheckBuiltinFonts() noexcept;
// Selects the command `request`, which can end in " RESUME" or " COLD". Returns
// false if there is no such command.
bool SelectGlyphTrial(std::string_view request) noexcept;
// Returns the selected command without its suffix.
std::string_view GlyphTrialCommand() noexcept;
// Returns whether the command continues the previous run.
bool GlyphTrialResumes() noexcept;
// For a " COLD" command, deletes the trial's caches from the card. Returns
// false if the card fails.
bool ResetTrialCaches() noexcept;
// Returns the command's body size in pixels.
std::uint16_t GlyphTrialSize() noexcept;
// Returns whether the command changes the size in the book's menu.
bool UsesSizeMenu() noexcept;

}  // namespace bn::firmware
