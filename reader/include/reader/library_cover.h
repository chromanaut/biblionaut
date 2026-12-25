#pragma once

#include <cstdint>
#include <optional>
#include <span>

#include "epub/bundle.h"
#include "reader/cover_search.h"
#include "reader/page_pictures.h"
#include "reader/row_picture.h"

namespace bn::reader {

// Makes the open book's cover at the size that its row in the library shows
// (reader/library_screen.h), with the book viewer's pictures
// (reader/page_pictures.h), which know the book and which the viewer does not use
// while the library shows. The cover becomes one of the page's own pictures, so
// drawing the page again reads nothing from the card.
//
// The cover's size on the page follows from its file, which PagePictures must open
// the EPUB to read. So the library keeps that size in its index, and passes it to
// Begin() at the next visit. The cover then comes from the picture cache, and the
// EPUB stays closed. Where the cache has lost the cover, it is made again as at the
// first visit.
//
// Call Use(), then Begin() and Step() until it returns false. It borrows the
// memory that PagePictures reads and makes pictures in from the first Step() that
// needs it until the cover has ended, or Stop(). TitleReader works in the same
// memory, so the two take turns.
//
// Used by one task at a time.
class LibraryCover final {
 public:
  // The open book: its bundle, the pictures that know it (PagePictures::Book()),
  // and the bytes for the cover, which the panel places it from. All must outlast
  // their use here, until Forget(). Begins nothing yet.
  void Use(epub::Bundle& bundle, PagePictures& pictures, std::span<std::uint8_t> bytes) noexcept;
  // Gives up the cover, and forgets the book.
  void Forget() noexcept;
  std::span<const std::uint8_t> Bytes() const noexcept { return bytes_; }

  // Whether the book's cover has yet to be begun.
  bool Due() const noexcept { return pictures_ != nullptr && stage_ == Stage::kDue; }
  // Begins the cover, as large as fits in `room`. `known` is the size that it had
  // at an earlier visit, or empty. A size that does not fill `room` one way, such
  // as another device's, counts as unknown. Only while Due().
  void Begin(RowPictureSize room, RowPictureSize known) noexcept;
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
  std::optional<RowPicture> Picture() const noexcept;
  // The size of a cover that is ready, or empty.
  RowPictureSize Size() const noexcept { return stage_ == Stage::kReady ? size_ : RowPictureSize{}; }
  // Whether it was made from its file, and not found in the cache; and why a
  // cover could not be made, or null.
  bool Made() const noexcept { return made_; }
  const char* Why() const noexcept { return why_; }

 private:
  enum class Stage : std::uint8_t {
    kDue,
    kSearch,  // Looking for the cover among the book's pictures.
    kFit,     // Making it, or finding it in the cache, at a size not known before.
    kRead,    // Reading it into the bytes, at a known size.
    kReady,
    kFailed,
    kNone,  // The book has no cover, or one that is not a picture made of pixels.
  };
  bool Making() const noexcept { return stage_ == Stage::kFit || stage_ == Stage::kRead; }
  // Whether a picture of that size is as large as fits in the room.
  bool Fills(RowPictureSize size) const noexcept;
  void Found() noexcept;
  // Has the cover made from its file, or found in the cache once the file has
  // shown its size.
  bool BeginFit() noexcept;
  // Has the cover read into the bytes, `size` large.
  bool BeginRead(RowPictureSize size) noexcept;
  bool Fail(const char* why) noexcept;
  bool End(Stage stage) noexcept;

  epub::Bundle* bundle_ = nullptr;
  PagePictures* pictures_ = nullptr;
  std::span<std::uint8_t> bytes_;
  CoverSearch search_;
  std::uint16_t number_ = 0;  // The cover's, among the book's pictures.
  std::uint32_t index_ = PagePictures::kNone;
  RowPictureSize room_;
  RowPictureSize size_;
  const char* why_ = nullptr;
  Stage stage_ = Stage::kDue;
  bool made_ = false;
  bool fitted_ = false;  // BeginFit() has begun.
};

}  // namespace bn::reader
