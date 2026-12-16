#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "epub/segment.h"

namespace bn::layout {

// Where the chapter pager (layout/chapter_pager.h) is in a chapter's segment,
// and how it goes to a block: from where the segment reader already is, to a
// location that it kept, through the chapter's index, or by reading on through
// the blocks before it (docs/chapter-pager.md, How a chapter is read). It also
// remembers, for the last few blocks whose heads the pager read, what each
// passes to the next block.
//
// Going to a block takes calls of the segment reader, one in each call of
// Step(). The pager reads a block's head and items itself, and tells the
// cursor what it read (HeadRead(), Ended()), so that the cursor knows where
// the reader is.
class BlockCursor {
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

  // How going to a block stands: the segment reader is at the block's head;
  // the cursor is on its way there; or a read failed (Failure()).
  enum class Going : std::uint8_t { kThere, kOnTheWay, kFailed };

  explicit BlockCursor(epub::SegmentReader& reader) noexcept : reader_(reader) {}

  // Begins going to `block`. The cursor is there at once where the reader is
  // at the block's head already, or where it kept the block's location. It
  // looks a block that it kept no location for up in the index, or, past the
  // last block that the index lists, reads on from that one.
  [[nodiscard]] Going GoTo(std::uint32_t block) noexcept;
  // Goes on from `block`, whose head the reader has read, to the block after
  // it, by reading through the rest of `block`.
  void PassRestOf(std::uint32_t block) noexcept;
  // Makes one call of the segment reader on the way to the block.
  [[nodiscard]] Going Step() noexcept;
  // What the segment reader returned for the read that failed.
  epub::SegmentStatus Failure() const noexcept { return failure_; }

  // The reader has read a block's head, and is past it: the cursor keeps the
  // block's location. The reader has read `block` to its end, so it is at the
  // head of the block after.
  void HeadRead(const epub::SegmentBlock& head) noexcept;
  void Ended(std::uint32_t block) noexcept;
  // The pager no longer knows where the reader is.
  void Lost() noexcept { placed_ = false; }

  // Keeps where a block is, and looks a block up among those kept.
  void Keep(std::uint32_t block, std::uint32_t offset, std::uint32_t charactersBefore) noexcept;
  const Kept* PlaceOf(std::uint32_t block) const noexcept;
  // Remembers what a block passes to the next, and looks it up.
  void Remember(std::uint32_t block, bool keepWithNext, std::uint16_t spaceAfter) noexcept;
  const Remembered* Recall(std::uint32_t block) const noexcept;
  // Forgets every location kept, every block remembered, and where the reader
  // is.
  void Forget() noexcept;

  // How many blocks it went to through the index, and by a location that it
  // kept; and how many blocks it read through to reach another.
  std::uint32_t BlocksFound() const noexcept { return blocksFound_; }
  std::uint32_t BlocksKnown() const noexcept { return blocksKnown_; }
  std::uint32_t BlocksPassed() const noexcept { return blocksPassed_; }

 private:
  // How the cursor goes on: looking a block up in the index, or reading
  // through a block, its head and then its items.
  enum class Way : std::uint8_t { kFinding, kPassHead, kPassItems };

  // The reader is at the head of the block being passed: the cursor is there,
  // or passes that block too.
  Going Reached() noexcept;
  Going Fail(epub::SegmentStatus status) noexcept;
  Going StepFinding() noexcept;
  Going StepPassing() noexcept;

  epub::SegmentReader& reader_;
  // Which block the segment reader will read next, if the cursor knows; the
  // block that it is going to, and the block that it is passing on the way.
  bool placed_ = false;
  Way way_ = Way::kFinding;
  epub::SegmentStatus failure_ = epub::SegmentStatus::kOk;
  std::uint32_t nextBlock_ = 0;
  std::uint32_t goingTo_ = 0;
  std::uint32_t passing_ = 0;
  std::array<Remembered, kBlocksRemembered> remembered_{};
  std::size_t rememberNext_ = 0;
  std::array<Kept, kPlacesKept> kept_{};
  std::size_t keepNext_ = 0;
  std::uint32_t blocksFound_ = 0;
  std::uint32_t blocksKnown_ = 0;
  std::uint32_t blocksPassed_ = 0;
};

}  // namespace bn::layout
