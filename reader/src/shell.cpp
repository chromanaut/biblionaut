#include "reader/shell.h"

#include <cstdint>
#include <string_view>

namespace bn::reader {

Shell::Shell(core::Display& display, core::Clock& clock, core::Storage& storage, core::TraceStream& stream,
             core::ByteMap& fonts, std::string_view defaultLanguage, std::uint16_t margin,
             const epub::MemoryBudget& budget)
    : desk_(display, clock, fonts), book_(desk_, clock, storage, stream, defaultLanguage, margin, budget) {}

Shell::~Shell() = default;

}  // namespace bn::reader
