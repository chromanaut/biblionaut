#pragma once

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "books/epub_cover.h"
#include "books/library_index.h"
#include "books/listed_book.h"
#include "books/page_pictures.h"
#include "core/clock.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "epub/bundle.h"
#include "library/library_cover.h"
#include "ui/row_picture.h"

namespace bn::reader {

// Makes the covers for the rows of a page of the library, one after another
// from the first row, each with LibraryCover. It finds a cover through the
// book's bundle or its record in the library's index. docs/library-cover.md
// explains the design.
//
// Call Use(), and UseOpen() if a book is open. For each page, call Begin(), and
// then Step() until it returns false. If the library reads a book's title
// meanwhile, call AddRow().
//
// While Working(), it uses the memory of PagePictures, as LibraryCover does,
// and a little heap memory for the bundles of other books. It frees both at the
// end of the page and in Stop(). It calls PagePictures::Book() for each book,
// and NoBook() at the end, so the viewer must call Book() again when it returns
// to a book.
//
// Used by one task at a time.
class LibraryCovers final {
 public:
  static constexpr std::size_t kMostRows = LibraryIndex::kMostRows;
  // The part of the memory for covers in which this class opens the bundles of
  // other books: a page for the bundle and a sector for its file. One sector is
  // enough because, once a bundle is open, this class reads only the records of
  // pictures, which are small.
  static constexpr std::size_t kBundleBytes = epub::kBundlePageBytes + epub::kBundleSectorBytes;

  // A page of the library.
  struct Page {
    std::span<const ListedBook> books;  // These must stay unchanged until the next Begin() or Stop().
    std::span<const BookRow> rows;
    LibraryIndex* index = nullptr;     // If this is null, only books with a bundle have covers.
    bool openFirst = false;            // Whether the first book is the open one.
    ui::RowPictureSize openRoom = {};  // The space for a cover in the open book's row.
    ui::RowPictureSize room = {};      // The space for a cover in each other row.
  };

  LibraryCovers(core::Storage& storage, core::Clock& clock, core::TraceStream& stream) noexcept;
  LibraryCovers(const LibraryCovers&) = delete;
  LibraryCovers& operator=(const LibraryCovers&) = delete;
  ~LibraryCovers();

  // Sets the object that makes the covers, and the memory for their bitmaps.
  // Both must stay valid until Forget(). If `bytes` is not larger than
  // kBundleBytes, this class cannot open bundles, so only the book from
  // UseOpen() and books with a cover in the index have covers.
  void Use(PagePictures& pictures, std::span<std::uint8_t> bytes) noexcept;
  // Sets the bundle and the EPUB's path of the open book. `bundle` must stay
  // open until Forget(). Without this call, this class opens that book's bundle
  // itself, as after a start in the library.
  void UseOpen(epub::Bundle& bundle, std::string_view epubPath);
  // Stops, and discards the covers, the pictures, and the open book.
  void Forget() noexcept;
  std::span<const std::uint8_t> Bytes() const noexcept { return bytes_; }

  // Begins the covers of the first kMostRows rows of `page`. They overwrite the
  // covers of the last page.
  void Begin(const Page& page) noexcept;
  // Updates the row at `row` after LibraryIndex::Add(). If the book may have a
  // cover, this class makes that cover too.
  void AddRow(std::size_t row, const BookRow& known) noexcept;
  // Does one step: reads a record of the index, opens a file, does one step of
  // opening a bundle, or does one step of LibraryCover. Returns false at the
  // end of the page.
  [[nodiscard]] bool Step() noexcept;
  bool Working() const noexcept { return stage_ != Stage::kIdle; }
  bool WaitingForJob() const noexcept { return stage_ == Stage::kCover && pictures_->WaitingForJob(); }
  bool JobWillWake() const noexcept { return stage_ == Stage::kCover && pictures_->JobWillWake(); }
  // Returns whether this class is still finding out whether the open book has a
  // cover, which determines the layout of that book's row. This comes before
  // any other work, and does not use the memory that TitleReader needs.
  bool Searching() const noexcept {
    return Working() && AtOpenBook() && (stage_ != Stage::kCover || cover_.Searching());
  }
  // Stops making covers. The finished covers stay valid.
  void Stop() noexcept;
  // Returns whether this class holds heap memory for the bundles of other
  // books.
  bool HoldsMemory() const noexcept { return other_ != nullptr; }

