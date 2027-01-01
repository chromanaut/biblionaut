#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// Defined in a build with AddressSanitizer, in which the heap poisons the
// memory that is not allocated.
#if defined(__SANITIZE_ADDRESS__)
#define BN_REGION_HEAP_GUARDS 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define BN_REGION_HEAP_GUARDS 1
#endif
#endif

namespace bn::core {

// A heap inside one block of memory that the caller provides. It allocates,
// frees, and resizes *pieces* of that block, like malloc, free, and realloc.
// Use it for C libraries that need those calls. It limits how much memory the
// library can use, and keeps fragmentation out of the general heap. If the
// block has no room, a request fails, as malloc can.
//
// Each piece costs kOverhead bytes, and the heap rounds its size up to
// kAlignment. Allocate(), Free(), and Resize() walk the list of pieces, and
// Allocate() uses the first free piece that is large enough. That is fast
// enough for the hundreds of pieces that a parser keeps, but not for many more.
//
// The heap rejects and counts an invalid pointer in Free() and Resize()
// (MisuseCount()), such as a piece that is already free. It also stores the
// size of each piece twice. If a stray write makes the two sizes differ, the
// heap treats that piece as in use until Reset(), and still writes nothing
// outside the block. It cannot detect every stray write.
//
// In a build with AddressSanitizer, the heap poisons all memory that is not
// allocated, and adds eight poisoned bytes after each piece. AddressSanitizer
// then reports a library that writes past the end of a piece.
//
// HighWater() and FailureCount() show whether the block is large enough.
//
// Used by one task.
class RegionHeap {
 public:
  // Every piece starts at a multiple of this, which is enough for pointers and
  // for integers of up to 64 bits.
  static constexpr std::size_t kAlignment = 8;

  // How many bytes a piece uses in addition to its rounded size.
#if defined(BN_REGION_HEAP_GUARDS)
  static constexpr std::size_t kOverhead = 16;
#else
  static constexpr std::size_t kOverhead = 8;
#endif

  // `memory` must outlast the heap, and nothing else may use it. If it is
  // smaller than a few dozen bytes, the heap rejects every request.
  explicit RegionHeap(std::span<std::uint8_t> memory) noexcept;

  RegionHeap(const RegionHeap&) = delete;
  RegionHeap& operator=(const RegionHeap&) = delete;
  ~RegionHeap();

  // Allocates `size` bytes. Returns nullptr if no free piece is large enough. A
  // request for 0 bytes returns a piece of the smallest size. The search fails
  // at a piece whose size is impossible, and at a free piece that is large
  // enough but whose two sizes differ.
  [[nodiscard]] void* Allocate(std::size_t size) noexcept;

  // Frees a piece. Ignores nullptr. Ignores and counts any other pointer that
  // is not a piece in use, and a piece whose size was overwritten
  // (MisuseCount()). It cannot detect a pointer to a freed piece if a new piece
  // starts at the same address.
  void Free(void* piece) noexcept;

  // Resizes a piece to `size` bytes, and keeps its contents up to the smaller
  // of the two sizes. Returns its address, which may be new. Returns nullptr,
  // and leaves the piece unchanged, if there is no room. If `piece` is nullptr,
  // this is Allocate().
  [[nodiscard]] void* Resize(void* piece, std::size_t size) noexcept;

  // Frees every piece. Pointers into the heap become invalid.
  void Reset() noexcept;

  // The size of the region that the heap manages, in bytes, including overhead.
  std::size_t Capacity() const noexcept { return capacity_; }
  // The size of the pieces in use, in bytes, including overhead.
  std::size_t Used() const noexcept { return used_; }
  // The largest Used() since the heap was constructed, and since the last
  // Reset().
  std::size_t HighWater() const noexcept { return highWater_; }
  std::size_t HighWaterSinceReset() const noexcept { return highWaterSinceReset_; }
  // Returns the largest size that Allocate() would accept now.
  std::size_t LargestFree() const noexcept;
  std::uint32_t LivePieces() const noexcept { return livePieces_; }
  // The number of requests that failed because there was no room.
  std::uint32_t FailureCount() const noexcept { return failureCount_; }
  // The number of calls to Free() or Resize() with a pointer that was not a
  // piece in use, or with a piece whose size was overwritten.
  std::uint32_t MisuseCount() const noexcept { return misuseCount_; }

  // Returns whether the heap's records agree with each other. If they do not,
  // something wrote outside its memory. For tests, and for assertions after
  // calls to untrusted code.
  bool IsConsistent() const noexcept;

 private:
  // The header before every piece, free or in use.
  struct Header {
    std::uint32_t size = 0;      // The size of this piece. The lowest bit is set if it is in use.
    std::uint32_t previous = 0;  // The size of the previous piece, and 0 in the first piece.
  };

  Header Read(std::uint32_t offset) const noexcept;
  void Write(std::uint32_t offset, Header header) noexcept;
  // Returns whether the next piece also records `size` as the size of the piece
  // at `offset`. Also returns true if the region ends after that piece. `size`
  // must pass IsPieceSize() at `offset`.
  bool IsConfirmed(std::uint32_t offset, std::uint32_t size) const noexcept;
  // Returns the size of the free piece at `offset`, or 0 if the region ends
  // there, the piece is in use, or its record was overwritten.
  std::uint32_t FreeBytesAt(std::uint32_t offset) const noexcept;
  // Returns the offset of the header of the piece in use that starts at
  // `piece`. Returns kNowhere if there is no such piece, or if its size is not
  // confirmed.
  std::uint32_t OffsetOf(const void* piece) const noexcept;
  // Marks the piece at `offset` as in use, and shortens it to `needed` bytes if
  // the rest is large enough for a free piece. The piece must have at least
  // `needed` bytes.
  void Take(std::uint32_t offset, std::uint32_t needed) noexcept;
  // Writes the size of the piece at `offset` into the header of the next piece.
  void TellNext(std::uint32_t offset) noexcept;
  void NoteUsed(std::size_t used) noexcept;

  std::uint8_t* base_ = nullptr;
  std::uint32_t capacity_ = 0;
  std::size_t used_ = 0;
  std::size_t highWater_ = 0;
  std::size_t highWaterSinceReset_ = 0;
  std::uint32_t livePieces_ = 0;
  std::uint32_t failureCount_ = 0;
  std::uint32_t misuseCount_ = 0;
};

}  // namespace bn::core
