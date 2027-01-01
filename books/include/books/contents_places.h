#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "books/pagination_key.h"
#include "core/block_file.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "layout/chapter_lines.h"

namespace bn::reader {

class BookShelf;

// Saves where the entries of a book's table of contents are in its chapters,
// and how many pages begin before an entry (its rank), in a file beside the
// bundle. docs/contents-places.md describes the file. Everything in it is a
// hint: if the file cannot be read, the functions return nothing.
//
// Call More() to choose an entry, and then the other functions for that entry.
// The constructor opens the file, which stays open until the object is
// destroyed.
//
// Used by one task.
class ContentsPlaces {
 public:
  // `shelf` names the file. With `update`, the object can write, and creates
  // the file if it does not exist.
  ContentsPlaces(core::Storage& storage, const BookShelf& shelf, bool update) noexcept;
  // Chooses the entry with this number in the order of the contents. Returns
  // true if the caller must call it again: each call writes at most one sector,
  // to save the previous group or to extend the file. Without `update`, the
  // first call returns false. When this returns false, the entry may still have
  // no row, because the file is too short or the card failed. The other
  // functions then find and change nothing.
  bool More(std::size_t index) noexcept;
  // Writes the changes to the last group. Call it after the last Keep() or
  // KeepRank(), because the destructor does not write them.
  void Flush() noexcept;
  // Returns the key that identifies `document`, whose record is `record`, in
  // this state of the book.
  static std::uint32_t Key(const epub::Bundle& bundle, std::size_t document,
                           const epub::BundleChapter& record) noexcept;
  // Returns the entry's place, if the file has one for this key that is within
  // the chapter's `blocks`.
  std::optional<layout::ChapterPlace> Place(std::uint32_t key, std::uint32_t blocks) const noexcept;
  // Sets the entry's place, and removes its rank.
  void Keep(std::uint32_t key, layout::ChapterPlace place) noexcept;
  // Returns the entry's rank, if the file has one for this place, key, and page
  // count.
  std::optional<std::size_t> Rank(layout::ChapterPlace place, PaginationKey key, std::size_t pages) const noexcept;
  // Sets the entry's rank, if `place` is the entry's place.
  void KeepRank(layout::ChapterPlace place, PaginationKey key, std::size_t pages, std::size_t rank) noexcept;

 private:
  core::BlockFile file_{{}};
  std::array<std::uint8_t, core::kSlotBytes> bytes_{};
  std::uint32_t group_ = UINT32_MAX;  // The group whose sector bytes_ holds.
  std::size_t at_ = 0;                // The offset of the entry's row in bytes_, or 0 if it has none.
  bool update_ = false;
  bool dirty_ = false;  // Whether bytes_ has changes that are not written.
};

}  // namespace bn::reader
