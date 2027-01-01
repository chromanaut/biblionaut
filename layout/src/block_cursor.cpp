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
  // The index does not list the last blocks of a very long chapter. To reach
  // such a block, the cursor reads on from the last block that the index lists.
  const std::uint32_t indexed = reader_->IndexedBlocks();
  if (indexed == 0) {
    return Fail(SegmentStatus::kDamaged);
  }
  passing_ = block;
  const KnownBlocks::Kept* kept = PlaceOf(block);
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
    if (const SegmentStatus status = reader_->Seek(place); status != SegmentStatus::kOk) {
      return Fail(status);
    }
    ++blocksKnown_;
    return Reached();
  }
  if (const SegmentStatus status = reader_->BeginFindBlock(passing_); status != SegmentStatus::kOk) {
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
  if (reader_->Step()) {
    return Going::kOnTheWay;
  }
  if (reader_->Status() != SegmentStatus::kOk) {
    return Fail(reader_->Status());
  }
  const SegmentPlace place = reader_->Place();
  if (!place.found || place.atEnd) {
    return Fail(SegmentStatus::kDamaged);
  }
  source_ = place.source;
  KeepAround(place);
  if (const SegmentStatus status = reader_->Seek(place); status != SegmentStatus::kOk) {
    return Fail(status);
  }
  ++blocksFound_;
  return Reached();
}

void BlockCursor::KeepAround(const SegmentPlace& place) noexcept {
  if (known_ == nullptr) {
    return;
  }
  // The index page is still in memory, so the locations of the next block and
  // the previous blocks cost no read. Keep() replaces the location that was
  // kept first. The cursor therefore keeps the nearest locations first, so that
  // later ones replace the nearest first.
  SegmentPlace other;
  if (reader_->PlaceInHand(place.block + 1, other)) {
    known_->Keep(other.block, other.offset, other.charactersBefore);
  }
  known_->Keep(place.block, place.offset, place.charactersBefore);
  for (std::uint32_t back = 1; back + 2 <= KnownBlocks::kPlacesKept && back <= place.block; ++back) {
    if (!reader_->PlaceInHand(place.block - back, other)) {
      break;
    }
    known_->Keep(other.block, other.offset, other.charactersBefore);
  }
}

const KnownBlocks::Kept* BlockCursor::PlaceOf(std::uint32_t block) const noexcept {
  return known_ == nullptr ? nullptr : known_->PlaceOf(block);
}

void BlockCursor::KeepHead(const SegmentBlock& head) noexcept {
  if (known_ != nullptr) {
    known_->Keep(head.index, head.offset, head.charactersBefore);
  }
}

BlockCursor::Going BlockCursor::StepPassing() noexcept {
  if (way_ == Way::kPassHead) {
    SegmentBlock head;
    const SegmentStatus status = reader_->ReadBlock(head);
    if (status == SegmentStatus::kOk) {
      KeepHead(head);
      way_ = Way::kPassItems;
    } else if (status != SegmentStatus::kMore) {
      return Fail(status);
    }
    return Going::kOnTheWay;
  }
  SegmentItem item;
  const SegmentStatus status = reader_->NextItem(item);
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
  KeepHead(head);
  placed_ = false;
}

void BlockCursor::Ended(std::uint32_t block) noexcept {
  placed_ = true;
  nextBlock_ = block + 1;
}

}  // namespace bn::layout
