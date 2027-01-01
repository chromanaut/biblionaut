#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "draw/font.h"

// A preset: which font file each face of the fonts image is rasterized
// from, and at which sizes. It is a text file with one setting per line, and
// the parser ignores everything from a `#` to the end of a line:
//
//   sizes 26 30 34
//   family serif My Serif
//   serif regular      Fonts/Serif-Regular.ttf
//   serif bold-italic  /Library/Fonts/Serif-BoldItalic.ttf
//   mono bold          Mono-Bold.ttf
//   characters U+0020-U+007E U+00A0
//   characters default U+2070-U+209F
//   outlines capitals U+0061-U+007A
//   small-capitals
//   oldstyle-figures
//
// A family line names the following faces of that role in this file. Every
// named family needs a regular face. The first family of a role supplies
// the default. The optional ui faces only supply screen text. They use
// the sizes on ui-sizes lines when present, or the reading sizes otherwise.
//
// A face's line holds its role (serif, sans, mono, fallback or ui), its style
// (regular, italic, bold or bold-italic) and the file, which is the rest of
// the line and may contain spaces. A file named without a leading `/` is
// relative to the preset's folder. A preset names each face once, except the
// fallback, which it may name more than once for a style. The fallback face
// is then rasterized from the first of those files, and a character that
// file lacks from the first later file that has it. `sizes` lists the steps
// of the size ladder, in pixels per em: every reading face uses each size.
// `characters`, which may appear more than once, lists the code points to
// draw, each a single code point or a range written as U+ and hexadecimal,
// or `default` for the set drawn when a preset names none
// (DefaultCharacters()). `outlines`, which may also appear more than once,
// lists the code points whose outlines the image also stores, from the same
// file, for every style of the serif, the sans and the fallback that the
// image has a face of. They are written as for `characters`, or as
// `capitals` for the capitals a paragraph may begin with (DefaultOutlines()).
// Monospace and ui faces have no outlines. Without an `outlines` line, an image has
// no outlines. `small-capitals`, alone on its line, makes each face of the
// serif and the sans also draw its font's small capitals of the letters a to
// z, those that the face draws and its font has, as the characters U+F761 to
// U+F77A (font/small_capitals.h); a monospace face and the fallback have
// none. `oldstyle-figures`, alone on its line, likewise makes each face of
// the serif and the sans also draw its font's old-style figures 0 to 9, as
// the characters U+F730 to U+F739.
//
// `bn-font build` accepts several presets and reads them as one
// (ReadPresets()). With `--fonts FOLDER`, it finds the files of all of them
// relative to that folder instead of each preset's own folder.

namespace bn::font_tool {

inline constexpr std::uint16_t kSmallestSize = 6;
inline constexpr std::uint16_t kLargestSize = 96;

struct FaceFile {
  draw::FaceRole role = draw::FaceRole::kSerif;
  std::uint8_t style = 0;  // draw::kBold, draw::kItalic.
  std::string path;
  std::uint8_t family = 0;
  std::size_t line = 0;  // The preset's line that names it.
};

// Code points from the first to the last, inclusive.
using CodePoints = std::pair<std::uint32_t, std::uint32_t>;

struct NamedFamily {
  draw::FamilyId id;
  std::string name;
};

struct Preset {
  bool ok = false;
  std::string error;  // If not: what is wrong, with the line it is on.
  std::vector<std::uint16_t> sizes;
  std::vector<std::uint16_t> uiSizes;
  std::vector<NamedFamily> families;
  std::vector<FaceFile> faces;
  std::vector<CodePoints> characters;
  std::vector<CodePoints> outlines;
  bool runtimeReading = false;
  bool smallCapitals = false;
  bool oldstyleFigures = false;
};

// Reads code points as a preset writes them: U+0041 for one, or
// U+0041-U+005A for those from the first to the last. False if `text` is
// neither.
bool ReadCodePoints(std::string_view text, CodePoints& codePoints);

// Reads a preset. File names without a leading `/` are relative to `folder`.
Preset ReadPreset(std::string_view text, std::string_view folder);

// The text of one preset file, the name that its error messages use for it, and
// the folder that its file names not beginning with `/` are relative to.
struct PresetText {
  std::string name;
  std::string text;
  std::string folder;
};

// Reads several presets as one, combining the sizes, the faces and the
// characters of all of them. So a preset can be kept in parts (the sizes, a
// family's faces, a monospace face) that are combined when an image is
// built. A face named in two of them is an error, as it is when one preset
// names it twice.
Preset ReadPresets(std::span<const PresetText> presets);

// Replace one or both reading families in the built-in preset. Each
// replacement must name all four styles. Reports errors in preset.error.
bool ReplaceReadingFamilies(Preset& preset, std::string_view text, std::string_view folder);

// The characters drawn when a preset names none: Latin with its
// extensions, the phonetic alphabet, the combining diacritical marks, Greek
// (polytonic too) and Cyrillic, the punctuation, currency, letterlike
// symbols, number forms, arrows and mathematical operators, the ligatures
// of the alphabetic presentation forms, and the replacement character,
// U+FFFD, which is drawn in place of bytes that are not valid UTF-8.
const std::vector<CodePoints>& DefaultCharacters();

// What `outlines capitals` names. It includes the capital letters of the
// Latin, Greek and Cyrillic alphabets in U+0041 to U+024F and U+0370 to
// U+052F, the marks that may stand before a drop cap (the quotation marks
// and the marks that open a Spanish sentence), and the digits. A chapter may
// also make a letter of U+1E00 to U+1FFF a drop cap (the Latin of Vietnamese
// and other languages, and Greek with its historic accents). This set leaves
// those letters out, because they would take as many bytes again, and a
// preset that wants them names them.
const std::vector<CodePoints>& DefaultOutlines();

// The names of a role and a style in a preset and in bn-font's output.
std::string_view RoleName(draw::FaceRole role);
std::string_view StyleName(std::uint8_t style);

}  // namespace bn::font_tool
