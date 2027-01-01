#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "draw/font.h"
#include "draw/glyph_store.h"
#include "draw/page_ink.h"

namespace bn::fonts {

// The sizes and the limits of the book viewer's caches for the built-in
// TrueType files. The defaults are for a device without PSRAM, and ForPsram()
// chooses more for a device with it (docs/fonts.md, Caches of glyphs and
// measurements).
struct FontBudget {
  // Two limits that apply only without PSRAM: the placements of a page, and the
  // bytes in the tables of all the measured faces together.
  static constexpr std::size_t kSmallReaderPlacements = 2048;
  static constexpr std::size_t kSmallTableBytes = 3904;

  std::size_t pictureBytes = 12288;  // For handles, entries, and bitmaps.
  std::uint16_t pageHandles = 128;
  // The bitmaps that the cache can keep. On a 32-bit device, entries of the
  // previous page can stay while the next page uses all of its handles.
  std::uint16_t residents = sizeof(void*) == 4 ? 144 : 128;
  std::uint16_t metricSlots = 3;  // The faces that stay measured.
  std::uint16_t selection = 40;   // The most glyphs in each of these faces.

  // The most plans that stay mapped. A plan uses two of the 32 mappings of the
  // device's pool (hw/esp32/flash_mapping.h). The rest are for the raster
  // image, the outlines, and font files that the worker maps temporarily.
  static constexpr std::size_t kMostPlans = 10;
  std::size_t Plans() const noexcept { return metricSlots < kMostPlans ? metricSlots : kMostPlans; }

  // Returns the number of index sectors to keep from the card's glyph file,
  // which is none without PSRAM (CardGlyphs::IndexCache).
  std::size_t CardIndexPages() const noexcept { return metricSlots == 3 ? 0 : 2U * metricSlots; }

  static constexpr std::size_t kLargestProfile = 16777216;
  // Returns the budget for a device with `bytes` of PSRAM.
  static constexpr FontBudget ForPsram(std::size_t bytes) noexcept {
    constexpr std::size_t kMiB = 1048576;
    if (bytes >= kLargestProfile) {
      return {2 * kMiB, 3072, 8192, 32, 64};
    }
    if (bytes >= 8 * kMiB) {
      return {kMiB, 2048, 4096, 24, 64};
    }
    if (bytes >= 4 * kMiB) {
      return {kMiB / 2, 1024, 2048, 16, 64};
    }
    if (bytes >= 2 * kMiB) {
      return {kMiB / 4, 512, 1024, 8, 64};
    }
    return {};
  }
};

// Keeps glyph bitmaps in RAM between pages, for PageGlyphs
// (fonts/runtime_face.h), which is its only user.
//
// An entry that the page shown needs is pinned, and has a handle. When the page
// ends, its entries join a list in the order of their use, and the cache evicts
// the oldest when it needs space. A bitmap in the cache never moves while its
// entry exists.
//
// If a page needs more entries or bitmaps than fit in the cache, PageGlyphs
// puts them in the unused end of the placement list (draw/page_ink.h). They
// stay there only until the page ends.
class GlyphCache {
  friend class PageGlyphs;
  using Index = std::uint16_t;
  static constexpr Index kNone = UINT16_MAX;
  struct Entry {
    const std::uint8_t* data = nullptr;
    std::array<std::uint8_t, draw::StoredGlyph::kHeadBytes> head{};
    std::uint32_t font = 0;
    std::uint32_t glyph = 0;
    std::uint16_t pixels = 0;
    draw::FaceRole role = draw::FaceRole::kSerif;
    std::uint8_t style : 2 = 0;
    bool needed : 1 = false;
    bool ram : 1 = false;       // Whether `data` is in this cache's own blocks.
    bool borrowed : 1 = false;  // Whether `data` is in the placement list.
    bool checked : 1 = false;
    bool pending : 1 = false;
    bool reused : 1 = false;
    Index handle = kNone;
    Index chain = kNone;
    Index older = kNone;
    Index newer = kNone;
    std::size_t Length() const noexcept { return draw::PictureBytes(head[2], head[3]); }
    std::span<const std::uint8_t> Picture() const noexcept { return {data, data ? Length() : 0}; }
    draw::GlyphKey Key() const noexcept;
    // Points `data` at the bitmap in the glyph store. Returns false if the
    // store does not have it with these measurements.
    bool Find(draw::GlyphStore& store) noexcept;
  };

