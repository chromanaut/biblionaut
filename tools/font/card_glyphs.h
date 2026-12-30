#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

#include "core/storage.h"

namespace bn::font_tool {

class PageGlyphs;

// A disposable ring of groups. Borrow scratch only during a read or
// write. All returned pictures live in the page cache, never in scratch.
class CardGlyphs {
 public:
  static constexpr std::size_t kIndex = 512;
  static constexpr std::size_t kGroup = 4096;
  // The first eight directory sectors precede the ring. Even after a
  // split, a lookup needs one directory sector and one range index.
  static constexpr std::size_t kDirectory = 8;
  static constexpr std::size_t kFirst = (1 + kDirectory) * kIndex;
  static constexpr std::size_t kScratch = 3 * kIndex + kGroup;
  static constexpr std::size_t kDefaultLimit = 8388608;
  static_assert(kFirst <= kScratch);

  // Optional read cache for one file. The caller owns it across pages.
  // The header is always read from the card. Writes never use cached
  // indexes. Give up the extra memory if allocation fails.
  class IndexCache {
   public:
    void Configure(std::size_t pages) noexcept;
    std::size_t Capacity() const noexcept { return capacity_; }

   private:
    friend class CardGlyphs;
    struct Sector {
      std::uint16_t number = 0;
      std::array<std::uint8_t, kIndex> data{};
    };
    std::unique_ptr<Sector[]> pages_;
    std::size_t capacity_ = 0;
    std::uint32_t generation_ = 0;
    void Reset(std::uint32_t generation) noexcept;
  };

  enum class Reads : std::uint8_t { kSeparate, kJoined };
  // The controls disable growth or force a split on a small test page.
  enum class Growth : std::uint8_t { kFixed, kWhenFull, kOnCollision };

  struct Counts {
    unsigned reads = 0;
    unsigned readBytes = 0;
    unsigned cached = 0;
    unsigned joined = 0;
    unsigned unusedBytes = 0;
    unsigned groups = 0;
    unsigned payload = 0;
    unsigned padding = 0;
    unsigned written = 0;
    unsigned hits = 0;
    unsigned saved = 0;
    unsigned splits = 0;
  };

  CardGlyphs(core::Storage& card, std::string_view path, std::span<std::uint8_t> scratch,
             std::size_t limit = kDefaultLimit, IndexCache* cache = nullptr) noexcept
      : card_(card), path_(path), scratch_(scratch), limit_(limit), cache_(cache) {}
  // After Find. Never creates or repairs a file on the read path.
  Counts Load(PageGlyphs& page, Reads reads = Reads::kSeparate) noexcept;
  // After refresh starts. One group per call. Stop on zero saved or
  // when Pending reaches zero. Clear discards all unsaved work.
  Counts Save(PageGlyphs& page, Growth growth = Growth::kWhenFull) noexcept;

 private:
  bool Enabled() const noexcept;
  core::Storage& card_;
  std::string_view path_;
  std::span<std::uint8_t> scratch_;
  std::size_t limit_;
  IndexCache* cache_;
};
}  // namespace bn::font_tool
