#pragma once

#include <cstdint>
#include <string>

namespace bn::reader {

// What tells one EPUB from another of the same name, as a listing of its folder
// reports it, without a read of the file: its size, and when it was last
// written (core::FileInfo::modified).
struct EpubStamp {
  std::uint32_t bytes = 0;
  std::uint32_t modified = 0;

  bool operator==(const EpubStamp& other) const noexcept = default;
};

// A book that a listing of the books folder keeps (reader/book_shelf.h).
struct ListedBook {
  std::string name;  // The EPUB's file name.
  EpubStamp epub = {};
};

}  // namespace bn::reader
