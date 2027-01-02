#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/text.h"

namespace bn::reader {

// Each trial build has a separate folder on the card for its library, settings,
// places, and generated files, so that it does not change the files of the
// ordinary firmware.
#ifdef BN_LIVE_FONTS
#define BN_CARD_ROOT "/.bn-live"
#elif defined(BN_GLYPH_TRIAL)
#define BN_CARD_ROOT "/.bn-sizes"
#else
#define BN_CARD_ROOT ""
#endif

// The folder whose EPUBs the library lists (docs/book-shelf.md). The device
// checks that read books also find them here.
#ifdef BN_LIVE_FONTS
// This trial reads the same EPUBs as the ordinary firmware, and writes
// everything else to its own folder.
inline constexpr std::string_view kBooksFolder = "/books";
#else
inline constexpr std::string_view kBooksFolder = BN_CARD_ROOT "/books";
#endif

// The ending of a book's file name, in any case.
inline constexpr std::string_view kBookEnding = ".epub";

// Returns whether a file named `name` is a book: whether the name ends in
// kBookEnding and does not begin with a dot. A Mac writes a hidden `._` file
// beside each file that it copies to a card.
constexpr bool IsBookName(std::string_view name) noexcept {
  return !name.empty() && name.front() != '.' && core::EndsWithButForCase(name, kBookEnding);
}

// Returns the text that the screens show for a book without a known title: the
// name of its file without the ending. IsBookName(file) must be true.
std::string_view BookLabel(std::string_view file) noexcept;

// The folder for the files that the firmware makes. Its name begins with a dot,
// so that a computer hides it. Code that writes a file here must first create
// the folders that are missing (core::MakeDirectories()).
inline constexpr std::string_view kReaderFolder = BN_CARD_ROOT "/.biblionaut";

// The books' bundles, whose names BundleName() returns.
inline constexpr std::string_view kBundleFolder = BN_CARD_ROOT "/.biblionaut/bundles";

// Each book's saved place and reading statistics, in files with the name of its
// bundle. The folder of statistics also has those of all books together. The
// automated responsiveness runs use separate folders.
#ifdef BN_BOOK_RESPONSIVENESS
inline constexpr std::string_view kPlaceFolder = BN_CARD_ROOT "/.biblionaut/test-places";
inline constexpr std::string_view kStatsFolder = BN_CARD_ROOT "/.biblionaut/test-stats";
#else
inline constexpr std::string_view kPlaceFolder = BN_CARD_ROOT "/.biblionaut/places";
inline constexpr std::string_view kStatsFolder = BN_CARD_ROOT "/.biblionaut/stats";
#endif

// The page counts of chapters, in one file for each book and layout
// (PageIndexPath()).
inline constexpr std::string_view kPageIndexFolder = BN_CARD_ROOT "/.biblionaut/page-counts";

// The library's index (books/library_index.h).
#ifdef BN_BOOK_RESPONSIVENESS
inline constexpr std::string_view kLibraryIndexPath = BN_CARD_ROOT "/.biblionaut/test-library";
#else
inline constexpr std::string_view kLibraryIndexPath = BN_CARD_ROOT "/.biblionaut/library";
#endif

// The pictures of the books' pages, in one file for each book (PicturesPath()).
inline constexpr std::string_view kPicturesFolder = BN_CARD_ROOT "/.biblionaut/pictures";

// The pictures that the drawing viewer has shown (draw::PictureCache).
inline constexpr std::string_view kDrawingPicturesPath = BN_CARD_ROOT "/.biblionaut/drawing-pictures";

// The recording of the drawing that the drawing viewer shows
// (draw::SpoolWriter). The viewer overwrites it for each drawing.
inline constexpr std::string_view kDrawingSpoolPath = BN_CARD_ROOT "/.biblionaut/drawing-spool";

// The reader's settings (settings/settings_file.h).
#ifdef BN_BOOK_RESPONSIVENESS
inline constexpr std::string_view kSettingsPath = BN_CARD_ROOT "/.biblionaut/test-settings";
#else
inline constexpr std::string_view kSettingsPath = BN_CARD_ROOT "/.biblionaut/settings";
#endif

// The cache of glyphs. The trial builds have a separate one.
#if !defined(BN_GLYPH_TRIAL) && !defined(BN_LIVE_FONTS)
inline constexpr std::string_view kCardRoot = kReaderFolder;
inline constexpr std::string_view kGlyphCachePath = "/.biblionaut/glyphs.bin";
static_assert(kBooksFolder == "/books" && kReaderFolder == "/.biblionaut" &&
              kGlyphCachePath.starts_with(kReaderFolder));
#else
inline constexpr std::string_view kCardRoot = BN_CARD_ROOT;
inline constexpr std::string_view kGlyphCachePath = BN_CARD_ROOT "/glyphs.bin";
static_assert(!kCardRoot.empty() && kReaderFolder.starts_with(kCardRoot));
#endif
#undef BN_CARD_ROOT

// Each of these paths is in kReaderFolder.
static_assert(kBundleFolder.starts_with(kReaderFolder) && kBundleFolder[kReaderFolder.size()] == '/');
static_assert(kPlaceFolder.starts_with(kReaderFolder) && kPlaceFolder[kReaderFolder.size()] == '/');
static_assert(kStatsFolder.starts_with(kReaderFolder) && kStatsFolder[kReaderFolder.size()] == '/');
static_assert(kPageIndexFolder.starts_with(kReaderFolder) && kPageIndexFolder[kReaderFolder.size()] == '/');
static_assert(kLibraryIndexPath.starts_with(kReaderFolder) && kLibraryIndexPath[kReaderFolder.size()] == '/');
static_assert(kPicturesFolder.starts_with(kReaderFolder) && kPicturesFolder[kReaderFolder.size()] == '/');
static_assert(kDrawingPicturesPath.starts_with(kReaderFolder) && kDrawingPicturesPath[kReaderFolder.size()] == '/');
static_assert(kDrawingSpoolPath.starts_with(kReaderFolder) && kDrawingSpoolPath[kReaderFolder.size()] == '/');
static_assert(kSettingsPath.starts_with(kReaderFolder) && kSettingsPath[kReaderFolder.size()] == '/');

// Returns the path of the EPUB named `name` in the books folder.
std::string BookPath(std::string_view name);

// The most bytes of the EPUB's name that a bundle's name begins with.
inline constexpr std::size_t kBundleNameStart = 64;

// Returns the name of the bundle of the EPUB at `epubPath`: the EPUB's name
// without .epub, a tilde, the CRC-32 of the whole path in hexadecimal digits,
// and .bundle. "/books/Dune.epub" becomes "Dune~xxxxxxxx.bundle".
//
// The checksum is that of the path in lower case, because a card ignores the
// case of ASCII letters in names. The checksum distinguishes two EPUBs of the
// same name in different folders. BundleName() cuts the EPUB's name to at most
// kBundleNameStart bytes, without splitting a character, so the path of a
// bundle is never too long for the card. If someone renames or moves an EPUB,
// its old bundle no longer belongs to it.
std::string BundleName(std::string_view epubPath);
// Returns the path of that bundle.
std::string BundlePathOf(std::string_view epubPath);

// Returns the path of the file in `folder` with the pictures of the EPUB at
// `epubPath`. Its name is the checksum in the bundle's name:
// "/.biblionaut/pictures/xxxxxxxx" for "Dune~xxxxxxxx.bundle". Such a short
// name needs only one entry of a FAT folder, which makes the file faster to
// find, because the card's file system reads the entries in order.
std::string PicturesPath(std::string_view folder, std::string_view epubPath);
// How much longer that path is than `folder`, in bytes.
inline constexpr std::size_t kPicturesNameBytes = 9;

// Returns the path of the file with a book's page counts for the layout
// `layout`. The name includes the number of `documents` in the spine, because
// it determines the size of the file's directory.
std::string PageIndexPath(std::string_view epubPath, std::uint16_t documents, std::uint32_t layout);

}  // namespace bn::reader
