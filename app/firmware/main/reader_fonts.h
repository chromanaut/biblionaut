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

// The source lives for the boot. Check the pack before constructing the
// reader, set the size range before loading choices and borrow the viewer's
// workspace only after it has allocated its page and import memory.
core::ByteMap* OpenReaderFonts() noexcept;
void ConfigureReaderFonts(reader::ScreenSwitcher& switcher, std::size_t heapPsramBytes) noexcept;
[[nodiscard]] bool StartReaderFonts(reader::ScreenSwitcher& switcher, core::TraceStream& stream,
                                    std::size_t heapPsramBytes) noexcept;

}  // namespace bn::firmware
