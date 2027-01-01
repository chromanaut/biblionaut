#pragma once

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "desk_fixture.h"
#include "draw/font.h"
#include "font_image.h"
#include "ui/glyph_panel.h"

// Reads the text of a screen back from the glyphs that the screen drew.

namespace bn::test {

// The first and the last printable character of ASCII except the space.
inline constexpr char kFirstPrintable = '!';
inline constexpr char kLastPrintable = '~';

// Returns a fonts image of TestFaces() in which every printable character of
// ASCII has its own bitmap in the serif and the sans.
inline std::vector<std::uint8_t> ReadableImage() {
  std::vector<ImageFace> faces = TestFaces();
  for (ImageFace& face : faces) {
    if (face.role != kSerif && face.role != kSans) {
      continue;
    }
    const auto advance = static_cast<std::uint16_t>(face.size * 2);
    const auto width = static_cast<std::uint8_t>(WidthIn(face.style, face.size));
    const auto height = static_cast<std::uint8_t>(HeightIn(face.role, face.size));
    for (char letter = kFirstPrintable; letter <= kLastPrintable; ++letter) {
      face.glyphs.try_emplace(static_cast<std::uint32_t>(letter), Block(advance, width, height, 3));
    }
  }
  return FontImageBytes(faces);
}

// Returns `text` without its spaces, which draw nothing.
inline std::string WithoutSpaces(std::string_view text) {
  std::string letters;
  for (const char letter : text) {
    if (letter != ' ') {
      letters += letter;
    }
  }
  return letters;
}

// Returns the characters of the glyphs in `placed`, in the order in which the
// screen placed them, with a "?" for each glyph that `image` does not have for
// a printable ASCII character.
inline std::string TextOf(std::span<const ui::GlyphPanel::Placed> placed, std::span<const std::uint8_t> image) {
  draw::FontImage fonts;
  EXPECT_EQ(fonts.Open(image), draw::FontStatus::kOk);
  std::map<std::uint32_t, char> letters;
  for (std::size_t face = 0; face < fonts.Faces(); ++face) {
    for (char letter = kFirstPrintable; letter <= kLastPrintable; ++letter) {
      draw::Glyph glyph;
      if (fonts.FaceAt(face).Find(static_cast<std::uint32_t>(letter), glyph)) {
        letters.try_emplace(glyph.pictureAt, letter);
      }
    }
  }
  std::string text;
  for (const ui::GlyphPanel::Placed& one : placed) {
    if (one.kind == ui::GlyphPanel::Placed::Kind::kGlyph) {
      const auto found = letters.find(one.picture);
      text += found == letters.end() ? '?' : found->second;
    }
  }
  return text;
}

}  // namespace bn::test
