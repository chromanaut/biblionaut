#pragma once

#include <cstdint>
#include <string>

namespace bn::reader {

// The facts that distinguish an EPUB from another EPUB of the same name. A
// listing of the books folder reports them without reading the EPUB.
struct EpubStamp {
  std::uint32_t bytes = 0;
  std::uint32_t modified = 0;  // When the file was last written (core::FileInfo::modified).

  bool operator==(const EpubStamp& other) const noexcept = default;
};

// A book in a listing of the books folder (books/book_shelf.h).
struct ListedBook {
  std::string name;  // The EPUB's file name.
  EpubStamp epub = {};
  // The book's number in the reading order (ReadingOrder::ReadOf()), or 0 if
  // the listing has no such order.
  std::uint32_t read = 0;
};

}  // namespace bn::reader
