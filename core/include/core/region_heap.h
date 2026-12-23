#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// Defined in a build with AddressSanitizer, where the heap poisons the
// memory it has not allocated (see below).
#if defined(__SANITIZE_ADDRESS__)
#define BN_REGION_HEAP_GUARDS 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define BN_REGION_HEAP_GUARDS 1
#endif
#endif

namespace bn::core {

// A heap inside one block of memory that the caller provides. It allocates,
// frees and resizes pieces of that block, as malloc, free and realloc do,
// and it never touches the general heap.
//
// It is for code that needs those three calls, which in practice means
// libraries written in C. The library gets this heap in place of the
// general heap, so the most memory it can allocate is a size chosen
// beforehand, and any fragmentation it causes stays inside the region. When
// the region is full, a request fails, as malloc may fail, and the library
// handles that as it would with the real malloc.
//
// A piece costs kOverhead bytes beyond its own size rounded up to
// kAlignment. Allocation walks the pieces and uses the first fit: fast for
// the tens or hundreds of pieces a parser keeps, and not meant for many
// more. A freed piece merges at once with any free space next to it.
//
// Freeing or resizing a piece also walks the pieces, up to the one the
// pointer names: the walk is how the heap confirms that the pointer is a
// piece. The bytes at the pointer cannot confirm it, because a piece that
// merged into free space leaves its old header inside that space, and the
// holder of a piece may write anything there. So the heap rejects and
// counts a library's mistake with a pointer (freed twice, kept across a
// reset, or pointing into the middle of something) in every build, and the
// mistake cannot make the heap allocate memory it does not have.
//
// Each piece's size is in its own record and in the record of the piece after
// it. The heap allocates, frees, resizes or merges a piece only where the two
// agree. So where a library writes past the end of its piece, or before the
// start of it, and changes one of the two sizes, the heap treats the piece of
// that size as in use until the next reset, and still writes nothing outside
// the region. It cannot detect every such write: one that changes only the mark
// that a piece is in use, for example, leaves both sizes as they were.
//
// The counters let the caller check the chosen size: HighWater() reports
// how close the heap's user came to the limit, and FailureCount() whether
// the heap ever rejected a request.
//
// In a build with AddressSanitizer, the heap poisons everything in the
// region that it has not allocated, and follows each piece with eight
// poisoned bytes, so AddressSanitizer catches a library that runs past the
// end of what it requested, as it would on the general heap.
//
// Not thread safe: a region heap belongs to one task.
class RegionHeap {
 public:
  // Every piece starts at a multiple of this. It is enough for anything
  // made of integers of up to 64 bits and pointers.
  static constexpr std::size_t kAlignment = 8;

  // The bytes a piece uses in the region beyond its size rounded up.
#if defined(BN_REGION_HEAP_GUARDS)
  static constexpr std::size_t kOverhead = 16;
#else
  static constexpr std::size_t kOverhead = 8;
#endif

  // `memory` must stay alive, and nothing else may use it, for as long as
  // the heap exists. With less than a few dozen bytes, the heap rejects
  // every request.
  explicit RegionHeap(std::span<std::uint8_t> memory) noexcept;

  RegionHeap(const RegionHeap&) = delete;
  RegionHeap& operator=(const RegionHeap&) = delete;
  ~RegionHeap();

  // Allocates `size` bytes, or returns nullptr if they do not fit anywhere.
  // A request for 0 bytes still returns a piece, of the smallest size.
  // Where something has overwritten a piece's record, it searches no
  // further than the first piece whose size is one that no piece there can
  // have, or the first free piece that is big enough but whose size the two
  // records do not agree on, and returns nullptr if nothing before it fits.
  [[nodiscard]] void* Allocate(std::size_t size) noexcept;

  // Frees a piece. Does nothing for nullptr, or for anything that is not a
  // piece in use (MisuseCount() counts those). The heap cannot distinguish
  // one mistake from correct use: once a freed piece's place has been
  // allocated again, the old pointer names a piece in use. A piece whose size
  // is overwritten, in either of the two records that hold it, counts as a
  // mistake too, and stays in use.
  void Free(void* piece) noexcept;

  // Resizes a piece to `size` bytes, keeping its contents up to the shorter
  // of the two lengths, and returns its new address: the same address if
  // it could stay in place. Returns nullptr, leaving the piece unchanged,
  // if there is no room. Given nullptr, it behaves as Allocate().
  [[nodiscard]] void* Resize(void* piece, std::size_t size) noexcept;

  // Frees every piece at once. Pointers into the heap become invalid.
  void Reset() noexcept;

  // Bytes of the region that can be allocated, overhead included.
  std::size_t Capacity() const noexcept { return capacity_; }
  // Bytes used by the pieces in use, their overhead included.
  std::size_t Used() const noexcept { return used_; }
  // The most Used() has ever been, across resets; and the most it has
  // been since the last reset.
  std::size_t HighWater() const noexcept { return highWater_; }
  std::size_t HighWaterSinceReset() const noexcept { return highWaterSinceReset_; }
  // The largest size Allocate() would accept now.
  std::size_t LargestFree() const noexcept;
  std::uint32_t LivePieces() const noexcept { return livePieces_; }
  // Requests rejected for lack of room.
  std::uint32_t FailureCount() const noexcept { return failureCount_; }
  // Calls to Free() or Resize() with something that was not a piece in use.
  std::uint32_t MisuseCount() const noexcept { return misuseCount_; }

  // Whether the heap's own records agree with one another. They always
  // should. False means that something wrote where it should not have. For
  // tests, and for assertions around untrusted code.
  bool IsConsistent() const noexcept;

 private:
  // The header in front of every piece, free or in use.
  struct Header {
    std::uint32_t size = 0;      // Of the piece with this header; the lowest bit is set if it is in use.
    std::uint32_t previous = 0;  // Size of the piece before this one; 0 for the first.
  };

  Header Read(std::uint32_t offset) const noexcept;
  void Write(std::uint32_t offset, Header header) noexcept;
  // Whether the piece after the one at `offset` records `size` for it too, or
  // the region ends there. `size` must be a size that a piece there can have.
  bool IsConfirmed(std::uint32_t offset, std::uint32_t size) const noexcept;
  // The size of the free piece at `offset`. 0 if the region ends there, if the
  // piece there is in use, and if its record has been overwritten.
  std::uint32_t FreeBytesAt(std::uint32_t offset) const noexcept;
  // The offset of the header of the piece that starts at `piece`, or
  // kNowhere if no piece in use starts there, or its size is not confirmed.
  // Found by walking the pieces from the first.
  std::uint32_t OffsetOf(const void* piece) const noexcept;
  // Marks the piece at `offset` in use and leaves it exactly `needed` bytes
  // long, making the remainder a free piece if the remainder is big enough
  // to be one. The piece must have at least `needed` bytes.
  void Take(std::uint32_t offset, std::uint32_t needed) noexcept;
  // Writes the size of the piece at `offset` into the header of the piece
  // after it.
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
