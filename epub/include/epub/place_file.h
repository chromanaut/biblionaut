#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

#include "core/slot_file.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "epub/segment.h"

// PlaceFile saves the place at which someone left a book, in a separate file on
// the card for each book. docs/place-file.md explains what a place records, and
// lists the fields of the file.
//
// A place stays valid when the viewer makes the book's bundle again. To find
// the place in the open chapter, call PlaceUnderItsRules() if the bundle has
// the text rules that the place records, and PlaceFromSource() otherwise.
//
// A place that PlaceFile reads may name a chapter, a block, or a number of
// characters that the bundle does not have. The caller must limit it to what
// the bundle holds.

namespace bn::epub {

// How reading or saving a place ended.
enum class PlaceStatus : std::uint8_t {
  kOk = 0,
  kNone,         // Nothing is saved: there is no file, or neither of its slots is whole.
  kStoreFailed,  // A storage operation failed. StoreStatus() returns the reason.
};

// Returns the name of a status, for diagnostics: "ok", "none", "store failed".
const char* PlaceStatusName(PlaceStatus status) noexcept;

inline constexpr std::size_t kPlaceSlotBytes = core::kSlotBytes;
// The only version of the format that this code reads. A change to it loses
// every saved place.
inline constexpr std::uint16_t kPlaceFormat = 1;
// The kind and the version that a slot of a place file begins with.
inline constexpr core::SlotKind kPlaceKind = {.magic = {'B', 'N', 'P', 'L'}, .version = kPlaceFormat};

// A place as the file holds it.
struct SavedPlace {
  // The book and the text rules, as the header page of the bundle recorded them
  // when the place was saved.
  std::uint32_t epubBytes = 0;
  std::uint32_t epubModified = 0;
  std::uint32_t epubDirectoryChecksum = 0;
  std::uint16_t textRules = 0;
  // The chapter, the block, the number of characters into the block, and the
  // position in the chapter's source document where the block began.
  std::uint32_t chapter = 0;
  std::uint32_t block = 0;
  std::uint32_t into = 0;
  std::uint32_t source = 0;

  bool operator==(const SavedPlace& other) const noexcept = default;
};

// Copies the book and the text rules from a bundle's header page to `place`.
void PlaceTheBook(const BundleBook& book, SavedPlace& place) noexcept;
// Returns whether a place and a bundle belong to the same EPUB: its size and
// the checksum of its ZIP directory match. The times at which the EPUB was last
// written may differ, and the text rules may differ.
bool PlaceIsOf(const SavedPlace& place, const BundleBook& book) noexcept;

// Convert a place to a slot of the file, and back. LoadPlaceSlot() returns
// false if the slot's magic, version, or checksum is wrong.
void StorePlaceSlot(const SavedPlace& place, std::uint32_t sequence,
                    std::span<std::uint8_t, kPlaceSlotBytes> out) noexcept;
[[nodiscard]] bool LoadPlaceSlot(std::span<const std::uint8_t, kPlaceSlotBytes> in, SavedPlace& place,
                                 std::uint32_t& sequence) noexcept;

// A place in an open chapter: a block, and a number of characters into it. If
// `block` is the number of blocks in the chapter, the place is the chapter's
// end. `into` may be past the block's end. The pager then uses the block's last
// line (layout/chapter_pager.h).
struct PlaceInChapter {
  std::uint32_t block = 0;
  std::uint32_t into = 0;

  bool operator==(const PlaceInChapter& other) const noexcept = default;
};

// Returns the place in a chapter of `blocks` blocks that was imported under the
// text rules that `place` records: the saved block, or the chapter's last block
// if the saved block is past it.
PlaceInChapter PlaceUnderItsRules(const SavedPlace& place, std::uint32_t blocks) noexcept;
// Returns the place in a chapter of `blocks` blocks that was imported under
// other text rules. `found` is the result of
// SegmentReader::FindSource(place.source). The place is:
// - in the block that began at the source position, if there is one;
// - otherwise at the start of the next block, or at the chapter's end;
// - at the chapter's start, if the first block began after the source position,
//   or if the search found nothing.
PlaceInChapter PlaceFromSource(const SavedPlace& place, const SegmentPlace& found, std::uint32_t blocks) noexcept;

// Reads and saves the place of one book at a time. Each call opens the file,
// does a few operations on storage, and closes the file. The object holds all
// the memory that it needs, about 1 KB.
//
// Used by one task at a time.
class PlaceFile {
 public:
  explicit PlaceFile(core::Storage& storage) noexcept : file_(storage, kPlaceKind) {}

  PlaceFile(const PlaceFile&) = delete;
  PlaceFile& operator=(const PlaceFile&) = delete;
  ~PlaceFile() = default;

  // Returns the last place saved at `path`. Fails with kNone or kStoreFailed.
  [[nodiscard]] std::expected<SavedPlace, PlaceStatus> Read(std::string_view path) noexcept;
  // Saves `place` at `path`, and syncs. Creates the file if it does not exist,
  // but not its directory. If this fails or the power fails, the file still
  // holds the previous place or the new one.
  [[nodiscard]] PlaceStatus Write(std::string_view path, const SavedPlace& place) noexcept;

  // Returns how storage failed, after kStoreFailed.
  core::StorageStatus StoreStatus() const noexcept { return file_.StoreStatus(); }

 private:
  std::array<std::uint8_t, kPlaceSlotBytes> slot_{};
  core::SlotFile file_;
};

}  // namespace bn::epub
