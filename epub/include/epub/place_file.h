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

// Where a book was left: a place in it, saved on the card in a file of the
// book's own, so that it can be opened there again.
//
// A place is kept in a form that a change to importing cannot move: the
// bundle is made again whenever importing changes, and the place is to
// outlive that. So it says which book it is of, as the bundle's header
// page has it (the EPUB's size, when it was written, and the checksum of
// its ZIP directory), and the text rules of the bundle it was saved from;
// the chapter, which is the document's place in the book's spine; and the
// block and so many characters into it, with where in the chapter's source
// document whatever began the block began. A bundle of the same book made
// under the same text rules has the same blocks, and the block is taken as
// it is. Under other rules it is found again by its source: the block that
// began there, so far into it; or, where none began there now, the first
// block after, from its start.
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
// Numbers are little-endian. Each slot is a sector of its own, so that
// writing one cannot touch the other, as a card rewrites whole sectors
// and one that is cut short may be left with anything in it. A place is
// saved over the slot that is not the newer, with the next number, and
// synced; reading takes the whole slot with the later number, the first
// where neither is later. Numbers count on past the last there is to 0,
// and a number is later than another if it is less than half the numbers
// on from it, so they never run out. So the
// power going while a place is saved loses that place and no other, and
// the file never has to be made again in another's place, which on a card
// is several steps (core/file_replacement.h).
//
// Whatever the bytes of a file are, reading it ends in a status, and a
// place it gives may name any chapter, block and characters: whoever uses
// one holds it to what the bundle has.

namespace bn::epub {

// How reading or saving a place ended.
enum class PlaceStatus : std::uint8_t {
  kOk = 0,
  kNone,         // Nothing is saved: there is no file, or neither of its slots is whole.
  kStoreFailed,  // Storage did not do what it was asked: StoreStatus() says how.
};

// The name of a status, for diagnostics: "ok", "none", "store failed".
const char* PlaceStatusName(PlaceStatus status) noexcept;

inline constexpr std::size_t kPlaceSlotBytes = 512;
// The version of the format this reads and writes.
inline constexpr std::uint16_t kPlaceFormat = 1;

// A place saved outside a bundle.
struct SavedPlace {
  // The book, as the header page of the bundle it was saved from has it.
  std::uint32_t epubBytes = 0;
  std::uint32_t epubModified = 0;
  std::uint32_t epubDirectoryChecksum = 0;
  std::uint16_t textRules = 0;
  // The chapter; its block, and so many characters into it; and where in
  // the chapter's source document whatever began the block began.
  std::uint32_t chapter = 0;
  std::uint32_t block = 0;
  std::uint32_t into = 0;
  std::uint32_t source = 0;

  bool operator==(const SavedPlace& other) const noexcept = default;
};

// Fills in the book a place is of, from its bundle's header page.
void PlaceTheBook(const BundleBook& book, SavedPlace& place) noexcept;
// Whether a place was saved from a bundle of the same book: one made from
// the same EPUB, under any text rules. The EPUB is the same if it is as
// long, and its ZIP directory has the same checksum; when it was last
// written is not looked at, since a bundle made on a computer has the
// computer's time for it and one made on a device the card's, and the same
// EPUB copied has another.
bool PlaceIsOf(const SavedPlace& place, const BundleBook& book) noexcept;

// A slot as it is in the file, and back. Reading one says false if it is
// not whole: its magic, its version or its checksum is not what it should
// be.
void StorePlaceSlot(const SavedPlace& place, std::uint32_t sequence,
                    std::span<std::uint8_t, kPlaceSlotBytes> out) noexcept;
[[nodiscard]] bool LoadPlaceSlot(std::span<const std::uint8_t, kPlaceSlotBytes> in, SavedPlace& place,
                                 std::uint32_t& sequence) noexcept;

// Where a saved place is in its chapter, once the chapter is open: a block
// and so many characters into it, the pager's terms (layout/chapter_pager.h).
// The block after the chapter's last is the chapter's end, with nothing
// from it on. The characters may be past the block's end, for whoever goes
// to the place to hold to the block's last.
struct PlaceInChapter {
  std::uint32_t block = 0;
  std::uint32_t into = 0;

  bool operator==(const PlaceInChapter& other) const noexcept = default;
};

// Under the text rules it was saved under, in a chapter of `blocks`
// blocks: its block, or the chapter's last where it names one past that.
PlaceInChapter PlaceUnderItsRules(const SavedPlace& place, std::uint32_t blocks) noexcept;
// Under other rules, from what looking for its source found
// (SegmentReader::FindSource(place.source)): the block that began there,
// so far into it; where the block found began before it, the block after
// that one, from its start, which may be the chapter's end; and where the
// chapter's first began after it, or nothing was found, the chapter's
// start.
PlaceInChapter PlaceFromSource(const SavedPlace& place, const SegmentPlace& found, std::uint32_t blocks) noexcept;

// The file of one book's place.
//
// Each call does all it is asked at once, and asks little of storage:
// reading opens the file, reads each slot that is there, a sector each,
// and closes it; saving does the same, then writes one sector, syncs once
// and closes it. Its memory is its own: a slot, and a small buffer for the
// file.
//
// Used by one task at a time.
class PlaceFile {
 public:
  explicit PlaceFile(core::Storage& storage) noexcept : storage_(storage) {}

  PlaceFile(const PlaceFile&) = delete;
  PlaceFile& operator=(const PlaceFile&) = delete;
  ~PlaceFile() = default;

  // The place saved at `path`, the newer of its slots that is whole; or why
  // there is none, kNone or kStoreFailed.
  [[nodiscard]] std::expected<SavedPlace, PlaceStatus> Read(std::string_view path) noexcept;
  // Saves `place` at `path`, which need not exist yet, though the directory
  // it is in has to: over the slot that is not the newer whole one, with
  // the next sequence number, and syncs. kOk once it is safely there.
  [[nodiscard]] PlaceStatus Write(std::string_view path, const SavedPlace& place) noexcept;

  // How storage failed, after kStoreFailed.
  core::StorageStatus StoreStatus() const noexcept { return storeStatus_; }

 private:
  // The newer of the slots that are whole: which it is, its place and its
  // number.
  struct NewerSlot {
    std::size_t slot = 0;
    SavedPlace place;
    std::uint32_t sequence = 0;
  };

  // Reads the slots of the open file: the newer whole one, or kNone where
  // neither is whole, or kStoreFailed.
  std::expected<NewerSlot, PlaceStatus> ReadSlots() noexcept;
  PlaceStatus Failed(core::StorageStatus status) noexcept;

  core::Storage& storage_;
  std::array<std::uint8_t, kPlaceSlotBytes> slot_{};
  // The file's own buffer: a slot is read whole, straight into slot_, so it
  // serves nothing and can be small.
  std::array<std::uint8_t, 64> buffer_{};
  core::BlockFile file_{buffer_};
  core::StorageStatus storeStatus_ = core::StorageStatus::kOk;
};

}  // namespace bn::epub