  // Returns the picture for the row at `row` of the page:
  // - the cover, once it is ready;
  // - an empty frame until then, or if the cover failed;
  // - a blank space if the book has no cover but another row may have one, so that
  //   the text of the rows lines up;
  // - nothing if no row except the open book's may have a cover.
  // For the open book, it returns nothing until the search has found a cover.
  std::optional<ui::RowPicture> Picture(std::size_t row) const noexcept;

 private:
  enum class Stage : std::uint8_t {
    kIdle,
    kRecord,   // Next: read the location of the cover from the index.
    kOpen,     // Next: open the bundle's file.
    kOpening,  // Opening the bundle.
    kCover,    // Making the cover.
  };
  // A bundle that this class opened itself.
  struct OtherBook;

  bool AtOpenBook() const noexcept { return openFirst_ && row_ == 0; }
  // Returns the size of the space for a cover in the row at `row_`.
  ui::RowPictureSize RowRoom() const noexcept { return AtOpenBook() ? openSize_ : size_; }
  // Marks the row's cover as due if its book may have one. The first such row
  // also sets a blank space for a cover in every row except the open book's.
  void Expect(std::size_t row, const BookRow& known) noexcept;
  void BeginLog() noexcept;
  // Begins the first cover that is due. If no cover is due, ends the work and
  // returns false.
  bool BeginRow() noexcept;
  // Begins a cover. `source` is the book's bundle or its EpubCover.
  template <typename Source>
  void BeginCover(Source& source, std::string_view epubPath, ui::RowPictureSize room) noexcept;
  // Begins to open the bundle of the book at `row_`. Returns false if it
  // cannot.
  bool OpenBundle() noexcept;
  // Continues with the index record of the book at `row_`, because the book's
  // bundle provided no cover. Ends the row if the record has no cover, or if
  // LibraryCovers has used the record already. Returns false once the page is
  // done.
  bool TryRecord() noexcept;
  // Ends the row at `row_` with `picture`, closes its book, and begins the next
  // cover. Returns false once the page is done.
  bool EndRow(std::optional<ui::RowPicture> picture) noexcept;
  // Returns the picture for the row at `row_` if its book has no cover.
  std::optional<ui::RowPicture> NoCover() const noexcept;
  void CloseBook() noexcept;
  void LogFailure(std::string_view why) noexcept;
  void LogEnd() noexcept;

  core::Storage& storage_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  PagePictures* pictures_ = nullptr;
  std::span<std::uint8_t> bytes_;
  std::span<std::uint8_t> room_;    // The part of bytes_ for covers.
  std::span<std::uint8_t> bundle_;  // The part of bytes_ for another book's bundle, or empty.
  std::uint32_t used_ = 0;          // How many bytes of room_ the page's covers use.
  epub::Bundle* openBundle_ = nullptr;
  std::string openPath_;
  std::unique_ptr<OtherBook> other_;
  // The location of the row's cover in its EPUB, from the index record.
  EpubCover recorded_;
  LibraryCover cover_;

  std::span<const ListedBook> books_;
  LibraryIndex* index_ = nullptr;
  std::array<std::optional<ui::RowPicture>, kMostRows> rows_{};
  std::bitset<kMostRows> due_;       // Rows whose covers are still to be made.
  std::bitset<kMostRows> inRecord_;  // Rows whose covers come from the index.
  std::size_t count_ = 0;
  std::size_t row_ = 0;  // The row of the current cover.
  bool openFirst_ = false;
  ui::RowPictureSize openSize_;  // The space for a cover in the open book's row.
  ui::RowPictureSize size_;      // The space for a cover in each other row.
  Stage stage_ = Stage::kIdle;
  // The figures for the log: when the page's covers began, and how each ended.
  std::uint64_t since_ = 0;
  std::uint8_t found_ = 0;
  std::uint8_t made_ = 0;
  std::uint8_t without_ = 0;
};

}  // namespace bn::reader
