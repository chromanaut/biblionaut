#include "core/region_heap.h"

#include <algorithm>
#include <cstring>
#include <limits>

#if defined(BN_REGION_HEAP_GUARDS)
#include <sanitizer/asan_interface.h>
#endif

namespace bn::core {

namespace {

constexpr std::uint32_t kHeaderBytes = 8;
// The smallest piece: a header and kAlignment bytes.
constexpr std::uint32_t kSmallestPiece = kHeaderBytes + RegionHeap::kAlignment;
constexpr std::uint32_t kInUse = 1;
constexpr std::uint32_t kNowhere = std::numeric_limits<std::uint32_t>::max();

// Guard() poisons bytes, so that AddressSanitizer reports any access to them,
// and Unguard() reverses this. They do nothing in other builds.
void Guard([[maybe_unused]] const std::uint8_t* from, [[maybe_unused]] std::size_t count) noexcept {
#if defined(BN_REGION_HEAP_GUARDS)
  ASAN_POISON_MEMORY_REGION(from, count);
#endif
}

void Unguard([[maybe_unused]] const std::uint8_t* from, [[maybe_unused]] std::size_t count) noexcept {
#if defined(BN_REGION_HEAP_GUARDS)
  ASAN_UNPOISON_MEMORY_REGION(from, count);
#endif
}

// Returns whether a header can be at `at`. In a build with AddressSanitizer, a
// poisoned byte rules this out, because the heap never poisons a header. An
// overwritten size can lead a walk to a wrong offset, so every walk calls this
// function before it reads a header.
bool MayBeHeader([[maybe_unused]] const std::uint8_t* at) noexcept {
#if defined(BN_REGION_HEAP_GUARDS)
  return __asan_region_is_poisoned(const_cast<std::uint8_t*>(at), kHeaderBytes) == nullptr;  // NOLINT(*-const-cast)
#else
  return true;
#endif
}

constexpr std::uint32_t SizeOf(std::uint32_t field) noexcept { return field & ~kInUse; }
constexpr bool IsInUse(std::uint32_t field) noexcept { return (field & kInUse) != 0; }

// Returns whether `size` is possible for a piece that starts `left` bytes
// before the end of the region. An overwritten size may not be. With a size of
// 0, a walk would never advance. With a size that is too large or not a
// multiple of the alignment, a walk could read outside the region.
constexpr bool IsPieceSize(std::uint32_t size, std::uint32_t left) noexcept {
  return size >= kSmallestPiece && size % RegionHeap::kAlignment == 0 && size <= left;
}

}  // namespace

RegionHeap::RegionHeap(std::span<std::uint8_t> memory) noexcept {
  // The region starts and ends at multiples of the alignment.
  const auto address = reinterpret_cast<std::uintptr_t>(memory.data());  // NOLINT(*-reinterpret-cast): to align it.
  const std::size_t skipped = static_cast<std::size_t>((kAlignment - (address % kAlignment)) % kAlignment);
  if (memory.data() == nullptr || memory.size() < skipped + kSmallestPiece) {
    return;
  }
  const std::size_t usable = std::min<std::size_t>(memory.size() - skipped, std::numeric_limits<std::int32_t>::max());
  base_ = memory.data() + skipped;
  capacity_ = static_cast<std::uint32_t>(usable - (usable % kAlignment));
  Reset();
}

RegionHeap::~RegionHeap() {
  if (base_ != nullptr) {
    Unguard(base_, capacity_);
  }
}

void RegionHeap::Reset() noexcept {
  used_ = 0;
  highWaterSinceReset_ = 0;
  livePieces_ = 0;
  if (base_ == nullptr) {
    return;
  }
  Unguard(base_, kHeaderBytes);
  Write(0, Header{.size = capacity_, .previous = 0});
  Guard(base_ + kHeaderBytes, capacity_ - kHeaderBytes);
}

RegionHeap::Header RegionHeap::Read(std::uint32_t offset) const noexcept {
  Header header;
  std::memcpy(&header, base_ + offset, sizeof(header));
  return header;
}

void RegionHeap::Write(std::uint32_t offset, Header header) noexcept {
  static_assert(sizeof(Header) == kHeaderBytes);
  std::memcpy(base_ + offset, &header, sizeof(header));
}

// IsConfirmed() and FreeBytesAt() are inline, so that these checks add only a
// few instructions to a request, and no function calls.
inline bool RegionHeap::IsConfirmed(std::uint32_t offset, std::uint32_t size) const noexcept {
  const std::uint32_t after = offset + size;
  return after == capacity_ || (MayBeHeader(base_ + after) && Read(after).previous == size);
}

inline std::uint32_t RegionHeap::FreeBytesAt(std::uint32_t offset) const noexcept {
  if (offset == capacity_ || !MayBeHeader(base_ + offset)) {
    return 0;
  }
  // IsPieceSize() also rejects a piece in use, because the lowest bit of its
  // field is set.
  const std::uint32_t size = Read(offset).size;
  return IsPieceSize(size, capacity_ - offset) && IsConfirmed(offset, size) ? size : 0;
}

void RegionHeap::NoteUsed(std::size_t used) noexcept {
  used_ = used;
  highWater_ = std::max(highWater_, used_);
  highWaterSinceReset_ = std::max(highWaterSinceReset_, used_);
}

void RegionHeap::TellNext(std::uint32_t offset) noexcept {
  const std::uint32_t size = SizeOf(Read(offset).size);
  if (offset + size < capacity_) {
    Header next = Read(offset + size);
    next.previous = size;
    Write(offset + size, next);
  }
}

void RegionHeap::Take(std::uint32_t offset, std::uint32_t needed) noexcept {
  Header header = Read(offset);
  const std::uint32_t size = SizeOf(header.size);
  if (size - needed >= kSmallestPiece) {
    const std::uint32_t rest = offset + needed;
    Unguard(base_ + rest, kHeaderBytes);
    Write(rest, Header{.size = size - needed, .previous = needed});
    TellNext(rest);
    header.size = needed | kInUse;
  } else {
    header.size = size | kInUse;
  }
  Write(offset, header);
}

void* RegionHeap::Allocate(std::size_t size) noexcept {
  // A piece consists of a header, the requested bytes, rounded up, and, in a
  // build with AddressSanitizer, the poisoned bytes.
  if (size > capacity_) {
    ++failureCount_;
    return nullptr;
  }
  const std::size_t rounded = std::max<std::size_t>(kAlignment, (size + kAlignment - 1) / kAlignment * kAlignment);
  const auto needed = static_cast<std::uint32_t>(rounded + kOverhead);
  std::uint32_t offset = 0;
  std::uint32_t found = 0;  // The size of the first free piece that is big enough.
  while (offset < capacity_) {
    if (!MayBeHeader(base_ + offset)) {
      break;  // Something overwrote a header. IsConsistent() reports this.
    }
    const Header header = Read(offset);
    const std::uint32_t pieceSize = SizeOf(header.size);
    if (!IsPieceSize(pieceSize, capacity_ - offset)) {
      break;  // Something overwrote the size.
    }
    if (!IsInUse(header.size) && pieceSize >= needed) {
      found = pieceSize;
      break;
    }
    offset += pieceSize;
  }
  // If the two sizes differ, something overwrote the record, and the piece may
  // be in use.
  if (found == 0 || !IsConfirmed(offset, found)) {
    ++failureCount_;
    return nullptr;
  }
  Take(offset, needed);
  NoteUsed(used_ + SizeOf(Read(offset).size));
  ++livePieces_;
  Unguard(base_ + offset + kHeaderBytes, size);
  return base_ + offset + kHeaderBytes;
}

std::uint32_t RegionHeap::OffsetOf(const void* piece) const noexcept {
  if (base_ == nullptr) {
    return kNowhere;
  }
  // The distance from the first piece to `piece`. The pointer may have any
  // value, so compare addresses as integers. For a pointer before the first
  // piece, the unsigned subtraction wraps around to a distance longer than the
  // region.
  const auto address = reinterpret_cast<std::uintptr_t>(piece);               // NOLINT(*-reinterpret-cast)
  const auto first = reinterpret_cast<std::uintptr_t>(base_) + kHeaderBytes;  // NOLINT(*-reinterpret-cast)
  const std::uintptr_t distance = address - first;
  if (distance >= capacity_ - kHeaderBytes) {
    return kNowhere;
  }
  const auto offset = static_cast<std::uint32_t>(distance);
  if (offset % kAlignment != 0) {
    return kNowhere;
  }
  // The bytes before `piece` cannot show whether a piece starts there. After a
  // piece merges into free space, or after Reset(), its old header is still in
  // memory, marked as in use. The owner of a piece can also write bytes that
  // look like a header. So follow the chain of headers from the start of the
  // region.
  std::uint32_t at = 0;
  while (at < offset) {
    if (!MayBeHeader(base_ + at)) {
      return kNowhere;  // Something overwrote a header. IsConsistent() reports this.
    }
    const std::uint32_t size = SizeOf(Read(at).size);
    if (!IsPieceSize(size, capacity_ - at)) {
      return kNowhere;
    }
    at += size;
  }
  if (at != offset || !MayBeHeader(base_ + offset)) {
    return kNowhere;
  }
  const Header header = Read(offset);
  const std::uint32_t size = SizeOf(header.size);
  if (!IsInUse(header.size) || !IsPieceSize(size, capacity_ - offset) || !IsConfirmed(offset, size)) {
    return kNowhere;
  }
  return offset;
}

void RegionHeap::Free(void* piece) noexcept {
  if (piece == nullptr) {
    return;
  }
  std::uint32_t offset = OffsetOf(piece);
  if (offset == kNowhere) {
    ++misuseCount_;
    return;
  }
  Header header = Read(offset);
  std::uint32_t size = SizeOf(header.size);
  used_ -= size;
  --livePieces_;
  // Merge with the next piece and then the previous one, if they are free. In
  // the first piece, `previous` is 0, which IsPieceSize() rejects.
  size += FreeBytesAt(offset + size);
  if (IsPieceSize(header.previous, offset) && MayBeHeader(base_ + (offset - header.previous))) {
    const Header before = Read(offset - header.previous);
    // The sizes are equal only if the previous piece is free, because the size
    // of a piece in use includes kInUse.
    if (before.size == header.previous) {
      offset -= before.size;
      size += before.size;
      header.previous = before.previous;
    }
  }
  header.size = size;
  Write(offset, header);
  TellNext(offset);
  Guard(base_ + offset + kHeaderBytes, size - kHeaderBytes);
}

void* RegionHeap::Resize(void* piece, std::size_t size) noexcept {
  if (piece == nullptr) {
    return Allocate(size);
  }
  const std::uint32_t offset = OffsetOf(piece);
  if (offset == kNowhere) {
    ++misuseCount_;
    return nullptr;
  }
  if (size > capacity_) {
    ++failureCount_;
    return nullptr;
  }
  const std::size_t rounded = std::max<std::size_t>(kAlignment, (size + kAlignment - 1) / kAlignment * kAlignment);
  const auto needed = static_cast<std::uint32_t>(rounded + kOverhead);
  Header header = Read(offset);
  const std::uint32_t current = SizeOf(header.size);
  auto* bytes = static_cast<std::uint8_t*>(piece);

  // The piece can grow in place if the next piece is free.
  const std::uint32_t available = current + FreeBytesAt(offset + current);
  if (needed <= available) {
    // Absorb the next piece if it is free. Take() then frees what is left over.
    header.size = available;
    Write(offset, header);
    TellNext(offset);
    Take(offset, needed);
    const std::uint32_t now = SizeOf(Read(offset).size);
    NoteUsed(used_ - current + now);
    if (now < available) {
      Guard(base_ + offset + now + kHeaderBytes, available - now - kHeaderBytes);
    }
    Guard(bytes, now - kHeaderBytes);
    Unguard(bytes, size);
    return piece;
  }

  void* fresh = Allocate(size);
  if (fresh == nullptr) {
    return nullptr;
  }
  const std::size_t held = current - kHeaderBytes;
  Unguard(bytes, held);
  std::memcpy(fresh, piece, std::min(held, size));
  Free(piece);
  return fresh;
}

std::size_t RegionHeap::LargestFree() const noexcept {
  std::uint32_t largest = 0;
  for (std::uint32_t offset = 0; offset < capacity_;) {
    if (!MayBeHeader(base_ + offset)) {
      break;  // Something overwrote a header. IsConsistent() reports this.
    }
    const Header header = Read(offset);
    const std::uint32_t size = SizeOf(header.size);
    if (!IsPieceSize(size, capacity_ - offset)) {
      break;  // Something overwrote the size.
    }
    if (!IsInUse(header.size) && IsConfirmed(offset, size)) {
      largest = std::max(largest, size);
    }
    offset += size;
  }
  return largest > kOverhead ? largest - kOverhead : 0;
}

bool RegionHeap::IsConsistent() const noexcept {
  if (base_ == nullptr) {
    return used_ == 0 && livePieces_ == 0;
  }
  std::size_t used = 0;
  std::uint32_t live = 0;
  std::uint32_t previous = 0;
  bool previousFree = false;
  std::uint32_t offset = 0;
  while (offset < capacity_) {
    if (!MayBeHeader(base_ + offset)) {
      return false;
    }
    const Header header = Read(offset);
    const std::uint32_t size = SizeOf(header.size);
    if (!IsPieceSize(size, capacity_ - offset) || header.previous != previous) {
      return false;
    }
    if (IsInUse(header.size)) {
      used += size;
      ++live;
    } else if (previousFree) {
      return false;  // Free() merges adjacent free pieces.
    }
    previousFree = !IsInUse(header.size);
    previous = size;
    offset += size;
  }
  return offset == capacity_ && used == used_ && live == livePieces_;
}

}  // namespace bn::core
