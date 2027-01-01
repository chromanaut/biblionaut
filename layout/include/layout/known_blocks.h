#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace bn::layout {

// What the chapter pager (layout/chapter_pager.h) keeps of the blocks that it
// has met: the locations of the latest 64, so that it can return to one without
// the chapter's index, and what the last few pass to the block after them
// (docs/chapter-pager.md, How a chapter is read). A new entry replaces the
// oldest.
class KnownBlocks {
 public:
  // How many blocks' locations it keeps.
  static constexpr std::size_t kPlacesKept = 64;
  // For how many blocks it remembers what the next block needs.
  static constexpr std::size_t kBlocksRemembered = 4;

  // Where a block is in the chapter's segment, as its head or the index
  // records it: 12 bytes. No chapter has a block numbered kNoBlock, which
  // marks a slot that holds no block.
  struct Kept {
    static constexpr std::uint32_t kNoBlock = 0xFFFFFFFFU;
    std::uint32_t block = kNoBlock;
    std::uint32_t offset = 0;
    std::uint32_t charactersBefore = 0;
  };
  // What a block passes to the next block.
  struct Remembered {
    bool known = false;
    bool keepWithNext = false;
    std::uint16_t spaceAfter = 0;
    std::uint32_t block = 0;
  };

  // Keeps where a block is, and looks a block up among those kept.
  void Keep(std::uint32_t block, std::uint32_t offset, std::uint32_t charactersBefore) noexcept;
  const Kept* PlaceOf(std::uint32_t block) const noexcept;
  // Remembers what a block passes to the next, and looks it up.
  void Remember(std::uint32_t block, bool keepWithNext, std::uint16_t spaceAfter) noexcept;
  const Remembered* Recall(std::uint32_t block) const noexcept;
  void Forget() noexcept;

 private:
  std::array<Remembered, kBlocksRemembered> remembered_{};
  std::size_t rememberNext_ = 0;
  std::array<Kept, kPlacesKept> kept_{};
  std::size_t keepNext_ = 0;
};

}  // namespace bn::layout
