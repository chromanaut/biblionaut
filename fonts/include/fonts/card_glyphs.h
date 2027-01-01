#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

#include "core/storage.h"

namespace bn::fonts {

class PageGlyphs;

// Keeps the bitmaps of pages in one file on the card, for a later visit.
//
// The file is a header sector, the directory sectors, and then a ring of pairs.
// A pair is an index sector and a group. The index sector covers a range of 128
// glyph numbers of one font at one size. The group has up to kGroup bytes, with
// bitmaps from that range. The ring overwrites its oldest pairs when the file
// reaches its limit. When a directory sector is full, Save() splits it into
// two, and adds the new one at the end of the file.
//
// The directory can refer to a pair that the ring has overwritten. Load()
// therefore checks the identity and the CRC-32 of every index and group. The
// file is disposable: an invalid header makes Save() start an empty file.
//
// The object borrows `scratch`, which must have at least kScratch bytes. Load()
// copies bitmaps into the page's cache, and Save() copies them from it.
// docs/fonts.md (Caches of glyphs and measurements) gives the order of the
// caches.
class CardGlyphs {
 public:
  static constexpr std::size_t kIndex = 512;
  static constexpr std::size_t kGroup = 4096;
  // The directory sectors at the start of the file.
  static constexpr std::size_t kDirectory = 8;
  static constexpr std::size_t kFirst = (1 + kDirectory) * kIndex;
  static constexpr std::size_t kScratch = 3 * kIndex + kGroup;
  static constexpr std::size_t kDefaultLimit = 8388608;
  static_assert(kFirst <= kScratch);

  // Keeps directory and index sectors of one file in RAM between pages, for
  // Load() only. Save() empties it.
  class IndexCache {
   public:
    // Allocates space for `pages` sectors, at most 64. The capacity is zero if
    // the allocation fails.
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

  // kJoined reads an index sector and the group after it in one transfer, if
  // the page needs at least two glyphs from the range.
  enum class Reads : std::uint8_t { kSeparate, kJoined };
  // The moment when Save() splits a directory sector. The tests and the glyph
  // trial use kFixed, which never splits, and kOnCollision, which splits early.
  enum class Growth : std::uint8_t { kFixed, kWhenFull, kOnCollision };

  // The work of one call.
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
  // Supplies the bitmaps that `page` still lacks, from the file. Call this
  // after PageGlyphs::Find(). It never creates or changes the file.
  Counts Load(PageGlyphs& page, Reads reads = Reads::kSeparate) noexcept;
  // Writes one group of the page's pending bitmaps. Call this after the refresh
  // starts, and repeat it until `saved` or PageGlyphs::Pending() is zero. Each
  // call writes the pair, then a new directory sector if it splits one, then
  // the changed directory sector, and then the header. PageGlyphs::Clear()
  // discards the bitmaps that are still pending.
  Counts Save(PageGlyphs& page, Growth growth = Growth::kWhenFull) noexcept;

 private:
  bool Enabled() const noexcept;
  core::Storage& card_;
  std::string_view path_;
  std::span<std::uint8_t> scratch_;
  std::size_t limit_;
  IndexCache* cache_;
};
}  // namespace bn::fonts
