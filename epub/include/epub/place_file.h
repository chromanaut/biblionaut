#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "epub/segment.h"

// Where a book was left: a place in the book, which PlaceFile saves on the
// card in a file that belongs to that book, so that the book can be opened
// at that place again.
//
// PlaceFile saves a place in a form that a change to importing cannot
// move: a bundle is rebuilt whenever importing changes, and the place has
// to survive that. So a place records which book it belongs to, as the
// bundle's header page records it (the EPUB's size, when it was written,
// and the checksum of its ZIP directory), and the text rules of the bundle
// it was saved from. It also records the chapter, which is the document's
// index in the book's spine; the block and a number of characters into
// it; and the position in the chapter's source document of whatever began
// the block. A bundle of the same book built under the same text rules has
// the same blocks, so the saved block still applies unchanged. Under other
// rules, the source position locates the place again: the block that began
// there, the same number of characters into it; or, where no block begins
// there now, the first block after that position, from its start.
//
// The file is two slots of 512 bytes, written in turn:
//
//   0     4  "BNPL"
//   4     2  the version of the format
//   6     2  the text rules
//   8     4  a sequence number, one more with every place saved
//   12    4  the EPUB's size
//   16    4  when it was last written (core::FileInfo::modified)
//   20    4  the checksum of its ZIP directory
//   24    4  the chapter
//   28    4  the block
//   32    4  how many characters into it
//   36    4  where in the source document it began
//   40       zeros
//   508   4  a CRC-32 of the 508 bytes before (core/checksum.h)
//
// Numbers are little-endian. Each slot occupies its own sector, so that
// writing one cannot touch the other: a card rewrites whole sectors, and a
// sector whose write is cut short may be left holding anything. Saving a
// place writes it over the slot that is not the newer one, with the next
// sequence number, and syncs. Reading uses the whole slot with the later
// number, or the first slot where neither number is later. Sequence
// numbers wrap around from the largest value to 0, and one number is later
// than another if it is less than half the range of numbers ahead of it,
// so they never run out. So a power loss while a place is being saved
// loses that place and no other, and the file never has to be replaced by
// a new file, which on a card takes several steps (core/file_replacement.h).
//
// Whatever bytes a file holds, reading it ends in a status, and a place
// that it returns may name any chapter, block and character count: the
// code that uses the place must clamp it to what the bundle holds.

namespace bn::epub {

// How reading or saving a place ended.
enum class PlaceStatus : std::uint8_t {
  kOk = 0,
  kNone,         // Nothing is saved: there is no file, or neither of its slots is whole.
  kStoreFailed,  // A storage operation failed: StoreStatus() returns how.
};

// The name of a status, for diagnostics: "ok", "none", "store failed".
const char* PlaceStatusName(PlaceStatus status) noexcept;

inline constexpr std::size_t kPlaceSlotBytes = 512;
// The version of the format this reads and writes.
inline constexpr std::uint16_t kPlaceFormat = 1;

// A place saved outside a bundle.
struct SavedPlace {
  // The book, as the header page of the bundle that the place was saved
  // from records it.
  std::uint32_t epubBytes = 0;
  std::uint32_t epubModified = 0;
  std::uint32_t epubDirectoryChecksum = 0;
  std::uint16_t textRules = 0;
  // The chapter; the block, and the number of characters into it; and the
  // position in the chapter's source document of whatever began the block.
  std::uint32_t chapter = 0;
  std::uint32_t block = 0;
  std::uint32_t into = 0;
  std::uint32_t source = 0;

