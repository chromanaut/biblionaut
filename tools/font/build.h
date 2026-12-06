#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "font/preset.h"

// Makes the fonts image that draw/font.h reads, from a preset's font files,
// drawing each glyph with FreeType.
//
// Each face of the preset is drawn at each size. A glyph's picture is
// FreeType's, with light hinting (which moves outlines up and down to the
// pixels, and not across), its 256 grays made four levels of ink; in a face
// that is not italic, its vertical stems are lined up with the pixels
// across first (font/stems.h), and its record says how far that moved its
// sides, for the pen's step to take in; but not in a font whose letters
// are all one width, which keeps them so, each letter the same number of
// pixels after the one before, its columns lined up. Its advance is the
// outline's, in quarters of a pixel, so that the widths of a line's
// characters add up to what the face says the line is wide, at any size.
// Glyph 0 of each face is the font's own glyph for what it lacks.
//
// The fallback may be named more than once for a style (font/preset.h):
// its face is the first file's, with its measures, its lines, its glyph 0,
// its kerning and its ligatures, and a character that font has no glyph
// for is drawn from the first of the others that has one, at the same
// size, and is neither kerned nor joined with anything.
//
// A face is kerned as its font is (font/kerning.h says what is read of a
// font's kerning, and what is left out): each pair to the nearest quarter of
// a pixel at the face's size, so a pair kerned by less than an eighth of a
// pixel there is not kerned in that face. A face whose font has no kerning,
// as a monospace font has none, has none.
//
// A face has the ligatures its font makes of its own accord (font/ligatures.h
// says what is read of them), of two glyphs or three. The glyph that stands
// for one is drawn with the face's others if no character has it, after
// all of those, and is kerned as the font kerns it.
//
// Where the preset asks for them, a face of the serif or the sans has its
// font's small capitals of the letters a to z it draws, and its font's
// old-style figures of the figures 0 to 9 it draws, those its font has, as
// characters of their own (font/small_capitals.h), drawn and kerned as its
// other characters are.
//
// A face has its font's underline and strike-out: where the top of each is
// and how thick, as the font's tables `post` and `OS/2` say in its units,
// each put to the nearest pixel at the face's size, a half going up, and a
// line that is thick at all a pixel thick at the least. A line the font
// says is nothing thick, or has no table for, is 0 thick: the image says
// nothing of it.
//
// Where the preset asks for outlines, each style of the serif, the sans and
// the fallback has a face of them besides, and a monospace face none, from
// the same file: the font's own outline of each
// character asked for that it has one of, in its own units and not moved
// to any pixels, with how far it moves the pen; and the font's measures in
// those units. How high its capitals are is what the font says, or how high
// its H is where it says nothing. A glyph whose outline is more than an
// image holds of one is left out, and counted. A font whose glyphs are
// pictures has no face of outlines.

namespace bn::font_tool {

// What went into one face of the image.
struct BuiltFace {
  draw::FaceRole role = draw::FaceRole::kSerif;
  std::uint8_t style = 0;
  std::uint16_t size = 0;
  std::size_t glyphs = 0;   // Glyph 0 among them.
  std::size_t lacking = 0;  // Characters asked for that the font has no glyph for, nor any that lends to it.
  std::size_t lent = 0;     // Of its glyphs, those drawn from the fonts named after its own.
  std::size_t pictureBytes = 0;
  std::int16_t ascent = 0;
  std::int16_t descent = 0;
  std::uint16_t lineHeight = 0;
  std::uint16_t xHeight = 0;
  // Its lines, as the image has them (draw::FaceLines).
  std::int16_t underline = 0;
  std::uint16_t underlineThickness = 0;
  std::int16_t strikeout = 0;
  std::uint16_t strikeoutThickness = 0;
  // Its kerning: whether it has any in the image, how many pairs of its
  // glyphs are kerned, and how many classes its glyphs are in as the first
  // of two and as the second. A face with more classes than an image holds
  // has the last three and is not kerned.
  bool kerned = false;
  std::size_t kernedPairs = 0;
  std::size_t kernFirsts = 0;
  std::size_t kernSeconds = 0;
  // What its font has of kerning that was left out: lookups that look at
  // more than two glyphs, and pairs that adjust more than an advance.
  std::size_t kernLookupsLeftOut = 0;
  std::size_t kernAdjustmentsLeftOut = 0;
  // Its ligatures: how many it has, how many of its glyphs are there only
  // to stand for one (`glyphs` counts them), and how many of its font's
  // were left out: what the font keeps with them that is not a ligature,
  // and ligatures an image cannot hold.
  std::size_t ligatures = 0;
  std::size_t ligatureGlyphs = 0;
  std::size_t ligaturesLeftOut = 0;
  // How many of its characters are small capitals, and how many old-style
  // figures (font/small_capitals.h).
  std::size_t smallCapitals = 0;
  std::size_t oldstyleFigures = 0;
  // How many of its glyphs had stems lined up with the pixels
  // (font/stems.h): none in an italic face.
  std::size_t stemsLinedUp = 0;
};

// What went into one face of outlines.
struct BuiltOutlines {
  draw::FaceRole role = draw::FaceRole::kSerif;
  std::uint8_t style = 0;
  std::uint16_t units = 0;
  std::size_t glyphs = 0;
  std::size_t lacking = 0;  // Characters asked for that the font has no glyph for.
  std::size_t leftOut = 0;  // Glyphs whose outlines are more than an image holds of one.
  std::size_t points = 0;
  std::size_t outlineBytes = 0;
  std::int16_t ascent = 0;
  std::int16_t descent = 0;
  std::uint16_t capHeight = 0;
  std::uint16_t xHeight = 0;
};

struct Built {
  bool ok = false;
  std::string error;  // If not: what went wrong, and with which file.
  std::vector<std::uint8_t> image;
  std::vector<BuiltFace> faces;
  std::vector<BuiltOutlines> outlines;
  // What was done instead of what the preset asked: a style it does not
  // name, for one.
  std::vector<std::string> warnings;
};

Built BuildImage(const Preset& preset);

// A glyph as FreeType draws it from a font file at a size, with nothing
// moved to the pixels: so that a letter filled from an image's outline
// (draw/letter.h) can be set beside the same letter drawn another way.
struct DrawnLetter {
  bool ok = false;
  std::string error;
  int width = 0;
  int height = 0;
  int left = 0;                   // Pixels from the pen to the picture's left edge,
  int top = 0;                    // and from the baseline up to its top row.
  std::vector<std::uint8_t> ink;  // A byte a pixel, rows from the top: 0 for paper to 3 for full ink.
};

// `size` is in pixels to the em, and need not be a whole number.
DrawnLetter DrawWithFreeType(const std::string& fontPath, std::uint32_t codePoint, double size);

}  // namespace bn::font_tool
