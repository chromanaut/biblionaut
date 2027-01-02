#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "draw/letter.h"

namespace bn::layout {

// The most glyphs of a drop cap: a letter, the quotation marks before it, and
// the combining marks after it.
inline constexpr std::size_t kMostDroppedGlyphs = 3;

// The glyphs of a drop cap from a font file, which the layout measures and the
// page drawer draws later. It has no pointers, so the font worker may close the
// file in between.
struct FileCapital {
  // A glyph's number in the font file, and its bitmap's size and position.
  struct Letter {
    std::uint32_t index = 0;
    draw::LetterMeasures ink{};
  };
  draw::FaceId face{};
  // The number of the book shaper's font, counted from 1. 0 for a built-in
  // face, which is `face`.
  std::uint8_t external = 0;
  std::uint8_t count = 0;
  std::uint16_t pixels = 0;   // Per em.
  std::uint16_t xHeight = 0;  // In pixels. 0 if the font has no x.
  bool italic = false;        // Whether the font file is an italic.
  std::array<Letter, kMostDroppedGlyphs> letters{};
};

// A piece of work on a drop cap for the font worker
// (RunFaceSource::CapitalWork() and BookShaper::CapitalWork()).
struct CapitalJob {
  enum class Action : std::uint8_t {
    kHeight,   // Replaces `height`, a text size, with the height of capitals at that size.
    kMeasure,  // Writes the glyphs of `text` to `capital`, at the size that makes capitals `height` high.
    kPaint,    // Draws the glyphs of `capital` into `picture`, one bitmap after another.
  };
  Action action;
  FileCapital& capital;
  // In 64ths of a pixel.
  std::uint32_t height = 0;
  std::string_view text;
  std::span<std::uint8_t> picture;
};
}  // namespace bn::layout
