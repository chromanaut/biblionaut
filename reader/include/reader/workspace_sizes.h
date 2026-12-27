#pragma once

#include <cstdint>

#include "reader/workspace.h"

namespace bn::reader {

// The sizes of the reader's workspace on a panel whose page is `pageWidth`
// pixels wide: what every piece that borrows from it needs, for pages and for
// an import, with room for each to be aligned (docs/import-memory.md). It
// includes all of those pieces, so none of them may include this header.
// Returns sizes that do not fit (WorkspaceSizes::Fit()) if `pageWidth` is 0.
WorkspaceSizes WorkspaceSizesFor(std::uint16_t pageWidth) noexcept;

}  // namespace bn::reader