  bool operator==(const SavedPlace& other) const noexcept = default;
};

// Fills in which book a place belongs to, from its bundle's header page.
void PlaceTheBook(const BundleBook& book, SavedPlace& place) noexcept;
// Whether a place was saved from a bundle of the same book: one built from
// the same EPUB, under any text rules. The EPUB is the same if it has the
// same length and its ZIP directory has the same checksum. PlaceIsOf()
// does not compare when the EPUB was last written, since a bundle built on
// a computer records the computer's time for it, a bundle built on a
// device records the card's, and a copy of the same EPUB has a different
// time.
bool PlaceIsOf(const SavedPlace& place, const BundleBook& book) noexcept;

// Converts a place to a slot as the file holds it, and back.
// LoadPlaceSlot() returns false if the slot is not whole: its magic, its
// version or its checksum is wrong.
void StorePlaceSlot(const SavedPlace& place, std::uint32_t sequence,
                    std::span<std::uint8_t, kPlaceSlotBytes> out) noexcept;
[[nodiscard]] bool LoadPlaceSlot(std::span<const std::uint8_t, kPlaceSlotBytes> in, SavedPlace& place,
                                 std::uint32_t& sequence) noexcept;

// Where a saved place is in its chapter, once the chapter is open: a block
// and a number of characters into it, in the pager's terms
// (layout/chapter_pager.h). The block after the chapter's last block is
// the chapter's end, and nothing follows it. The characters may run past
// the block's end, and the code that goes to the place must clamp them to
// the block's last line.
struct PlaceInChapter {
  std::uint32_t block = 0;
  std::uint32_t into = 0;

  bool operator==(const PlaceInChapter& other) const noexcept = default;
};

// The place under the text rules it was saved under, in a chapter of
// `blocks` blocks: its saved block, or the chapter's last block where it
// names a block past that.
PlaceInChapter PlaceUnderItsRules(const SavedPlace& place, std::uint32_t blocks) noexcept;
// The place under other rules, from what a search for its source position
// found (SegmentReader::FindSource(place.source)): the block that began at
// that position, the same number of characters into it; where the block
// found began before that position, the block after it, from its start,
// which may be the chapter's end; and where the chapter's first block
// began after that position, or the search found nothing, the chapter's
// start.
PlaceInChapter PlaceFromSource(const SavedPlace& place, const SegmentPlace& found, std::uint32_t blocks) noexcept;

// The file of one book's place.
//
// Each call does all its work at once, with few operations on storage.
// Reading opens the file, reads each slot that the file holds, one sector
// each, and closes the file. Saving does the same, then writes one sector,
// syncs once and closes the file. Its memory is inside the object: a slot,
// and a small buffer for the file.
//
// Used by one task at a time.
class PlaceFile {
 public:
  explicit PlaceFile(core::Storage& storage) noexcept : storage_(storage) {}

  PlaceFile(const PlaceFile&) = delete;
  PlaceFile& operator=(const PlaceFile&) = delete;
  ~PlaceFile() = default;

  // The place saved at `path`, from the newer of its whole slots; or why
  // there is none, kNone or kStoreFailed.
  [[nodiscard]] std::expected<SavedPlace, PlaceStatus> Read(std::string_view path) noexcept;
  // Saves `place` at `path`, which need not exist yet, though its directory
  // must: writes it over the slot that is not the newer whole one, with the
  // next sequence number, and syncs. Returns kOk once the place is safely
  // on the card.
  [[nodiscard]] PlaceStatus Write(std::string_view path, const SavedPlace& place) noexcept;

  // How storage failed, after kStoreFailed.
  core::StorageStatus StoreStatus() const noexcept { return storeStatus_; }

 private:
  // The newer of the whole slots: which slot it is, its place and its
  // sequence number.
  struct NewerSlot {
    std::size_t slot = 0;
    SavedPlace place;
    std::uint32_t sequence = 0;
  };

  // Reads the slots of the open file. Returns the newer whole one, kNone
  // where neither is whole, or kStoreFailed.
  std::expected<NewerSlot, PlaceStatus> ReadSlots() noexcept;
  PlaceStatus Failed(core::StorageStatus status) noexcept;

  core::Storage& storage_;
  std::array<std::uint8_t, kPlaceSlotBytes> slot_{};
  // The file's own buffer: PlaceFile reads a slot whole, straight into
  // slot_, so the buffer serves no purpose and can be small.
  std::array<std::uint8_t, 64> buffer_{};
  core::BlockFile file_{buffer_};
  core::StorageStatus storeStatus_ = core::StorageStatus::kOk;
};

}  // namespace bn::epub
