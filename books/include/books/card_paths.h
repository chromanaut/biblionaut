#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/text.h"

namespace bn::reader {

// Keep each trial's library, settings, places and generated
// files together on a card that may also hold the owner's books.
#ifdef BN_RUNTIME_FONTS
// Even the renderer translation unit, which also enables the shared
// run and size code, must see the normal reader paths.
#define BN_CARD_ROOT ""
#elif defined(BN_LIVE_FONTS)
#define BN_CARD_ROOT "/.bn-live"
#elif defined(BN_RUNTIME_SIZES)
#define BN_CARD_ROOT "/.bn-sizes"
#elif defined(BN_RUNTIME_MIXED)
#define BN_CARD_ROOT "/.bn-mixed"
#elif defined(BN_RUNTIME_BOOK)
#define BN_CARD_ROOT "/.bn-runtime"
#elif defined(BN_READER_PICTURES)
#define BN_CARD_ROOT "/.bn-pictures"
#else
#define BN_CARD_ROOT ""
#endif

// The folder of the books that the book viewer lists: the EPUBs at its top
// level (books/book_shelf.h). The checks that read books find them here too.
#ifdef BN_LIVE_FONTS
// Share only the input files. Even the live reader's import bundles are private.
inline constexpr std::string_view kBooksFolder = "/books";
#else
inline constexpr std::string_view kBooksFolder = BN_CARD_ROOT "/books";
#endif

// The ending of a book's name, in any case.
inline constexpr std::string_view kBookEnding = ".epub";

// Whether a file named `name` is a book: its name ends in kBookEnding, in any
// case, and does not begin with a dot, which marks a hidden file, such as the
// `._` file that a Mac writes beside each file it copies to a card.
constexpr bool IsBookName(std::string_view name) noexcept {
  return !name.empty() && name.front() != '.' && core::EndsWithButForCase(name, kBookEnding);
}

// What the reader's screens call the book whose file is named `file`, a book's
// name (IsBookName()), where they do not know its title: the name that its owner
// gave the file, without the ending.
std::string_view BookLabel(std::string_view file) noexcept;

// The folder at the top of the card that holds the files that the reader
// makes for itself: the books' bundles and pictures, where each book was left,
// and the drawing viewer's files. Its name begins with a dot, so a
// computer hides it, and code that lists a folder on the card skips it. The
// code that writes a file in it creates the folders it needs first if they
// are missing (core::MakeDirectories()).
inline constexpr std::string_view kReaderFolder = BN_CARD_ROOT "/.biblionaut";

// The books' bundles (epub/bundle.h), each named after its EPUB
// (BundleName()).
inline constexpr std::string_view kBundleFolder = BN_CARD_ROOT "/.biblionaut/bundles";

// A book's place and statistics each use the bundle's name in their
// own folder. Automated responsiveness runs leave the reader's files alone.
#ifdef BN_BOOK_RESPONSIVENESS
inline constexpr std::string_view kPlaceFolder = BN_CARD_ROOT "/.biblionaut/test-places";
inline constexpr std::string_view kStatsFolder = BN_CARD_ROOT "/.biblionaut/test-stats";
#else
inline constexpr std::string_view kPlaceFolder = BN_CARD_ROOT "/.biblionaut/places";
inline constexpr std::string_view kStatsFolder = BN_CARD_ROOT "/.biblionaut/stats";
#endif

// Completed chapter counts, one file for each book and layout.
inline constexpr std::string_view kPageIndexFolder = BN_CARD_ROOT "/.biblionaut/page-counts";

// What the library shows of each book that has been opened
// (books/library_index.h).
inline constexpr std::string_view kLibraryIndexPath = BN_CARD_ROOT "/.biblionaut/library";

// The pictures that the book viewer has made for the books' pages, a file for
// each book (draw::PictureCache, PicturesPath()).
inline constexpr std::string_view kPicturesFolder = BN_CARD_ROOT "/.biblionaut/pictures";

// The file of the drawings and pictures that the drawing viewer has shown
// (draw::PictureCache).
inline constexpr std::string_view kDrawingPicturesPath = BN_CARD_ROOT "/.biblionaut/drawing-pictures";

// The file in which the drawing viewer records what the drawing it shows
// draws (draw::SpoolWriter), rebuilt for each drawing.
inline constexpr std::string_view kDrawingSpoolPath = BN_CARD_ROOT "/.biblionaut/drawing-spool";

// The reader's settings (settings/settings_file.h): the book that the book
// viewer has open, and the size, typeface and alignment it shows books in.
#ifdef BN_BOOK_RESPONSIVENESS
inline constexpr std::string_view kSettingsPath = BN_CARD_ROOT "/.biblionaut/test-settings";
#else
inline constexpr std::string_view kSettingsPath = BN_CARD_ROOT "/.biblionaut/settings";
#endif

// Font caches belong to the reader. The isolated trials retain their
// own cache locations alongside their private reader folders.
#ifdef BN_RUNTIME_FONTS
inline constexpr std::string_view kCardRoot = kReaderFolder;
inline constexpr std::string_view kGlyphCachePath = "/.biblionaut/glyphs.bin";
static_assert(kBooksFolder == "/books" && kReaderFolder == "/.biblionaut" &&
              kGlyphCachePath.starts_with(kReaderFolder));
#elif defined(BN_RUNTIME_SIZES) || defined(BN_LIVE_FONTS)
inline constexpr std::string_view kCardRoot = BN_CARD_ROOT;
inline constexpr std::string_view kGlyphCachePath = BN_CARD_ROOT "/glyphs.bin";
static_assert(!kCardRoot.empty() && kReaderFolder.starts_with(kCardRoot));
#endif
#undef BN_CARD_ROOT

// Each is in the folder.
static_assert(kBundleFolder.starts_with(kReaderFolder) && kBundleFolder[kReaderFolder.size()] == '/');
static_assert(kPlaceFolder.starts_with(kReaderFolder) && kPlaceFolder[kReaderFolder.size()] == '/');
static_assert(kStatsFolder.starts_with(kReaderFolder) && kStatsFolder[kReaderFolder.size()] == '/');
static_assert(kPageIndexFolder.starts_with(kReaderFolder) && kPageIndexFolder[kReaderFolder.size()] == '/');
static_assert(kLibraryIndexPath.starts_with(kReaderFolder) && kLibraryIndexPath[kReaderFolder.size()] == '/');
static_assert(kPicturesFolder.starts_with(kReaderFolder) && kPicturesFolder[kReaderFolder.size()] == '/');
static_assert(kDrawingPicturesPath.starts_with(kReaderFolder) && kDrawingPicturesPath[kReaderFolder.size()] == '/');
static_assert(kDrawingSpoolPath.starts_with(kReaderFolder) && kDrawingSpoolPath[kReaderFolder.size()] == '/');
static_assert(kSettingsPath.starts_with(kReaderFolder) && kSettingsPath[kReaderFolder.size()] == '/');

// The path of the EPUB whose file in the books folder is called `name`.
std::string BookPath(std::string_view name);

// The most bytes of the EPUB's name at the start of its bundle's name.
inline constexpr std::size_t kBundleNameStart = 64;

// The name of the bundle of the EPUB at `epubPath` on the card: the EPUB's
// name without .epub, cut to kBundleNameStart bytes at most between two
// characters, then a tilde, the CRC-32 of the whole path in eight
// hexadecimal digits, and .bundle. "/books/Dune.epub" becomes
// "Dune~xxxxxxxx.bundle". The checksum is of the path with A to Z in lower
// case, since a card treats names that differ only in case as the same, so
// it tells apart two EPUBs of the same name in two folders, and an EPUB's
// bundle keeps its name however the name's case is written. So a name has
// at most 80 bytes, and a bundle's path or a place's fits on the card
// whatever the EPUB's name. An EPUB renamed or moved has another bundle.
std::string BundleName(std::string_view epubPath);
// The path of that bundle.
std::string BundlePathOf(std::string_view epubPath);

// The file in `folder` of the pictures of the EPUB at `epubPath` on the card,
// named by the same eight digits as its bundle: "/.biblionaut/pictures/xxxxxxxx"
// for the bundle "Dune~xxxxxxxx.bundle". So short a name takes one entry of a
// FAT card's folder, and a card finds a file by reading the folder's entries
// from the first.
std::string PicturesPath(std::string_view folder, std::string_view epubPath);
// The bytes that it adds to the folder's.
inline constexpr std::size_t kPicturesNameBytes = 9;

// The spine length determines how much space the directory needs.
std::string PageIndexPath(std::string_view epubPath, std::uint16_t documents, std::uint32_t layout);

}  // namespace bn::reader
