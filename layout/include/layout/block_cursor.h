#pragma once

#include <cstdint>
#include <optional>

#include "epub/segment.h"
#include "layout/known_blocks.h"

namespace bn::layout {

// Goes to a block of a chapter's segment, for the chapter pager
// (layout/chapter_pager.h) and for the code that draws a page's blocks again:
// from where the segment reader already is, to a location that the caller's
// KnownBlocks holds, through the chapter's index, or by reading on through the
// blocks before it (docs/chapter-pager.md, How a chapter is read).
//
// Going to a block takes calls of the segment reader, one in each call of
// Step(). The caller reads a block's head and items itself, and tells the
// cursor what it read (HeadRead(), Ended()), so that the cursor knows where
// the reader is. Without KnownBlocks, the cursor looks up every block that the
// reader is not at already.
class BlockCursor {
 public:
  // How going to a block stands: the segment reader is at the block's head;
  // the cursor is on its way there; or a read failed (Failure()).
  enum class Going : std::uint8_t { kThere, kOnTheWay, kFailed };

  // A cursor for no reader, which cannot go anywhere.
  BlockCursor() = default;
  // `reader` and `known` must outlive the cursor.
  explicit BlockCursor(epub::SegmentReader& reader, KnownBlocks* known = nullptr) noexcept
      : reader_(&reader), known_(known) {}

  // Begins going to `block`. The cursor is there at once where the reader is
  // at the block's head already, or where the block's location is known. It
  // looks any other block up in the index, or, past the last block that the
  // index lists, reads on from that one.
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
  // The caller no longer knows where the reader is.
  void Lost() noexcept { placed_ = false; }

  // Where in the chapter's source document the block began that the cursor last
  // found through the index, which alone records it. None before the first.
  std::optional<std::uint32_t> Source() const noexcept { return source_; }

  // How many blocks it went to through the index, and by a known location; and
  // how many blocks it read through to reach another.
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
  // Keeps the locations of a block found in the index and of those near it, and
  // of a block whose head was read, if the caller has KnownBlocks.
  void KeepAround(const epub::SegmentPlace& place) noexcept;
  void KeepHead(const epub::SegmentBlock& head) noexcept;
  const KnownBlocks::Kept* PlaceOf(std::uint32_t block) const noexcept;

  epub::SegmentReader* reader_ = nullptr;
  KnownBlocks* known_ = nullptr;
  // Which block the segment reader will read next, if the cursor knows; the
  // block that it is going to, and the block that it is passing on the way.
  bool placed_ = false;
  Way way_ = Way::kFinding;
  epub::SegmentStatus failure_ = epub::SegmentStatus::kOk;
  std::uint32_t nextBlock_ = 0;
  std::uint32_t goingTo_ = 0;
  std::uint32_t passing_ = 0;
  std::optional<std::uint32_t> source_;
  std::uint32_t blocksFound_ = 0;
  std::uint32_t blocksKnown_ = 0;
  std::uint32_t blocksPassed_ = 0;
};

}  // namespace bn::layout
