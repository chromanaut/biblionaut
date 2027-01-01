#pragma once

#include <cstdint>
#include <optional>

#include "epub/segment.h"
#include "layout/known_blocks.h"

namespace bn::layout {

// Moves a segment reader to the head of a block, for the chapter pager and the
// page drawer (docs/chapter-pager.md, How a chapter is read).
//
// To move to a block, call GoTo(), and then Step() while the result is
// kOnTheWay. Each makes at most one segment-reader call that reads. The caller
// reads the block's head and items itself. It must report this with HeadRead()
// and Ended(), or call Lost(), so that the cursor knows the segment reader's
// position.
//
// To avoid reads, the cursor keeps the locations of blocks in the caller's
// KnownBlocks, and looks up a block in the chapter's index only if its location
// is not there. Without a KnownBlocks, the cursor looks up every block except
// the one at the segment reader's position.
//
// Used by one task.
class BlockCursor {
 public:
  // The progress of a move: the segment reader is at the block's head, the move
  // needs more steps, or a read failed (Failure()).
  enum class Going : std::uint8_t { kThere, kOnTheWay, kFailed };

  // Creates a cursor without a segment reader, which cannot move.
  BlockCursor() = default;
  // `reader` and `known` must outlast the cursor. `known` can be null.
  explicit BlockCursor(epub::SegmentReader& reader, KnownBlocks* known = nullptr) noexcept
      : reader_(&reader), known_(known) {}

  // Begins a move to the head of `block`. Returns kThere if the segment reader
  // is already there, or if the block's location is known.
  [[nodiscard]] Going GoTo(std::uint32_t block) noexcept;
  // Begins a move to the block after `block` by reading the rest of `block`,
  // whose head the segment reader has read.
  void PassRestOf(std::uint32_t block) noexcept;
  // Continues the move with at most one segment-reader call that reads.
  [[nodiscard]] Going Step() noexcept;
  // The segment reader's status for the read that failed.
  epub::SegmentStatus Failure() const noexcept { return failure_; }

  // Records that the segment reader has read a block's head, and keeps the
  // block's location.
  void HeadRead(const epub::SegmentBlock& head) noexcept;
  // Records that the segment reader has read `block` to its end, and so is at
  // the head of the next block.
  void Ended(std::uint32_t block) noexcept;
  // Records that the segment reader's position is unknown.
  void Lost() noexcept { placed_ = false; }

  // Returns where the block that the cursor last looked up in the index begins
  // in the chapter's source document, or nothing before the first lookup. Only
  // the index records this.
  std::optional<std::uint32_t> Source() const noexcept { return source_; }

  // Counts since construction: the blocks located through the index, the blocks
  // located by a known location, and the blocks read only to reach another.
  std::uint32_t BlocksFound() const noexcept { return blocksFound_; }
  std::uint32_t BlocksKnown() const noexcept { return blocksKnown_; }
  std::uint32_t BlocksPassed() const noexcept { return blocksPassed_; }

 private:
  // The next step of a move: to look up a block in the index, or to read the
  // head or the items of a block before the requested block.
  enum class Way : std::uint8_t { kFinding, kPassHead, kPassItems };

  // Handles the segment reader's arrival at the head of `passing_`: the move
  // ends, or continues through that block.
  Going Reached() noexcept;
  Going Fail(epub::SegmentStatus status) noexcept;
  Going StepFinding() noexcept;
  Going StepPassing() noexcept;
  // Keep the locations that the index page holds near a block that the cursor
  // has found there, and the location of a block whose head has been read.
  // Without a KnownBlocks, both do nothing.
  void KeepAround(const epub::SegmentPlace& place) noexcept;
  void KeepHead(const epub::SegmentBlock& head) noexcept;
  // Returns the location of a block, or null if it is not known.
  const KnownBlocks::Kept* PlaceOf(std::uint32_t block) const noexcept;

  epub::SegmentReader* reader_ = nullptr;
  KnownBlocks* known_ = nullptr;
  // Whether the cursor knows that the segment reader is at the head of block
  // `nextBlock_`.
  bool placed_ = false;
  Way way_ = Way::kFinding;
  epub::SegmentStatus failure_ = epub::SegmentStatus::kOk;
  std::uint32_t nextBlock_ = 0;
  std::uint32_t goingTo_ = 0;  // The requested block.
  std::uint32_t passing_ = 0;  // The block whose head the segment reader reaches next, or whose items it is reading.
  std::optional<std::uint32_t> source_;
  std::uint32_t blocksFound_ = 0;
  std::uint32_t blocksKnown_ = 0;
  std::uint32_t blocksPassed_ = 0;
};

}  // namespace bn::layout
