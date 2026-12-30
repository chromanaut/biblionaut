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

// Makes the covers for the rows of a page of the library
// (library/library_screen.h), one book after another from the first row on, each
// with LibraryCover.
//
// A book that has been opened has a bundle, which records which of its pictures is
// the cover. The open book's bundle is open already (UseOpen()), unless the device has
// just started in the library. LibraryCovers opens each other bundle for as long as it
// makes that book's cover. LibraryCovers cannot use a bundle that has another version
// of the format, or that was made from an EPUB of another size than the one on the
// card.
//
// A book that has never been opened has no bundle. The library's index records
// where its cover is, once the library has read its title (LibraryIndex::Add()),
// and AddRow() then has its cover made too. The index can also have the cover of a
// book that has been opened, where the library has read its title again since:
// LibraryCovers makes the cover from that record where the bundle has none, or
// cannot be used. Without such a record, the book shows no cover.
//
// The covers of the page are in the bytes that the book viewer keeps for a page's
// own pictures, one after another. The next page's covers take their place. A page
// that comes again finds its covers in each book's file of pictures
// (draw/picture_cache.h).
//
// PagePictures knows one book at a time, so LibraryCovers gives it each book in
// turn, and leaves it with none. The viewer gives it the open book again when it
// resumes.
//
// Call Use(), and UseOpen() where a book's bundle is open. Then for each page call Begin(),
// and Step() until it returns false. Between Step() calls it holds the memory that
// PagePictures reads and makes pictures in, as LibraryCover does, and less than 1 KB
// of the heap for the other books' bundles. It returns both at the end of the page's
// covers, or at Stop(). It opens those bundles in the last kBundleBytes of the
// covers' bytes: while the library shows, the largest block of an X4's heap has
// hardly more than that.
//
// Used by one task at a time.
class LibraryCovers final {
 public:
  static constexpr std::size_t kMostRows = LibraryIndex::kMostRows;
  // What the bundle of another book takes of the bytes for the covers: its page, and
  // a sector for its file. After it is opened, only the pictures' records are read,
  // of which one sector holds 21.
  static constexpr std::size_t kBundleBytes = epub::kBundlePageBytes + epub::kBundleSectorBytes;

  // A page of the library: its books, which must stay as they are until the next
  // Begin() or Stop(); what is known of each; the index that knows it, or null, and
  // then no book that has never been opened has a cover; whether the first is the
  // open book; and the room for a picture in the open book's row and in each other
  // row.
  struct Page {
    std::span<const ListedBook> books;
    std::span<const BookRow> rows;
    LibraryIndex* index = nullptr;
    bool openFirst = false;
    ui::RowPictureSize openRoom = {};
    ui::RowPictureSize room = {};
  };

  LibraryCovers(core::Storage& storage, core::Clock& clock, core::TraceStream& stream) noexcept;
  LibraryCovers(const LibraryCovers&) = delete;
  LibraryCovers& operator=(const LibraryCovers&) = delete;
  ~LibraryCovers();

  // The pictures that make the covers, and the bytes for them, which the panel
  // places them from. Both must outlast their use here, until Forget(). With no more
  // than kBundleBytes, only the open book has a cover.
  void Use(PagePictures& pictures, std::span<std::uint8_t> bytes) noexcept;
  // The open book: its bundle, which must stay open until Forget(), and the path of
  // its EPUB. Without this, LibraryCovers opens the bundle of the page's open book
  // itself, as it does for the others.
  void UseOpen(epub::Bundle& bundle, std::string_view epubPath);
  // Gives up the covers, and forgets the pictures and the open book.
  void Forget() noexcept;
  std::span<const std::uint8_t> Bytes() const noexcept { return bytes_; }

  // Begins the covers of `page`, the first kMostRows rows at most, in place of
  // those of the last page.
  void Begin(const Page& page) noexcept;
  // The index has learned `known` of the book in the row at `row` since Begin().
  // If the row now says that it has a cover, LibraryCovers makes that one too.
  void AddRow(std::size_t row, const BookRow& known) noexcept;
  // Does one step: reads a record of the index, opens a file, does one step of
  // opening a bundle, or does one step of LibraryCover. Returns false once the page
  // has every cover that it can have.
  [[nodiscard]] bool Step() noexcept;
  bool Working() const noexcept { return stage_ != Stage::kIdle; }
  bool WaitingForJob() const noexcept { return stage_ == Stage::kCover && pictures_->WaitingForJob(); }
  bool JobWillWake() const noexcept { return stage_ == Stage::kCover && pictures_->JobWillWake(); }
  // Whether it is still to find out whether the open book has a cover, and so
  // whether that book's row has room for one. It comes first, and needs none of the
  // memory that titles are read in.
  bool Searching() const noexcept {
    return Working() && AtOpenBook() && (stage_ != Stage::kCover || cover_.Searching());
  }
  // Gives up the covers that have not been made. Those that are ready stay.
  void Stop() noexcept;
  // Whether it holds the heap memory for the other books' bundles.
  bool HoldsMemory() const noexcept { return other_ != nullptr; }

