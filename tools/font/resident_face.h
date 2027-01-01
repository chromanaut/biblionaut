#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "font/render_check.h"

// A face that stays open, to measure how much memory FreeType needs for it. The
// `region` run of the render check and `bn-font render-check --resident` use it
// (docs/render-check.md). The book viewer opens a face for each job instead.
//
// The face draws a set of glyphs in batches (fonts::GlyphBatch), and continues
// at the first glyph after it draws the last. The set is the printable ASCII
// characters, and on request also the characters from U+00A1 to U+024F that the
// font has.
//
// If the caller provides a region, FreeType allocates only from that region,
// and otherwise from the C library. The batch's outlines and the bitmap always
// come from the C library.
//
// Only one task may use a ResidentFace.

namespace bn::font_tool {

struct ResidentMemory {
  std::size_t held = 0;     // The bytes that FreeType has allocated now.
  std::size_t most = 0;     // The highest value of `held` so far.
  std::size_t refused = 0;  // The number of allocations that failed.
  // If FreeType has no region, these four are 0.
  std::size_t regionUsed = 0;         // The bytes in use, including the overhead of core::RegionHeap.
  std::size_t regionMost = 0;         // The highest value of `regionUsed` so far.
  std::size_t regionReached = 0;      // The end of the highest allocation so far, from the region's start.
  std::size_t regionLargestFree = 0;  // The largest allocation that would succeed now.
  // The memory of the batch, which does not belong to FreeType.
  std::size_t batch = 0;
};

class ResidentFace {
 public:
  ResidentFace() noexcept;
  ResidentFace(const ResidentFace&) = delete;
  ResidentFace& operator=(const ResidentFace&) = delete;
  ~ResidentFace();

  // Opens `font` at `size` pixels per em, and draws the set once, so that
  // FreeType has all of the tables that the set needs. The font's bytes and
  // `region` must outlast the open face. If `region` is empty, FreeType's
  // memory comes from the C library. On failure, returns false and leaves the
  // face closed.
  [[nodiscard]] bool Open(const RenderCheckFont& font, std::uint16_t size, bool latinBeyondAscii,
                          std::span<std::uint8_t> region) noexcept;
  void Close() noexcept;
  [[nodiscard]] bool IsOpen() const noexcept;

  // The number of glyphs in the set, and the sum of their checksums
  // (fonts::ChecksumOf()), which is the same on every device that draws them
  // correctly.
  [[nodiscard]] std::size_t Glyphs() const noexcept;
  [[nodiscard]] std::uint32_t Checksum() const noexcept;

  struct Batch {
    std::size_t drawn = 0;
    std::size_t failed = 0;
    // The sum of the glyphs' checksums.
    std::uint32_t checksum = 0;
  };
  // Draws the next `count` glyphs of the set in one batch.
  Batch DrawNext(std::size_t count) noexcept;

  [[nodiscard]] ResidentMemory Memory() const noexcept;

 private:
  struct State;
  std::unique_ptr<State> state_;
};

// Writes `memory` into `text` for a log line: "FreeType holds 39301 bytes (most
// 40005, refused 0), ...".
void Describe(const ResidentMemory& memory, std::span<char> text) noexcept;

}  // namespace bn::font_tool
