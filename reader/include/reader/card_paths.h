#pragma once

#include <string_view>

namespace bn::reader {

// The folder at the top of the card that holds the files that the viewers
// make for themselves and can make again: the picture cache and the drawing
// spool. Its name begins with a dot, so a computer hides it, and code that
// lists a folder on the card skips it. The code that writes a file in it
// creates it first if it is missing (core::MakeDirectories()). The books'
// bundles are in /pages, and so is the file of where each book was left,
// which is the one file on the card that nothing can make again
// (reader/book_shelf.h).
inline constexpr std::string_view kReaderFolder = "/.biblionaut";

// The cache of the pictures that the book viewer and the drawing viewer
// make, at the size shown and in the panel's levels (draw::PictureCache).
inline constexpr std::string_view kPictureCacheFolder = "/.biblionaut/picture-cache";

// The file in which the drawing viewer records what the drawing it shows
// draws (draw::SpoolWriter), rebuilt for each drawing.
inline constexpr std::string_view kDrawingSpoolPath = "/.biblionaut/drawing-spool";

// Both are in the folder.
static_assert(kPictureCacheFolder.starts_with(kReaderFolder) && kPictureCacheFolder[kReaderFolder.size()] == '/');
static_assert(kDrawingSpoolPath.starts_with(kReaderFolder) && kDrawingSpoolPath[kReaderFolder.size()] == '/');

}  // namespace bn::reader
