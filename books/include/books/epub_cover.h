#pragma once

#include <cstdint>

#include "epub/book_bundle.h"
#include "epub/bundle.h"
#include "epub/package.h"

namespace bn::reader {

// Returns whether PagePictures (books/page_pictures.h) can fit a picture of
// this type to a box. It cannot fit a drawing (an SVG file).
constexpr bool CanBeFitted(epub::MediaType type) noexcept {
  return type == epub::MediaType::kJpeg || type == epub::MediaType::kPng || type == epub::MediaType::kGif;
}

// The location of a book's cover in its EPUB, for a book without a bundle.
// TitleReader finds it, the library's index stores it (books/library_index.h),
// and PagePictures makes the cover from it. It holds the same facts that a
// bundle records, so PagePictures finds the same cover in the picture cache
// once the book has a bundle.
struct EpubCover {
  epub::BundleFile file = {};           // The cover's ZIP entry and its type.
  std::uint16_t number = 0;             // The cover's number among the book's pictures.
  std::uint16_t pictures = 0;           // The number of pictures in the book.
  std::uint32_t epubBytes = 0;          // The size of the EPUB.
  std::uint32_t directoryChecksum = 0;  // The checksum of the EPUB's ZIP directory (epub::ZipDirectorySum).

  // Returns whether the book has a cover that the library can show.
  bool Shown() const noexcept {
    return (file.flags & epub::kBundleFilePresent) != 0 && number < pictures &&
           CanBeFitted(static_cast<epub::MediaType>(file.kind));
  }
};

}  // namespace bn::reader
