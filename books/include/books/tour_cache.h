#pragma once

#include <string_view>

#include "core/storage.h"

namespace bn::reader {

// Before starting a book tour, clear the generated files of one named
// EPUB in /books ("BOOK name.epub") or every visible EPUB there ("ALL").
// Storage must be started and the viewer must not have any files open.
// A failure can leave a partially cleared cache. Repeating the request is safe.
[[nodiscard]] core::StorageStatus ClearTourCache(core::Storage& storage, std::string_view target) noexcept;

}  // namespace bn::reader
