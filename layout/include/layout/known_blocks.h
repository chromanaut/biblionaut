#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace bn::layout {

// Remembers recent blocks of a chapter for the chapter pager
// (docs/chapter-pager.md, How a chapter is read): their locations, so that a
// BlockCursor can return to a block without the chapter's index, and how the last
// few affect the block after each. A new entry replaces the oldest.
//
// Call Forget() when the segment reader opens another chapter, or when the
// setting's measures change (Remembered::spaceAfter).
class KnownBlocks {
 public:
  // The number of blocks whose locations this keeps.
  static constexpr std::size_t kPlacesKept = 64;
  // The number of blocks for which this keeps a Remembered.
  static constexpr std::size_t kBlocksRemembered = 4;

  // The location of a block in the chapter's segment.
  struct Kept {
    // Marks an empty slot. No chapter has a block of this number.
    static constexpr std::uint32_t kNoBlock = 0xFFFFFFFFU;
    std::uint32_t block = kNoBlock;
    std::uint32_t offset = 0;
    std::uint32_t charactersBefore = 0;
  };
  // The values of a block that affect the first line of the next block.
  struct Remembered {
    bool known = false;
    bool keepWithNext = false;
    std::uint16_t spaceAfter = 0;
    std::uint32_t block = 0;
  };

  // Keeps the location of a block.
  void Keep(std::uint32_t block, std::uint32_t offset, std::uint32_t charactersBefore) noexcept;
  // Returns the location kept for a block, or null if there is none.
  const Kept* PlaceOf(std::uint32_t block) const noexcept;
  // Remembers how a block affects the first line of the next block.
  void Remember(std::uint32_t block, bool keepWithNext, std::uint16_t spaceAfter) noexcept;
  // Returns what this remembers about a block, or null if it remembers nothing.
  const Remembered* Recall(std::uint32_t block) const noexcept;
  // Discards every entry.
  void Forget() noexcept;

 private:
  std::array<Remembered, kBlocksRemembered> remembered_{};
  std::size_t rememberNext_ = 0;
  std::array<Kept, kPlacesKept> kept_{};
  std::size_t keepNext_ = 0;
};

}  // namespace bn::layout
