#pragma once

#include <string_view>

#include "core/storage.h"

namespace bn::reader {

// Removes the files that the firmware generated from a book in /books, such as
// its bundle and its page counts, so that a tour prepares the book again. The
// saved place and the settings stay. `target` is "BOOK name.epub" for one book,
// or "ALL" for every book.
//
// Start the storage first, and call this while no file is open. Returns
// kBadPath for any other target, and kNotFound if no book matches. After
// another failure, some files may be left: call it again.
[[nodiscard]] core::StorageStatus ClearTourCache(core::Storage& storage, std::string_view target) noexcept;

}  // namespace bn::reader
