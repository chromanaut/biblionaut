#include "font/glyph_cache.h"

#include <algorithm>
#include <ranges>

#include "core/arena.h"
#include "font/size_metrics.h"

namespace bn::font_tool {

draw::GlyphKey GlyphCache::Entry::Key() const noexcept {
  return {.font = font, .glyph = glyph, .size = pixels, .rules = SizeMetrics::kRules};
}

bool GlyphCache::Entry::Find(draw::GlyphStore& store) noexcept {
  draw::StoredGlyph stored;
  if (!draw::StoredGlyph::Read(store.Find(Key()), stored) || stored.Head() != head || stored.picture.empty() ||
      stored.picture.size() > UINT16_MAX) {
    return false;
  }
  data = stored.picture.data();
  length = static_cast<std::uint16_t>(stored.picture.size());
  return true;
}

bool GlyphCache::Bind(std::span<std::uint8_t> storage, Index capacity) noexcept {
  *this = {};
  if (capacity == 0) {
    return false;
  }
  core::Arena arena(storage.data(), storage.size());
  entries_ = arena.AllocateArray<Entry>(capacity);
  buckets_ = arena.AllocateArray<Index>(capacity);
  // Each full group needs one bitmap byte followed by eight blocks.
  constexpr auto kGroup = 8 * kBlock;
  const auto groups = arena.Remaining() / (kGroup + 1);
  map_ = arena.AllocateArray<std::uint8_t>(groups);
  if (arena.FailureCount() != 0 || groups == 0) {
    *this = {};
    return false;
  }
  ink_ = storage.subspan(arena.Used(), groups * kGroup);
  freeBlocks_ = groups * 8;
  std::ranges::fill(buckets_, kNone);
  std::ranges::fill(map_, 0);
  for (Index i = 0; i < capacity; ++i) {
    entries_[i].chain = free_;
    free_ = i;
  }
  return true;
}

std::size_t GlyphCache::Bucket(const Entry& entry) const noexcept {
  // Mix the high bits into the low bits before reducing to a bucket.
  auto hash = entry.font ^ (entry.glyph * 0x9E3779B9U) ^ (entry.pixels * 0x85EBCA6BU);
  hash ^= hash >> 16U;
  return hash % buckets_.size();
}

void GlyphCache::Unlink(Index index) noexcept {
  auto& entry = entries_[index];
  (entry.older == kNone ? oldest_ : entries_[entry.older].newer) = entry.newer;
  (entry.newer == kNone ? newest_ : entries_[entry.newer].older) = entry.older;
  entry.older = entry.newer = kNone;
}

void GlyphCache::Remove(Index index) noexcept {
  auto& entry = At(index);
  auto* link = &buckets_[Bucket(entry)];
  while (*link != index) {
    link = &At(*link).chain;
  }
  *link = entry.chain;
  if (entry.ram) {
    const auto at = static_cast<std::size_t>(entry.data - ink_.data()) / kBlock;
    const auto blocks = (entry.length + kBlock - 1) / kBlock;
    Mark(at, blocks, false);
    used_ -= entry.length;
    freeBlocks_ += blocks;
    hint_ = at;
  }
  if (index >= entries_.size()) {
    return;
  }
  entry = {};
  entry.chain = free_;
  free_ = index;
  --count_;
}

void GlyphCache::Evict() noexcept {
  const auto index = oldest_;
  Unlink(index);
  Remove(index);
}

GlyphCache::Index GlyphCache::Lookup(const Entry& key) const noexcept {
  if (!entries_.empty()) {
    for (auto i = buckets_[Bucket(key)]; i != kNone; i = At(i).chain) {
      const auto& entry = At(i);
      if (entry.font == key.font && entry.glyph == key.glyph && entry.role == key.role && entry.pixels == key.pixels &&
          entry.head == key.head) {
        return i;
      }
    }
  }
  return kNone;
}

GlyphCache::Index GlyphCache::Pin(const Entry& key, Index handle) noexcept {
  if (const auto i = Lookup(key); i != kNone) {
    auto& entry = At(i);
    if (entry.handle == kNone) {
      if (handle == kNone) {
        return kNone;
      }
      Unlink(i);
      entry.handle = handle;
      entry.reused = true;
    }
    return i;
  }
  if (handle == kNone || (free_ == kNone && oldest_ == kNone)) {
    return kNone;
  }
  if (free_ == kNone) {
    Evict();
  }
  const auto index = free_;
  auto& entry = entries_[index];
  free_ = entry.chain;
  entry = key;
  entry.handle = handle;
  auto& first = buckets_[Bucket(key)];
  entry.chain = first;
  first = index;
  ++count_;
  return index;
}

GlyphCache::Index GlyphCache::PinExtra(const Entry& key, Index handle, std::size_t offset,
                                       draw::PageInk& spare) noexcept {
  if (offset >= kNone - entries_.size()) {
    return kNone;
  }
  if (!extra_) {
    extra_ = spare.Create<Extra>();
    if (!extra_) {
      return kNone;
    }
    extra_->blocks[0] = &extra_->first;
  }
  const auto block = offset / kBlockEntries;
  if (block >= extra_->blocks.size()) {
    return kNone;
  }
  auto& entries = extra_->blocks[block];
  if (!entries) {
    entries = spare.Create<Block>();
    if (!entries) {
      return kNone;
    }
  }
  auto& entry = extra_->At(offset);
  entry = key;
  // Larger profiles can still have retired entries when the page
  // runs out of handles. Transfer the blocks instead of duplicating
  // the key and reading its picture again.
  if (oldest_ != kNone) {
    if (const auto old = Lookup(key); old != kNone) {
      Unlink(old);
      entry = Extract(old);
      entry.reused = true;
    }
  }
  entry.handle = handle;
  auto& first = buckets_[Bucket(key)];
  entry.chain = first;
  first = ExtraIndex(offset);
  return first;
}

GlyphCache::Entry GlyphCache::Extract(Index index) noexcept {
  const auto saved = At(index);
  // The new owner keeps the same blocks and their allocation bits.
  At(index).ram = false;
  Remove(index);
  return saved;
}

void GlyphCache::RetireCrowded(std::span<const Index> handles, std::size_t extra, draw::FaceRole preferredRole,
                               std::uint16_t preferredSize) noexcept {
  auto preferred = kNone;
  std::size_t slots = 0;
  std::size_t blocks = 0;
  const auto retire = [&](Index index) {
    auto& entry = At(index);
    if (!entry.needed || entry.role != preferredRole || entry.pixels != preferredSize ||
        (!entry.ram && !entry.borrowed) || entry.length > ink_.size()) {
      Release(index, true);
      return;
    }
    // Pinned entries have no eviction links. Keep them pinned until
    // the others release their space, then visit in placement order.
    entry.newer = preferred;
    preferred = index;
    if (index >= entries_.size()) {
      ++slots;
    }
    if (entry.borrowed) {
      blocks += (entry.length + kBlock - 1) / kBlock;
    }
  };
  // Retire other entries in reverse order to favor the opening
  // glyphs on a turn back.
  while (extra != 0) {
    retire(ExtraIndex(--extra));
  }
  for (const auto index : std::views::reverse(handles)) {
    retire(index);
  }
  // Make room for the group before filling individual gaps.
  while (oldest_ != kNone && (count_ + slots > entries_.size() || blocks > freeBlocks_)) {
    Evict();
  }
  if (blocks != 0) {
    hint_ = 0;
  }
  while (preferred != kNone) {
    const auto index = preferred;
    preferred = At(index).newer;
    At(index).newer = kNone;
    Promote(index);
  }
}

void GlyphCache::Promote(Index index) noexcept {
  if (index >= entries_.size()) {
    // Give the new slot ownership of any resident blocks. Remove the
    // page-local key first so Pin cannot find the old slot.
    if (free_ == kNone && oldest_ == kNone) {
      Remove(index);
      return;
    }
    const auto saved = Extract(index);
    index = Pin(saved, saved.handle);
  }
  auto& resident = entries_[index];
  if (resident.borrowed && Copy(resident, resident.Picture())) {
    resident.borrowed = false;
  }
  Release(index, true);
}

void GlyphCache::Release(Index index, bool retain) noexcept {
  auto& entry = At(index);
  if (index >= entries_.size() || !retain || !entry.ram) {
    Remove(index);
    return;
  }
  entry.handle = kNone;
  entry.pending = false;
  entry.needed = false;
  entry.older = newest_;
  if (newest_ == kNone) {
    oldest_ = index;
  } else {
    entries_[newest_].newer = index;
  }
  newest_ = index;
}

std::size_t GlyphCache::FindRun(std::size_t blocks, std::size_t start, std::size_t end) const noexcept {
  std::size_t from = start;
  for (auto at = start; at < end; ++at) {
    const auto mask = map_[at / 8];
    if (mask == UINT8_MAX) {
      at |= 7U;
      from = at + 1;
    } else if ((mask & (1U << (at % 8))) != 0) {
      from = at + 1;
    } else if (at + 1 - from == blocks) {
      return from;
    }
  }
  return SIZE_MAX;
}

void GlyphCache::Mark(std::size_t start, std::size_t blocks, bool taken) noexcept {
  for (auto at = start; at < start + blocks; ++at) {
    const auto mask = 1U << (at % 8);
    auto& group = map_[at / 8];
    group = static_cast<std::uint8_t>(taken ? group | mask : group & ~mask);
  }
}

bool GlyphCache::Copy(Entry& entry, std::span<const std::uint8_t> ink) noexcept {
  if (entry.ram || ink.empty() || ink.size() > UINT16_MAX || ink.size() > ink_.size()) {
    return false;
  }
  const auto blocks = (ink.size() + kBlock - 1) / kBlock;
  const auto end = ink_.size() / kBlock;
  auto from = SIZE_MAX;
  if (blocks <= freeBlocks_) {
    from = FindRun(blocks, hint_, end);
    if (from == SIZE_MAX && hint_ != 0) {
      from = FindRun(blocks, 0, std::min(end, hint_ + blocks - 1));
    }
  }
  while (from == SIZE_MAX) {
    if (oldest_ == kNone) {
      return false;
    }
    Evict();
    // No gap was large enough before this eviction. Any new fit can
    // include the first freed block, so search only its neighborhood.
    const auto start = hint_ >= blocks ? hint_ - blocks + 1 : 0;
    from = FindRun(blocks, start, std::min(end, hint_ + blocks));
  }
  Mark(from, blocks, true);
  const auto copy = ink_.subspan(from * kBlock, ink.size());
  std::ranges::copy(ink, copy.begin());
  entry.data = copy.data();
  entry.length = static_cast<std::uint16_t>(copy.size());
  entry.ram = true;
  freeBlocks_ -= blocks;
  hint_ = from + blocks;
  used_ += copy.size();
  return true;
}

}  // namespace bn::font_tool
