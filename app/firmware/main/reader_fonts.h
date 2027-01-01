#pragma once

#include <cstddef>

namespace bn::core {
class ByteMap;
class TraceStream;
}  // namespace bn::core
namespace bn::reader {
class ScreenSwitcher;
}

namespace bn::firmware {

// The fonts of the book viewer: these functions connect the font files in the
// partition, the glyph caches, and the worker that runs FreeType. Call them in
// this order at startup. docs/render-check.md describes the caches.

// Checks the font partition and opens the flash glyph store. Call it before
// constructing the application. Returns null, and logs the reason, if the fonts
// are missing or the worker's memory is not available.
core::ByteMap* OpenReaderFonts() noexcept;
// Sets the memory budget, and gives the viewer its text faces. Call it before
// the viewer opens a book.
void ConfigureReaderFonts(reader::ScreenSwitcher& switcher, std::size_t heapPsramBytes) noexcept;
// Gives the viewer its source of bitmaps, and borrows the viewer's workspace.
// Call it after the viewer has allocated its memory for pages and imports.
void StartReaderFonts(reader::ScreenSwitcher& switcher, core::TraceStream& stream) noexcept;

}  // namespace bn::firmware