  // What the row at `row` on the page has for a picture:
  // - its cover, once it is ready;
  // - an empty frame until then, and where the cover could not be made;
  // - for a book without a cover, only the room for one, so that the text of each
  //   row begins in the same place;
  // - nothing where no book of the page may have a cover, but for the open book.
  // The open book's row, which has a heading of its own, has no room for a cover
  // until the book is known to have one.
  std::optional<ui::RowPicture> Picture(std::size_t row) const noexcept;

 private:
  enum class Stage : std::uint8_t {
    kIdle,
    kRecord,   // Next: read where the cover is from the index's record.
    kOpen,     // Next: open the bundle's file.
    kOpening,  // Opening the bundle.
    kCover,    // Making the cover.
  };
  // The bundle of a book that is not the open one.
  struct OtherBook;

  bool AtOpenBook() const noexcept { return openFirst_ && row_ == 0; }
  // The room for a picture in the row at `row_`.
  ui::RowPictureSize RowRoom() const noexcept { return AtOpenBook() ? openSize_ : size_; }
  // Has the row's cover made, if what is known of its book says that it may have
  // one. The first such row gives every other row but the open book's its room.
  void Expect(std::size_t row, const BookRow& known) noexcept;
  void BeginLog() noexcept;
  // Begins the first cover of the page that is due. Returns false where there is
  // none, and ends the work.
  bool BeginRow() noexcept;
  // Begins the cover of the book that `source` is the bundle or the cover of.
  template <typename Source>
  void BeginCover(Source& source, std::string_view epubPath, ui::RowPictureSize room) noexcept;
  // Opens the bundle's file of the book at `row_`. Returns false if it cannot.
  bool OpenBundle() noexcept;
  // The book at `row_` has no cover in its bundle, or no bundle that can be used:
  // turns to the index's record of it, once, if that has one, or ends the row.
  bool TryRecord() noexcept;
  // Ends the row at `row_` with `picture`, closes its book, and begins the next.
  bool EndRow(std::optional<ui::RowPicture> picture) noexcept;
  // The row's book has no cover, or its row cannot show it.
  std::optional<ui::RowPicture> NoCover() const noexcept;
  void CloseBook() noexcept;
  void LogFailure(std::string_view why) noexcept;
  void LogEnd() noexcept;

  core::Storage& storage_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  PagePictures* pictures_ = nullptr;
  std::span<std::uint8_t> bytes_;
  std::span<std::uint8_t> room_;    // Those of them for covers.
  std::span<std::uint8_t> bundle_;  // Those for another book's bundle, or none.
  std::uint32_t used_ = 0;          // How many the page's covers take.
  epub::Bundle* openBundle_ = nullptr;
  std::string openPath_;
  std::unique_ptr<OtherBook> other_;
  // Where the cover of the row's book is, from the index's record.
  EpubCover recorded_;
  LibraryCover cover_;

  std::span<const ListedBook> books_;
  LibraryIndex* index_ = nullptr;
  std::array<std::optional<ui::RowPicture>, kMostRows> rows_{};
  std::bitset<kMostRows> due_;       // The rows whose covers are to be made,
  std::bitset<kMostRows> inRecord_;  // and those of them made from the index's record, not from a bundle.
  std::size_t count_ = 0;
  std::size_t row_ = 0;  // Whose cover comes next, or is being made.
  bool openFirst_ = false;
  ui::RowPictureSize openSize_;  // The room for a picture in the open book's row,
  ui::RowPictureSize size_;      // and in each other row.
  Stage stage_ = Stage::kIdle;
  // For the log: when the page's covers began, and how each of them ended.
  std::uint64_t since_ = 0;
  std::uint8_t found_ = 0;
  std::uint8_t made_ = 0;
  std::uint8_t without_ = 0;
};

}  // namespace bn::reader
