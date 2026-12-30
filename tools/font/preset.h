#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "draw/font.h"

// A preset names the font file of each face of a fonts image, the sizes, and
// the characters (docs/fonts.md). It is a text file with one setting on each
// line. A `#` begins a comment:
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
// The line of a face has its role (serif, sans, mono, fallback, or ui), its
// style (regular, italic, bold, or bold-italic), and its file, whose path can
// contain spaces. The members of Preset describe the other settings.

namespace bn::font_tool {

inline constexpr std::uint16_t kSmallestSize = 6;
inline constexpr std::uint16_t kLargestSize = 96;

struct FaceFile {
  draw::FaceRole role = draw::FaceRole::kSerif;
  std::uint8_t style = 0;  // draw::kBold and draw::kItalic.
  std::string path;
  std::uint8_t family = 0;
  std::size_t line = 0;  // The line of the preset that names the file.
};

// The first and the last of a range of code points.
using CodePoints = std::pair<std::uint32_t, std::uint32_t>;

struct NamedFamily {
  draw::FamilyId id;
  std::string name;
};

struct Preset {
  bool ok = false;
  std::string error;  // If `ok` is false, the reason, with the line that is wrong if there is one.
  // `sizes`, in pixels per em, sorted. Every face has each of these sizes,
  // except that the interface faces use `ui-sizes` if the preset has any.
  std::vector<std::uint16_t> sizes;
  std::vector<std::uint16_t> uiSizes;
  // `family` names the serif or sans faces that follow it in the same file. If
  // one family of a role has a name, all families of that role need names. Each
  // family needs a regular face. The first family of a role is the default.
  std::vector<NamedFamily> families;
  // A face appears once, except in the fallback, where later files supply
  // characters that the earlier files lack.
  std::vector<FaceFile> faces;
  // `characters`: the characters to draw. `default` adds DefaultCharacters(),
  // which the builder also uses if this is empty.
  std::vector<CodePoints> characters;
  // `outlines`: the characters whose outlines the image also stores, for the
  // serif, the sans, and the fallback. `capitals` adds DefaultOutlines().
  std::vector<CodePoints> outlines;
  // `runtime-reading`: leave the glyphs of the serif, sans, and monospace faces
  // out of the image, because the firmware draws them from font files.
  bool runtimeReading = false;
  // `small-capitals` and `oldstyle-figures`: add the font's small capitals of a
  // to z, or its old-style figures, to each serif and sans face
  // (font/small_capitals.h).
  bool smallCapitals = false;
  bool oldstyleFigures = false;
};

// Reads `U+0041`, or a range such as `U+0041-U+005A`. Returns false if `text`
// is neither.
bool ReadCodePoints(std::string_view text, CodePoints& codePoints);

// Reads a preset. Relative file names are relative to `folder`.
Preset ReadPreset(std::string_view text, std::string_view folder);

// One preset file. `name` is for error messages, and relative file names are
// relative to `folder`.
struct PresetText {
  std::string name;
  std::string text;
  std::string folder;
};

// Reads several presets as one, so that, for example, the sizes and the faces
// can be in separate files. Except for the fallback, two presets that name the
// same face are an error.
Preset ReadPresets(std::span<const PresetText> presets);

// Replaces the serif, the sans, or both in `preset`, which must name one family
// of each, with the families in the text of another preset. That text can
// contain only `family` lines and faces, and must name all four styles of each
// family. On failure, returns false and sets `preset.error`.
bool ReplaceReadingFamilies(Preset& preset, std::string_view text, std::string_view folder);

// Returns the characters to draw if a preset has no `characters` line. They
// include U+FFFD, which replaces bytes that are not valid UTF-8.
const std::vector<CodePoints>& DefaultCharacters();

// Returns the characters of `outlines capitals`: the capitals of U+0041 to
// U+024F and U+0370 to U+052F, the combining marks of U+0300 to U+036F, the
// digits, and the quotation marks and Spanish opening marks that can begin a
// drop cap. The importer also accepts a letter from U+1E00 to U+1FFF (Vietnamese
// and polytonic Greek) as a drop cap. This list leaves those letters out,
// because their outlines would about double its size in the image.
const std::vector<CodePoints>& DefaultOutlines();

// Returns the name of a role or a style in a preset and in bn-font's output.
std::string_view RoleName(draw::FaceRole role);
std::string_view StyleName(std::uint8_t style);

}  // namespace bn::font_tool
