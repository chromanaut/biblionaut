#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "font/render_check.h"

// A face of a font file kept open, whose glyphs can be drawn a batch at a
// time while something else runs. It is for finding out what FreeType's
// memory costs beside a reader: the render check's firmware keeps one open
// while the book viewer runs (app/firmware/main/render_check.h), and
// `bn-font render-check --resident` does the same on a desktop.
//
// The face draws a set of the font's glyphs, the printable ASCII characters
// and, if asked, every character from U+00A1 to U+024F that the font has,
// each as the font builder draws a glyph (fonts/glyph.h, GlyphBatch). It
// draws the set in order, around and around.
//
// FreeType's memory comes from the C library, or from a region that the
// caller provides, through a core::RegionHeap. With a region, FreeType uses
// nothing outside it, and the face reports how much of the region it needed.
// The batch's outlines and the picture come from the C library either way.
//
// One task uses a face.

namespace bn::font_tool {

struct ResidentMemory {
  // The bytes that FreeType has requested and not freed, the most that has
  // been, and how many requests were refused.
  std::size_t held = 0;
  std::size_t most = 0;
  std::size_t refused = 0;
  // With a region: the bytes of it in use, with the region heap's cost for
  // each piece, the most that has been, how far from the region's start a
  // piece has ended, and the largest request the region would grant now.
  std::size_t regionUsed = 0;
  std::size_t regionMost = 0;
  std::size_t regionReached = 0;
  std::size_t regionLargestFree = 0;
  // What the batch holds for its outlines, outside FreeType.
  std::size_t batch = 0;
};

class ResidentFace {
 public:
  ResidentFace() noexcept;
  ResidentFace(const ResidentFace&) = delete;
  ResidentFace& operator=(const ResidentFace&) = delete;
  ~ResidentFace();

  // Opens `font`, whose bytes must stay where they are, at `size` pixels per
  // em, and draws its set once, so that FreeType's hinter has examined every
  // script the set touches. `region` is the memory for FreeType, or empty
  // for the C library's. Returns false, with nothing open, if FreeType could
  // not open the font or draw the whole set.
  [[nodiscard]] bool Open(const RenderCheckFont& font, std::uint16_t size, bool latinBeyondAscii,
                          std::span<std::uint8_t> region) noexcept;
  void Close() noexcept;
  [[nodiscard]] bool IsOpen() const noexcept;

  // How many glyphs the set has, and the sum of the checksums of their
  // pictures (fonts/glyph.h, ChecksumOf), which is the same wherever the
  // pictures are.
  [[nodiscard]] std::size_t Glyphs() const noexcept;
  [[nodiscard]] std::uint32_t Checksum() const noexcept;

  struct Batch {
    std::size_t drawn = 0;
    std::size_t failed = 0;
    // The sum of the drawn pictures' checksums.
    std::uint32_t checksum = 0;
  };
  // Draws the next `count` glyphs of the set as one batch.
  Batch DrawNext(std::size_t count) noexcept;

  [[nodiscard]] ResidentMemory Memory() const noexcept;

 private:
  struct State;
  std::unique_ptr<State> state_;
};

// Writes what `memory` holds into `text` as part of a sentence, for a log
// line: "FreeType holds 39301 bytes (most 40005, refused 0), ...".
void Describe(const ResidentMemory& memory, std::span<char> text) noexcept;

}  // namespace bn::font_tool
