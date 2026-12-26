#pragma once

#include <cstdint>

#include "epub/book_bundle.h"
#include "epub/bundle.h"
#include "epub/package.h"

namespace bn::reader {

// Whether PagePictures (reader/page_pictures.h) fits a picture of this type to a
// box: one made of pixels, not a drawing.
constexpr bool CanBeFitted(epub::MediaType type) noexcept {
  return type == epub::MediaType::kJpeg || type == epub::MediaType::kPng || type == epub::MediaType::kGif;
}

// Where the cover of a book is in its EPUB: what the book's bundle would record of
// it, for a book that has none. The library's index keeps it
// (reader/library_index.h), and PagePictures makes the cover from it. So the
// pictures that it makes are those that it finds once the book has a bundle.
struct EpubCover {
  epub::BundleFile file = {};           // Its entry and its type.
  std::uint16_t number = 0;             // Its number among the book's pictures,
  std::uint16_t pictures = 0;           // and how many the book has.
  std::uint32_t epubBytes = 0;          // The size of the EPUB,
  std::uint32_t directoryChecksum = 0;  // and the checksum of its directory (epub::ZipDirectorySum).

  // Whether the book has a cover that a row can show.
  bool Shown() const noexcept {
    return (file.flags & epub::kBundleFilePresent) != 0 && number < pictures &&
           CanBeFitted(static_cast<epub::MediaType>(file.kind));
  }
};

}  // namespace bn::reader
