#pragma once

#include <cstdint>
#include <optional>
#include <span>

#include "epub/bundle.h"
#include "reader/cover_search.h"
#include "reader/epub_cover.h"
#include "reader/page_pictures.h"
#include "ui/row_picture.h"

namespace bn::reader {

// Makes one book's cover at the size that its row in the library shows
// (reader/library_screen.h), with the book viewer's pictures
// (reader/page_pictures.h), which know the book and which the viewer does not use
// while the library shows. The cover becomes one of the page's own pictures, so
// drawing the page again reads nothing from the card. LibraryCovers
// (reader/library_covers.h) makes those of a whole page, one after another.
//
// PagePictures makes the cover from the EPUB at the first visit, and stores it in the
// picture cache. At a later visit it finds the cover there, and the EPUB stays
// closed. Where the cache has lost the cover, it is made again as at the first visit.
//
// Call Use(), then Begin() and Step() until it returns false. It borrows the
// memory that PagePictures reads and makes pictures in from the first Step() that
// needs it until the cover has ended, or Stop(). TitleReader works in the same
// memory, so the two take turns.
//
// Used by one task at a time.
class LibraryCover final {
 public:
  // The book: its open bundle, the pictures that know it (PagePictures::Book()),
  // and the bytes for the cover, which the panel places it from. All must outlast
  // their use here, until Forget(). Begins nothing yet.
  void Use(epub::Bundle& bundle, PagePictures& pictures, std::span<std::uint8_t> bytes) noexcept;
  // The same for a book without a bundle, whose cover is known.
  void Use(const EpubCover& cover, PagePictures& pictures, std::span<std::uint8_t> bytes) noexcept;
  // Gives up the cover, and forgets the book.
  void Forget() noexcept;
  std::span<const std::uint8_t> Bytes() const noexcept { return bytes_; }

  // Whether the book's cover has yet to be begun.
  bool Due() const noexcept { return pictures_ != nullptr && stage_ == Stage::kDue; }
  // Begins the cover, as large as fits in `room`. Only while Due().
  void Begin(ui::RowPictureSize room) noexcept;
  // Does one step: reads a few of the bundle's records, or does one step of
  // PagePictures. Returns false once the cover has ended.
  [[nodiscard]] bool Step() noexcept;
  // Whether it has begun, and has not ended.
  bool Working() const noexcept { return stage_ == Stage::kSearch || Making(); }
  // Whether it is still to find out whether the book has a cover that a row can
  // show, for which it reads a few of the bundle's records. After that it works in
  // the memory that titles are read in.
  bool Searching() const noexcept { return stage_ == Stage::kSearch; }
  // Gives up a cover that has not ended, which is then due again.
  void Stop() noexcept;

  // The cover for the book's row: the picture once it is ready, an empty frame
  // while it is being made or where it could not be, and nothing for a book
  // without a cover that a row can show.
  std::optional<ui::RowPicture> Picture() const noexcept;
  // The size of a cover that is ready, or empty.
  ui::RowPictureSize Size() const noexcept { return stage_ == Stage::kReady ? size_ : ui::RowPictureSize{}; }
  // Whether it was made from its file, and not found in the cache; and why a
  // cover could not be made, or null.
  bool Made() const noexcept { return made_; }
  const char* Why() const noexcept { return why_; }

 private:
  enum class Stage : std::uint8_t {
    kDue,
    kSearch,  // Looking for the cover among the book's pictures.
    kFit,     // Finding it in the cache, or making it, which tells its size.
    kRead,    // Reading it into the bytes.
    kReady,
    kFailed,
    kNone,  // The book has no cover, or one that is not a picture made of pixels.
  };
  bool Making() const noexcept { return stage_ == Stage::kFit || stage_ == Stage::kRead; }
  void Found(const epub::BundleFile& file, std::uint16_t number) noexcept;
  // Has the cover found in the cache, or made from its file.
  bool BeginFit() noexcept;
  // Has the cover read into the bytes, `size` large.
  bool BeginRead(ui::RowPictureSize size) noexcept;
  bool Fail(const char* why) noexcept;
  bool End(Stage stage) noexcept;

  // The book's bundle, or its cover where that is known.
  epub::Bundle* bundle_ = nullptr;
  const EpubCover* cover_ = nullptr;
  PagePictures* pictures_ = nullptr;
  std::span<std::uint8_t> bytes_;
  CoverSearch search_;
  std::uint16_t number_ = 0;  // The cover's, among the book's pictures.
  std::uint32_t index_ = PagePictures::kNone;
  ui::RowPictureSize room_;
  ui::RowPictureSize size_;
  const char* why_ = nullptr;
  Stage stage_ = Stage::kDue;
  bool made_ = false;
};

}  // namespace bn::reader
