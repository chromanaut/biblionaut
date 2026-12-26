#include "reader/workspace.h"

#include <algorithm>

#include "reader/book_importer.h"
#include "reader/book_shelf.h"
#include "reader/library_index.h"
#include "reader/page_drawer.h"
#include "reader/page_finder.h"
#include "reader/page_pictures.h"

namespace bn::reader {
namespace {

// Allow padding even when the first byte of a block is unaligned.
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
// The fixed pieces are aligned to eight bytes and their sizes round up
// to a multiple of eight. The XML and package budgets use the same words.
constexpr std::size_t Piece(std::size_t bytes) noexcept { return Room<std::uint64_t>((bytes + 7) / 8); }
constexpr std::size_t kImportFirst =
    Room<BookImporter>() + Piece(kBudget.xmlBytes) + Piece(epub::ChapterImporter::kWorkBytes);
constexpr std::size_t kImportSecond =
    Piece(core::Inflater::kWindowBytes) + Piece(std::max(kBudget.packageBytes, kBudget.rulesBytes));
// Leave room for the page's letters beside the second block. Both
// uses of this smaller allocation fit in a separate part of the heap.
constexpr std::size_t kAuxiliary =
    std::max(Piece(epub::kCharacterSetBytes), PagePictures::kBlockBytes + alignof(std::uint32_t) - 1);
// Holds the table of a book's paths, whatever book fits the package reader's
// memory (BookPaths::MostBytesFor() names the books that it leaves out).
// Small tables share this space with the picture-size reader. For larger
// tables the reader uses the XML parser's memory after each document.
constexpr std::size_t kPathSpace =
    Piece(epub::BookPaths::MostBytesFor(kBudget.packageBytes + epub::ChapterImporter::kWorkBytes));
static_assert(kPathSpace >= Piece(1024) + Room<draw::PictureSizes>());

// The check of an EPUB as its book opens, or the library's index while no book
// opens.
std::size_t CheckBytes() noexcept { return std::max(BookShelf::CheckBytes(), LibraryIndex::MemoryBytes()); }

}  // namespace

bool ReaderWorkspace::Reserve(std::uint16_t pageWidth) noexcept {
  if (Reserved() || pageWidth == 0) {
    return false;
  }
  const auto first = std::max(DecoderBytes(pageWidth), kImportFirst + kPathSpace);
  const auto second = std::max(LayoutBytes() + Room<std::uint32_t>(draw::Scaler::SumsFor(pageWidth)) +
                                   PagePictures::kGatherBytes + (alignof(std::uint32_t) - 1) + pageWidth + CheckBytes(),
                               kImportSecond);
  std::unique_ptr<std::byte[]> primary(new (std::nothrow) std::byte[first]);
  if (!primary) {
    return false;
  }
  std::unique_ptr<std::byte[]> secondary(new (std::nothrow) std::byte[second]);
  if (!secondary) {
    return false;
  }
  std::unique_ptr<std::byte[]> small(new (std::nothrow) std::byte[kAuxiliary]);
  if (!small) {
    return false;
  }
  small_ = std::move(small);
  auxiliary_.memory_ = {small_.get(), kAuxiliary};
  primary_ = std::move(primary);
  secondary_ = std::move(secondary);
  primaryBytes_ = first;
  secondaryBytes_ = second;
  return SwitchTo(Use::kPages);
}

bool ReaderWorkspace::Unreserve() noexcept {
  if (!Empty()) {
    return false;
  }
  split_ = false;
  scratch_.memory_ = {};
  first_.memory_ = {};
  second_.memory_ = {};
  pictureBuffers_.memory_ = {};
  check_.memory_ = {};
  paths_.memory_ = {};
  auxiliary_.memory_ = {};
  small_.reset();
  primary_.reset();
  secondary_.reset();
  primaryBytes_ = 0;
  secondaryBytes_ = 0;
  return true;
}

bool ReaderWorkspace::SwitchTo(Use use) noexcept {
  if (!Reserved() || !Empty()) {
    return false;
  }
  const std::span<std::byte> primary(primary_.get(), primaryBytes_);
  const std::span<std::byte> secondary(secondary_.get(), secondaryBytes_);
  const auto split = use == Use::kPages ? primaryBytes_ : kImportFirst;
  const auto tail = use == Use::kPages ? CheckBytes() : 0;
  split_ = false;
  scratch_.memory_ = {};
  first_.memory_ = primary.first(split);
  paths_.memory_ = primary.subspan(split);
  const auto layout = use == Use::kPages ? LayoutBytes() : secondaryBytes_;
  second_.memory_ = secondary.first(layout);
  pictureBuffers_.memory_ = secondary.subspan(layout, secondaryBytes_ - layout - tail);
  check_.memory_ = secondary.last(tail);
  return true;
}

bool ReaderWorkspace::PrepareDecoder() noexcept {
  // Before the first picture the glyph source may need all of Primary.
  if (!Scratch().Empty() || first_.memory_.empty() || !paths_.memory_.empty()) {
    return false;
  }
  if (!split_) {
    scratch_.memory_ = first_.memory_.first(kScratch);
    first_.memory_ = first_.memory_.subspan(kScratch);
    split_ = true;
  }
  return true;
}

}  // namespace bn::reader
