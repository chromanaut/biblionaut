#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "draw/letter.h"

namespace bn::layout {

inline constexpr std::size_t kMostDroppedGlyphs = 3;

// Keep the file selection and geometry between layout and painting.
// None of this points into a font mapping or the temporary worker.
struct FileCapital {
  struct Letter {
    std::uint32_t index = 0;
    draw::LetterMeasures ink{};
  };
  draw::FaceId face{};
  std::uint8_t external = 0;  // One-based book font slot, or zero for a built-in face.
  std::uint8_t count = 0;
  std::uint16_t pixels = 0;
  std::array<Letter, kMostDroppedGlyphs> letters{};
};

struct CapitalJob {
  enum class Action : std::uint8_t { kHeight, kMeasure, kPaint };
  Action action;
  FileCapital& capital;
  // Height in 26.6 pixels. kHeight converts the body's em size to
  // cap height. kMeasure takes the target after adding whole lines.
  std::uint32_t height = 0;
  std::string_view text;
  std::span<std::uint8_t> picture;
};
}  // namespace bn::layout