  static_assert(sizeof(void*) != 4 || sizeof(Entry) <= 32);

  // The entries of a page beyond pageHandles, in blocks from the placement
  // list. Lookup() finds them too. Their indices follow those of `entries_`.
  static constexpr std::size_t kBlockEntries = 16;
  using Block = std::array<Entry, kBlockEntries>;
  struct Extra {
    // The first block is part of this struct, so one allocation is enough for
    // the first entries. If it fails, the bitmaps can use all of the space.
    Block first{};
    std::array<Block*, 32> blocks{};
    Entry& At(std::size_t i) const noexcept { return (*blocks[i / kBlockEntries])[i % kBlockEntries]; }
  };
  Extra* extra_ = nullptr;
  Index PinExtra(const Entry& key, Index handle, std::size_t offset, draw::PageInk& spare) noexcept;
  Index ExtraIndex(std::size_t offset) const noexcept { return static_cast<Index>(entries_.size() + offset); }

  [[nodiscard]] bool Bind(std::span<std::uint8_t> storage, Index capacity) noexcept;
  Index Lookup(const Entry& key) const noexcept;
  // Returns the entry for `key`, pinned to the page, and creates it if needed.
  // An entry that is already pinned keeps its handle. Returns kNone if every
  // entry is pinned, or if `handle` is kNone and the page has no entry for
  // `key`.
  Index Pin(const Entry& key, Index handle) noexcept;
  // Ends a page that used `extra` entries or borrowed bitmaps. Keeps the glyphs
  // of the preferred role and size as the newest, so that the cache evicts them
  // last, and copies their borrowed bitmaps into the cache.
  void RetireCrowded(std::span<const Index> handles, std::size_t extra, draw::FaceRole preferredRole,
                     std::uint16_t preferredSize) noexcept;
  // Removes an entry and returns it, with its blocks still allocated.
  Entry Extract(Index index) noexcept;
  // Copies an entry of the placement list into the cache, and unpins it. This
  // evicts only unpinned entries.
  void Promote(Index index) noexcept;
  // Unpins an entry. Removes it if `retain` is false or its bitmap is not in
  // the cache's blocks.
  void Release(Index index, bool retain) noexcept;
  // Copies a bitmap into the cache's blocks, and evicts entries until it fits.
  // Returns false if it does not fit.
  [[nodiscard]] bool Copy(Entry& entry, std::span<const std::uint8_t> ink) noexcept;
  Entry& At(Index index) noexcept {
    return index < entries_.size() ? entries_[index] : extra_->At(index - entries_.size());
  }
  const Entry& At(Index index) const noexcept {
    return index < entries_.size() ? entries_[index] : extra_->At(index - entries_.size());
  }
  std::size_t Count() const noexcept { return count_; }
  std::size_t Bytes() const noexcept { return used_; }

  std::size_t Bucket(const Entry& entry) const noexcept;
  void Unlink(Index index) noexcept;
  void Remove(Index index) noexcept;
  void Evict() noexcept;
  // The bitmaps are in blocks of kBlock bytes, and map_ has a bit for each.
  // FindRun() returns the first of `blocks` free blocks in a row, or SIZE_MAX.
  static constexpr std::size_t kBlock = 8;
  std::size_t FindRun(std::size_t blocks, std::size_t start, std::size_t end) const noexcept;
  void Mark(std::size_t start, std::size_t blocks, bool taken) noexcept;
  std::span<Entry> entries_;
  std::span<Index> buckets_;
  std::span<std::uint8_t> ink_;
  std::span<std::uint8_t> map_;
  std::size_t hint_ = 0;
  std::size_t used_ = 0;
  std::size_t freeBlocks_ = 0;
  Index count_ = 0;
  Index free_ = kNone;
  Index oldest_ = kNone;
  Index newest_ = kNone;
};

}  // namespace bn::fonts
