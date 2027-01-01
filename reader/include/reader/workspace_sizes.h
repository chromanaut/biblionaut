#pragma once

#include <cstdint>

#include "books/workspace.h"

namespace bn::reader {

// Returns the sizes of the reader's workspace for a page that is `pageWidth`
// pixels wide. They include what each borrower needs, and the padding that
// aligns it (docs/import-memory.md). The source file includes the headers of
// all the borrowers, so a borrower must not include this header. If `pageWidth`
// is 0, returns sizes that ReaderWorkspace::Reserve() rejects.
WorkspaceSizes WorkspaceSizesFor(std::uint16_t pageWidth) noexcept;

}  // namespace bn::reader
