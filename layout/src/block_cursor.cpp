#include "layout/block_cursor.h"

#include <algorithm>
#include <cstdint>

#include "epub/segment.h"

namespace bn::layout {

namespace {

using epub::ItemKind;
using epub::SegmentBlock;
using epub::SegmentItem;
using epub::SegmentPlace;
using epub::SegmentStatus;

}  // namespace

BlockCursor::Going BlockCursor::GoTo(std::uint32_t block) noexcept {
  goingTo_ = block;
  if (placed_ && nextBlock_ == block) {
    return Going::kThere;
  }
  placed_ = false;
  // Through the index; or, for a block past the last indexed block, by
  // reading on from that one. Not through the index where the cursor kept the
  // block's location.
  const std::uint32_t indexed = reader_.IndexedBlocks();
  if (indexed == 0) {
    return Fail(SegmentStatus::kDamaged);
  }
  passing_ = block;
  const Kept* kept = PlaceOf(block);
  if (kept == nullptr) {
    passing_ = std::min(block, indexed - 1);
    kept = PlaceOf(passing_);
  }
  if (kept != nullptr) {
    SegmentPlace place;
    place.found = true;
    place.block = kept->block;
    place.offset = kept->offset;
    place.charactersBefore = kept->charactersBefore;
    if (const SegmentStatus status = reader_.Seek(place); status != SegmentStatus::kOk) {
      return Fail(status);
    }
    ++blocksKnown_;
    return Reached();
  }
  if (const SegmentStatus status = reader_.BeginFindBlock(passing_); status != SegmentStatus::kOk) {
    return Fail(status);
  }
  way_ = Way::kFinding;
  return Going::kOnTheWay;
}

void BlockCursor::PassRestOf(std::uint32_t block) noexcept {
  passing_ = block;
  goingTo_ = block + 1;
  way_ = Way::kPassItems;
}

BlockCursor::Going BlockCursor::Step() noexcept { return way_ == Way::kFinding ? StepFinding() : StepPassing(); }

BlockCursor::Going BlockCursor::Reached() noexcept {
  if (passing_ == goingTo_) {
    placed_ = true;
    nextBlock_ = goingTo_;
    return Going::kThere;
  }
  way_ = Way::kPassHead;
  return Going::kOnTheWay;
}

BlockCursor::Going BlockCursor::Fail(SegmentStatus status) noexcept {
  failure_ = status;
  return Going::kFailed;
}

BlockCursor::Going BlockCursor::StepFinding() noexcept {
  if (reader_.Step()) {
    return Going::kOnTheWay;
  }
  if (reader_.Status() != SegmentStatus::kOk) {
    return Fail(reader_.Status());
  }
  const SegmentPlace place = reader_.Place();
  if (!place.found || place.atEnd) {
    return Fail(SegmentStatus::kDamaged);
  }
  // The index page is in memory, so the cursor keeps the locations of the
  // block after this one and of the blocks before it now, the furthest
  // last, so that the nearest are the first that other locations replace.
  SegmentPlace other;
  if (reader_.PlaceInHand(place.block + 1, other)) {
    Keep(other.block, other.offset, other.charactersBefore);
  }
  Keep(place.block, place.offset, place.charactersBefore);
  for (std::uint32_t back = 1; back + 2 <= kPlacesKept && back <= place.block; ++back) {
    if (!reader_.PlaceInHand(place.block - back, other)) {
      break;
    }
    Keep(other.block, other.offset, other.charactersBefore);
  }
  if (const SegmentStatus status = reader_.Seek(place); status != SegmentStatus::kOk) {
    return Fail(status);
  }
  ++blocksFound_;
  return Reached();
}

BlockCursor::Going BlockCursor::StepPassing() noexcept {
  if (way_ == Way::kPassHead) {
    SegmentBlock head;
    const SegmentStatus status = reader_.ReadBlock(head);
    if (status == SegmentStatus::kOk) {
      Keep(head.index, head.offset, head.charactersBefore);
      way_ = Way::kPassItems;
    } else if (status != SegmentStatus::kMore) {
      return Fail(status);
    }
    return Going::kOnTheWay;
  }
  SegmentItem item;
  const SegmentStatus status = reader_.NextItem(item);
  if (status == SegmentStatus::kMore) {
    return Going::kOnTheWay;
  }
  if (status != SegmentStatus::kOk) {
    return Fail(status);
  }
  if (item.kind != ItemKind::kEnd) {
    return Going::kOnTheWay;
  }
  ++passing_;
  ++blocksPassed_;
  return Reached();
}

void BlockCursor::HeadRead(const SegmentBlock& head) noexcept {
  Keep(head.index, head.offset, head.charactersBefore);
  placed_ = false;
}

void BlockCursor::Ended(std::uint32_t block) noexcept {
  placed_ = true;
  nextBlock_ = block + 1;
}

void BlockCursor::Keep(std::uint32_t block, std::uint32_t offset, std::uint32_t charactersBefore) noexcept {
  if (block == Kept::kNoBlock) {
    return;
  }
  Kept* slot = nullptr;
  for (Kept& entry : kept_) {
    if (entry.block == block) {
      slot = &entry;
    }
  }
  if (slot == nullptr) {
    slot = &kept_[keepNext_];
    keepNext_ = (keepNext_ + 1) % kept_.size();
  }
  *slot = {.block = block, .offset = offset, .charactersBefore = charactersBefore};
}

const BlockCursor::Kept* BlockCursor::PlaceOf(std::uint32_t block) const noexcept {
  if (block == Kept::kNoBlock) {
    return nullptr;
  }
  for (const Kept& entry : kept_) {
    if (entry.block == block) {
      return &entry;
    }
  }
  return nullptr;
}

void BlockCursor::Remember(std::uint32_t block, bool keepWithNext, std::uint16_t spaceAfter) noexcept {
  Remembered* slot = nullptr;
  for (Remembered& entry : remembered_) {
    if (entry.known && entry.block == block) {
      slot = &entry;
    }
  }
  if (slot == nullptr) {
    slot = &remembered_[rememberNext_];
    rememberNext_ = (rememberNext_ + 1) % remembered_.size();
  }
  *slot = {.known = true, .keepWithNext = keepWithNext, .spaceAfter = spaceAfter, .block = block};
}

const BlockCursor::Remembered* BlockCursor::Recall(std::uint32_t block) const noexcept {
  for (const Remembered& entry : remembered_) {
    if (entry.known && entry.block == block) {
      return &entry;
    }
  }
  return nullptr;
}

void BlockCursor::Forget() noexcept {
  remembered_ = {};
  rememberNext_ = 0;
  kept_ = {};
  keepNext_ = 0;
  placed_ = false;
}

}  // namespace bn::layout
