#include "layout/known_blocks.h"

namespace bn::layout {

void KnownBlocks::Keep(std::uint32_t block, std::uint32_t offset, std::uint32_t charactersBefore) noexcept {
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

const KnownBlocks::Kept* KnownBlocks::PlaceOf(std::uint32_t block) const noexcept {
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

void KnownBlocks::Remember(std::uint32_t block, bool keepWithNext, std::uint16_t spaceAfter) noexcept {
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

const KnownBlocks::Remembered* KnownBlocks::Recall(std::uint32_t block) const noexcept {
  for (const Remembered& entry : remembered_) {
    if (entry.known && entry.block == block) {
      return &entry;
    }
  }
  return nullptr;
}

void KnownBlocks::Forget() noexcept {
  remembered_ = {};
  rememberNext_ = 0;
  kept_ = {};
  keepNext_ = 0;
}

}  // namespace bn::layout
