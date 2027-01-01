#include "reader/workspace_sizes.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "books/book_epub.h"
#include "books/book_importer.h"
#include "books/book_shelf.h"
#include "books/library_index.h"
#include "books/page_finder.h"
#include "books/page_pictures.h"
#include "reader/page_drawer.h"

namespace bn::reader {
namespace {

// The bytes for `count` objects, and the most padding that aligns them.
template <class T>
constexpr std::size_t Room(std::size_t count = 1) noexcept {
  return sizeof(T) * count + alignof(T) - 1;
}

constexpr std::size_t LayoutBytes() noexcept {
  constexpr std::size_t kRows = draw::LetterPainter::kMostStripRows;
  return Room<layout::LineBreaker::Node>(layout::LineBreaker::kUsualNodes) +
         Room<layout::ParagraphSetter::Record>(layout::ParagraphSetter::kUsualRecords) +
         Room<layout::PageFromBottom::Entry>(layout::PageFromBottom::kUsualEntries) +
         2 * Room<layout::ChapterLine>(PageFinder::kMostLines) + Room<layout::ParagraphSetter>() +
         Room<layout::ChapterPager>() +
         Room<std::int16_t>(draw::LetterPainter::CellsFor(PageDrawer::kWidestLetter, kRows)) +
         draw::LetterPainter::GrayFor(PageDrawer::kWidestLetter, kRows) + Room<draw::LetterPainter>();
}

constexpr std::size_t kScratch =
    core::Inflater::kWindowBytes + Room<epub::ZipEntryReader>() + Room<PagePictures::Maker>();

std::size_t DecoderBytes(std::uint16_t width) noexcept {
  return core::Inflater::kWindowBytes + draw::PngReader::kWindowBytes + PagePictures::RowBytesFor(width) +
         2 * std::size_t{width} + Room<std::int16_t>(draw::Ditherer::ErrorsFor(width)) + Room<core::BlockFile>() +
         Room<epub::ZipArchive>() + Room<epub::ZipDirectorySum>() + Room<epub::ZipEntryReader>() +
         Room<PagePictures::Maker>();
}

constexpr auto kBudget = epub::kBudgetWithoutPsram;
// The importer allocates its buffers as arrays of 8-byte words.
constexpr std::size_t Piece(std::size_t bytes) noexcept { return Room<std::uint64_t>((bytes + 7) / 8); }
constexpr std::size_t kImportFirst =
    Room<BookImporter>() + Piece(kBudget.xmlBytes) + Piece(epub::ChapterImporter::kWorkBytes);
constexpr std::size_t kImportSecond =
    Piece(core::Inflater::kWindowBytes) + Piece(std::max(kBudget.packageBytes, kBudget.rulesBytes));
// A separate block, because it fits in a gap of the heap that is too small for
// the page's bitmaps.
constexpr std::size_t kAuxiliary =
    std::max(Piece(epub::kCharacterSetBytes), BookEpub::kBlockBytes + alignof(std::uint32_t) - 1);
// Holds the table of paths of almost any book that fits in the package reader's
// memory (BookPaths::MostBytesFor() names the exceptions). If the table leaves
// enough space, the importer also puts the reader of picture sizes here.
// Otherwise that reader uses the XML parser's memory after each document.
constexpr std::size_t kPathSpace =
    Piece(epub::BookPaths::MostBytesFor(kBudget.packageBytes + epub::ChapterImporter::kWorkBytes));
static_assert(kPathSpace >= Piece(1024) + Room<draw::PictureSizes>());

// The shelf checks an EPUB here when the viewer opens a book. The library uses
// the space for its index, because the viewer opens no book then.
std::size_t CheckBytes() noexcept { return std::max(BookShelf::CheckBytes(), LibraryIndex::MemoryBytes()); }

}  // namespace

WorkspaceSizes WorkspaceSizesFor(std::uint16_t pageWidth) noexcept {
  if (pageWidth == 0) {
    return {};
  }
  const std::size_t check = CheckBytes();
  const auto decoder = DecoderBytes(pageWidth);
  return {
      .first = std::max(decoder, kImportFirst + kPathSpace),
      .second = std::max(LayoutBytes() + Room<std::uint32_t>(draw::Scaler::SumsFor(pageWidth)) +
                             PagePictures::kGatherBytes + (alignof(std::uint32_t) - 1) + pageWidth + check,
                         kImportSecond),
      .small = kAuxiliary,
      .scratch = kScratch,
      .importer = kImportFirst,
      .layout = LayoutBytes(),
      .check = check,
      .decoder = decoder,
  };
}

}  // namespace bn::reader
