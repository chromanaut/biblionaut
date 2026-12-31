#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "draw/font.h"
#include "draw/glyph_store.h"
#include "draw/page_ink.h"

namespace bn::fonts {

// One budget for the reader's runtime fonts. Picture bytes include
// page handles, the resident index and the ink. Metrics are separate.
struct FontBudget {
  // The interactive reader without PSRAM leaves 12 KiB for the library.
  static constexpr std::size_t kSmallReaderPlacements = 2048;
  static constexpr std::size_t kSmallTableBytes = 3904;

  std::size_t pictureBytes = 12288;
  std::uint16_t pageHandles = 128;
  // A 32-bit slot fits in 32 bytes. Keep one extra block of retired
  // entries while the next page assigns its first 128 handles.
  std::uint16_t residents = sizeof(void*) == 4 ? 144 : 128;
  std::uint16_t metricSlots = 3;
  std::uint16_t selection = 40;

  // Each retained plan uses two of the device's 32 mapping slots.
  // Leave at least twelve for installed faces, outlines and a temporary
  // file. Small readers also have a much smaller virtual address window.
  static constexpr std::size_t kMostPlans = 10;
  std::size_t Plans() const noexcept { return metricSlots < kMostPlans ? metricSlots : kMostPlans; }

  // Leave internal RAM alone on the small profile. The remaining
  // profiles keep 8, 16, 24 or 32 KiB of SD indexes plus sector tags.
  std::size_t CardIndexPages() const noexcept { return metricSlots == 3 ? 0 : 2U * metricSlots; }

  static constexpr std::size_t kLargestProfile = 16777216;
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

// One reader, one active page. A slot stays at a stable address.
// The page owns the order of its handles. The cache owns the hash
// chains, the list of unpinned slots and the backing storage.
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
    bool ram : 1 = false;       // Only blocks allocated by this cache.
    bool borrowed : 1 = false;  // The panel owns these bytes until Clear.
    bool checked : 1 = false;
    bool pending : 1 = false;
    bool reused : 1 = false;
    Index handle = kNone;
    Index chain = kNone;
    Index older = kNone;
    Index newer = kNone;
    // The verified header already encodes the packed picture length.
    std::size_t Length() const noexcept { return draw::PictureBytes(head[2], head[3]); }
    std::span<const std::uint8_t> Picture() const noexcept { return {data, data ? Length() : 0}; }
    draw::GlyphKey Key() const noexcept;
    bool Find(draw::GlyphStore& store) noexcept;
  };

  static_assert(sizeof(void*) != 4 || sizeof(Entry) <= 32);

  // Additional entries belong to this page only. The pointer table
  // and each block come from the panel on demand. The resident hash
  // chains include them until Clear, but the eviction list never does.
  static constexpr std::size_t kBlockEntries = 16;
  using Block = std::array<Entry, kBlockEntries>;
  struct Extra {
    // Reserve the table and the first block together. A failed first
    // loan must leave all remaining bytes available for ink.
    Block first{};
    std::array<Block*, 32> blocks{};
    Entry& At(std::size_t i) const noexcept { return (*blocks[i / kBlockEntries])[i % kBlockEntries]; }
  };
  Extra* extra_ = nullptr;
  Index PinExtra(const Entry& key, Index handle, std::size_t offset, draw::PageInk& spare) noexcept;
  Index ExtraIndex(std::size_t offset) const noexcept { return static_cast<Index>(entries_.size() + offset); }

  [[nodiscard]] bool Bind(std::span<std::uint8_t> storage, Index capacity) noexcept;
  Index Lookup(const Entry& key) const noexcept;
  // Return the existing slot or reserve one for this page. A hit on
  // the active page keeps its original handle, even at capacity.
  Index Pin(const Entry& key, Index handle) noexcept;
  // On crowded pages, retain the preferred family and size last.
  // The panel owns the overflow entries and borrowed ink until return.
  void RetireCrowded(std::span<const Index> handles, std::size_t extra, draw::FaceRole preferredRole,
                     std::uint16_t preferredSize) noexcept;
  Entry Extract(Index index) noexcept;
  // Move a retiring picture into the resident cache before the panel
  // reclaims the placement list. Only other retired pictures can move out.
  void Promote(Index index) noexcept;
  void Release(Index index, bool retain) noexcept;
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
  // Each bit covers eight bytes. Find a contiguous run starting at
  // the last allocation hint. Eviction never moves a live bitmap.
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
