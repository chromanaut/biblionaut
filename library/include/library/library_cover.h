#pragma once

#include <cstdint>
#include <optional>
#include <span>

#include "books/cover_search.h"
#include "books/epub_cover.h"
#include "books/page_pictures.h"
#include "epub/bundle.h"
#include "ui/row_picture.h"

namespace bn::reader {

// Makes the cover of one book as a bitmap, at the size of its row in the
// library. LibraryCovers (library/library_covers.h) uses it for each row of a
// page. docs/library-cover.md explains the design.
//
// Call Use() and Begin(), and then Step() until it returns false. PagePictures
// finds the cover in the picture cache or makes it from the EPUB. It allocates
// memory for that, which this class frees when the cover ends and in Stop().
// TitleReader uses the same memory, so only one of the two can work at a time.
//
// Used by one task at a time.
class LibraryCover final {
 public:
  // Sets the book. `bundle` must be open, and the caller must already have
  // passed the same book to `pictures` (PagePictures::Book()). Step() writes
  // the cover's bitmap to `bytes`. All three must stay valid until Forget().
  void Use(epub::Bundle& bundle, PagePictures& pictures, std::span<std::uint8_t> bytes) noexcept;
  // The same for a book without a bundle. `cover` is the location of its cover.
  void Use(const EpubCover& cover, PagePictures& pictures, std::span<std::uint8_t> bytes) noexcept;
  // Stops, and discards the cover and the book.
  void Forget() noexcept;
  std::span<const std::uint8_t> Bytes() const noexcept { return bytes_; }

  // Returns whether Use() has set a book whose cover Begin() has not begun.
  bool Due() const noexcept { return pictures_ != nullptr && stage_ == Stage::kDue; }
  // Begins the cover, as large as fits in `room`. Call this only while Due().
  void Begin(ui::RowPictureSize room) noexcept;
  // Does one step of the CoverSearch or of PagePictures. Returns false once the
  // cover is ready, has failed, or turns out not to exist.
  [[nodiscard]] bool Step() noexcept;
  // Returns whether the cover has begun and not ended.
  bool Working() const noexcept { return stage_ == Stage::kSearch || Making(); }
  // Returns whether this class is still looking for the cover in the bundle.
  // During the search, it uses no memory of PagePictures.
  bool Searching() const noexcept { return stage_ == Stage::kSearch; }
  // Stops a cover that has not ended. It is then Due() again.
  void Stop() noexcept;

  // Returns the picture for the book's row:
  // - the cover, once it is ready;
  // - an empty frame while PagePictures makes the cover, or if the cover failed;
  // - nothing until the search ends, or if the book has no cover that the
  //   library can show.
  std::optional<ui::RowPicture> Picture() const noexcept;
  // Returns the size of the cover, or an empty size if it is not ready.
  ui::RowPictureSize Size() const noexcept { return stage_ == Stage::kReady ? size_ : ui::RowPictureSize{}; }
  // Returns whether PagePictures made the cover from the EPUB, because the
  // cache did not have it.
  bool Made() const noexcept { return made_; }
  // Returns the reason if the cover failed, and otherwise null.
  const char* Why() const noexcept { return why_; }

 private:
  enum class Stage : std::uint8_t {
    kDue,
    kSearch,  // Looking for the cover in the bundle's records.
    kFit,     // Finding the cover in the cache or making it. Its size is known only after this.
    kRead,    // Copying the cover from the cache to bytes_.
    kReady,
    kFailed,
    kNone,  // The book has no cover that the library can show.
  };
  bool Making() const noexcept { return stage_ == Stage::kFit || stage_ == Stage::kRead; }
  void Found(const epub::BundleFile& file, std::uint16_t number) noexcept;
  bool BeginFit() noexcept;
  bool BeginRead(ui::RowPictureSize size) noexcept;
  bool Fail(const char* why) noexcept;
  bool End(Stage stage) noexcept;

  // One of these is null, depending on which Use() the caller called.
  epub::Bundle* bundle_ = nullptr;
  const EpubCover* cover_ = nullptr;
  PagePictures* pictures_ = nullptr;
  std::span<std::uint8_t> bytes_;
  CoverSearch search_;
  std::uint16_t number_ = 0;                   // The cover's number among the book's pictures.
  std::uint32_t index_ = PagePictures::kNone;  // The cover's index in pictures_.
  ui::RowPictureSize room_;
  ui::RowPictureSize size_;
  const char* why_ = nullptr;
  Stage stage_ = Stage::kDue;
  bool made_ = false;
};

}  // namespace bn::reader
