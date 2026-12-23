#pragma once

namespace bn::core {
class TraceStream;
}
namespace bn::reader {
class Shell;
}

namespace bn::firmware {

// BN-IMAGE at the tour prompt selects the image for this boot only.
void UseOriginalImage() noexcept;
void StartGlyphTrial(reader::Shell& shell, core::TraceStream& stream) noexcept;

}  // namespace bn::firmware
