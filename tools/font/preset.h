#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "draw/font.h"

// A preset: which font file each face of the fonts image is drawn from, and
// at which sizes. It is a text file, a line to each thing it says, anything
// from a `#` to the end of a line passed over:
//
//   sizes 26 30 34
//   serif regular      Fonts/Serif-Regular.ttf
//   serif bold-italic  /Library/Fonts/Serif-BoldItalic.ttf
//   mono bold          Mono-Bold.ttf
//   characters U+0020-U+007E U+00A0
//   characters default U+2070-U+209F
//   outlines capitals U+0061-U+007A
//   small-capitals
//   oldstyle-figures
//
// A face's line is its role (serif, sans, mono or fallback), its style
// (regular, italic, bold or bold-italic) and the file, which is the rest of
// the line and may have spaces in it; a file named without a leading `/` is
// found from the folder the preset is in. A face is named once, but for the
// fallback, which may be named more than once for a style: its face is
// drawn from the first of those files, and a character that file lacks
// from the first after it that has it. `sizes` are the steps of the size
// ladder, in pixels to the em: every face is drawn at each. `characters`,
// which may be given more than once, are the code points that are drawn,
// one or a range, written U+ and hexadecimal, or `default` for the set
// drawn when a preset names none (DefaultCharacters()). `outlines`, which may
// be given more than once too, are the code points whose outlines the image
// has besides, for every style of the serif, the sans and the fallback
// that it has a face of, from the same file: written as characters are, or
// `capitals` for the capitals a paragraph may begin with
// (DefaultOutlines()). A monospace face has none. Without it an image has
// no outlines. `small-capitals`, by itself on its line, has each face of
// the serif and the sans draw its font's small capitals of the letters a
// to z besides, those of them it draws and its font has, as the characters
// U+F761 to U+F77A (font/small_capitals.h); a monospace face and the
// fallback have none. `oldstyle-figures`, by itself on its line, has each
// face of the serif and the sans draw its font's old-style figures of 0 to
// 9 besides, likewise, as the characters U+F730 to U+F739.
//
// `bn-font build` takes several presets and reads them as one
// (ReadPresets()), and with `--fonts FOLDER` finds the files of all of them
// from that folder and not from each preset's own.

namespace bn::font_tool {

struct FaceFile {
  draw::FaceRole role = draw::FaceRole::kSerif;
  std::uint8_t style = 0;  // draw::kBold, draw::kItalic.
  std::string path;
  std::size_t line = 0;  // Where in the preset it was named.
};

// Code points from the first to the last, both in.
using CodePoints = std::pair<std::uint32_t, std::uint32_t>;

struct Preset {
  bool ok = false;
  std::string error;  // If not: what is wrong, with the line it is on.
  std::vector<std::uint16_t> sizes;
  std::vector<FaceFile> faces;
  std::vector<CodePoints> characters;
  std::vector<CodePoints> outlines;
  bool smallCapitals = false;
  bool oldstyleFigures = false;
};

// Reads code points as a preset writes them: U+0041 for one, or
// U+0041-U+005A for those from the first to the last. False if `text` is
// neither.
bool ReadCodePoints(std::string_view text, CodePoints& codePoints);

// Reads a preset. `folder` is where files not named from `/` are found.
Preset ReadPreset(std::string_view text, std::string_view folder);

// The text of one preset file, what to call it when something in it is
// wrong, and where its files not named from `/` are found.
struct PresetText {
  std::string name;
  std::string text;
  std::string folder;
};

// Reads several presets as one: the sizes of all of them, the faces of all
// of them, and the characters of all of them. So a preset can be kept in
// parts (the sizes, a family's faces, a monospace face) that are put
// together when an image is built. A face named in two of them is wrong, as
// it is in one.
Preset ReadPresets(std::span<const PresetText> presets);

// The characters drawn when a preset names none: Latin with its
// extensions, the phonetic alphabet, the marks set over letters, Greek
// (polytonic too) and Cyrillic, the punctuation, currency, letterlike
// symbols, number forms, arrows and mathematical operators, the ligatures
// of the alphabetic presentation forms, and the replacement character,
// U+FFFD, which text is drawn with where its bytes are not UTF-8.
const std::vector<CodePoints>& DefaultCharacters();

// What `outlines capitals` names: the capital letters of the Latin, Greek
// and Cyrillic alphabets, those of U+0041 to U+024F and U+0370 to U+052F;
// the marks that may stand before a capital that is dropped, which are the
// quotation marks and the marks Spanish opens a sentence with; and the
// digits. A chapter may say that a letter of U+1E00 to U+1FFF is such a
// capital too (the Latin of Vietnamese and others, and Greek with its old
// accents): those are not among these, being as many bytes again, and a
// preset that wants them names them.
const std::vector<CodePoints>& DefaultOutlines();

// The names used for a role and a style in a preset, and in what bn-font
// says.
std::string_view RoleName(draw::FaceRole role);
std::string_view StyleName(std::uint8_t style);

}  // namespace bn::font_tool
