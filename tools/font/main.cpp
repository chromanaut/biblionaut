// bn-font: builds the fonts image that the firmware draws text from, out of
// the font files that a preset names, and reports what an image holds, using
// the code that the firmware reads it with.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "draw/font.h"
#include "draw/letter.h"
#include "draw/outline.h"
#include "font/build.h"
#include "font/preset.h"
#include "font/sizes.h"

namespace {

using bn::font_tool::BuildImage;
using bn::font_tool::Built;
using bn::font_tool::BuiltFace;
using bn::font_tool::Preset;
using bn::font_tool::RoleName;
using bn::font_tool::StyleName;

// A face's lines, as `build` and `info` print them: "underline at -3, 2
// thick, strike-out at 10, 2 thick", with "no underline" or "no strike-out"
// for a line whose thickness is zero.
std::string LinesText(std::int16_t underline, std::uint16_t underlineThickness, std::int16_t strikeout,
                      std::uint16_t strikeoutThickness) {
  const auto line = [](const char* name, std::int16_t top, std::uint16_t thickness) {
    if (thickness == 0) {
      return std::string("no ") + name;
    }
    return std::string(name) + " at " + std::to_string(top) + ", " + std::to_string(thickness) + " thick";
  };
  return line("underline", underline, underlineThickness) + ", " + line("strike-out", strikeout, strikeoutThickness);
}

void PrintUsage(const char* program) {
  std::fprintf(stderr,
               "usage: %s build PRESET... --out IMAGE [--fonts FOLDER]\n"
               "       %s info IMAGE [--glyphs U+XXXX[-U+YYYY]...] [--kerning U+XXXX[-U+YYYY]...]\n"
               "                 [--ligatures U+XXXX[-U+YYYY]...]\n"
               "       %s sizes IMAGE\n"
               "       %s letter IMAGE ROLE STYLE U+XXXX SIZE OUT.pgm [--rows N] [--against FONT]\n"
               "\n"
               "The fonts image: every face the firmware draws text in, at every size.\n"
               "\n"
               "  build  draws the faces a preset names at the sizes it gives, and writes\n"
               "         the image. Several presets are read as one, so that the sizes, a\n"
               "         family's faces and a monospace face can be kept apart. A preset is\n"
               "         a text file:\n"
               "\n"
               "           sizes 26 30 34\n"
               "           serif regular      Serif-Regular.ttf\n"
               "           serif bold-italic  /Library/Fonts/Serif-BoldItalic.ttf\n"
               "           sans italic        Sans-Italic.ttf\n"
               "           mono bold          Mono-Bold.ttf\n"
               "\n"
               "         Roles are serif, sans, mono and fallback; styles regular, italic,\n"
               "         bold and bold-italic. A file not named from / is found from the\n"
               "         preset's folder, or from FOLDER if --fonts names one. The fallback\n"
               "         may be named more than once for a style: what its first file\n"
               "         lacks is drawn from the first after it that has it.\n"
               "         `characters U+0020-U+007E ...` chooses what is drawn; without it, the\n"
               "         default set: Latin, Greek, Cyrillic, their marks, punctuation and the\n"
               "         common symbols. `default` among the characters names that set. A face\n"
               "         is kerned as its font is: for each face it says how many pairs, and in\n"
               "         how many classes its glyphs are as the first of two and as the second.\n"
               "         A face has the ligatures its font makes by itself, of two letters or\n"
               "         three; those of its glyphs that only stand for one are counted with\n"
               "         the rest. A face has its font's underline and strike-out: where the\n"
               "         top of each is from the baseline, below it less than nothing, and how\n"
               "         thick, in pixels. `outlines capitals` has the image keep, for\n"
               "         every role and style, the outlines of the capitals a paragraph\n"
               "         may begin with, for letters far larger than text;\n"
               "         `outlines U+0041-U+005A ...` those of the characters named.\n"
               "         `small-capitals` has each face of the serif and the sans draw its\n"
               "         font's small capitals of a to z besides, as U+F761 to U+F77A;\n"
               "         `oldstyle-figures` its old-style figures of 0 to 9, as U+F730 to\n"
               "         U+F739.\n"
               "\n"
               "  info   says what an image holds: its faces, and with --glyphs what each\n"
               "         has for the characters named: the glyph's number, how far it\n"
               "         moves the pen in quarters of a pixel, its picture's size and\n"
               "         where it lies from the pen, its levels of ink added up, and its\n"
               "         classes for kerning. With --kerning, every two of the characters\n"
               "         named that a face kerns, and by how many quarters of a pixel the\n"
               "         second is set further on: less than nothing is nearer. With\n"
               "         --ligatures, every two and every three of the characters named\n"
               "         that a face draws one glyph for, with the glyph's number and how\n"
               "         far it moves the pen. It says what faces of outlines the image\n"
               "         has, and with --outlines what each has for the characters named:\n"
               "         the glyph's number, how far it moves the pen in the font's units,\n"
               "         how long its outline is, how many points, and the box round them.\n"
               "\n"
               "  sizes  says what an image's pictures would take kept in other ways than\n"
               "         the image keeps them: as runs, compressed a glyph at a time, and\n"
               "         compressed in groups; for each size, and for all of them.\n"
               "\n"
               "  letter fills a character's outline as the firmware does, at SIZE pixels to\n"
               "         the em, which need not be a whole number, and writes the picture\n"
               "         as a PGM file. It says how far the letter moves the pen in quarters\n"
               "         of a pixel, its picture's size and where it lies from the pen, its\n"
               "         levels of ink added up, and what the filling came to. --rows is\n"
               "         how many rows are filled at once, 16 at the most. --against sets\n"
               "         the picture beside FreeType's own drawing of the character from\n"
               "         FONT at that size, and counts the pixels that differ.\n"
               "\n"
               "Ends with 0 if all went well, 1 if the preset or a font cannot be read, or\n"
               "the image cannot be written or is not one.\n",
               program, program, program, program);
}

bool ReadFile(const std::string& path, std::string& contents) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    std::fprintf(stderr, "bn-font: cannot read %s\n", path.c_str());
    return false;
  }
  contents.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  return true;
}

std::string FolderOf(const std::string& path) {
#ifdef _WIN32
  const std::size_t slash = path.find_last_of("/\\");  // Windows takes either.
#else
  const std::size_t slash = path.rfind('/');
#endif
  return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

int RunBuild(const std::vector<std::string>& arguments) {
  std::vector<std::string> presetPaths;
  std::string outPath;
  std::string fontsFolder;
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    if (arguments[i] == "--out" && i + 1 < arguments.size()) {
      outPath = arguments[++i];
    } else if (arguments[i] == "--fonts" && i + 1 < arguments.size()) {
      fontsFolder = arguments[++i];
    } else if (!arguments[i].starts_with("--")) {
      presetPaths.push_back(arguments[i]);
    } else {
      return -1;
    }
  }
  if (presetPaths.empty() || outPath.empty()) {
    return -1;
  }
  std::vector<bn::font_tool::PresetText> texts;
  for (const std::string& path : presetPaths) {
    bn::font_tool::PresetText one{
        .name = path, .text = {}, .folder = fontsFolder.empty() ? FolderOf(path) : fontsFolder};
    if (!ReadFile(path, one.text)) {
      return 1;
    }
    texts.push_back(std::move(one));
  }
  const Preset preset = bn::font_tool::ReadPresets(texts);
  if (!preset.ok) {
    std::fprintf(stderr, "bn-font: %s\n", preset.error.c_str());
    return 1;
  }
  const Built built = BuildImage(preset);
  for (const std::string& warning : built.warnings) {
    std::fprintf(stderr, "bn-font: warning: %s\n", warning.c_str());
  }
  if (!built.ok) {
    std::fprintf(stderr, "bn-font: %s\n", built.error.c_str());
    return 1;
  }
  std::ofstream out(outPath, std::ios::binary);
  out.write(reinterpret_cast<const char*>(built.image.data()),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
            static_cast<std::streamsize>(built.image.size()));
  out.close();
  if (!out) {
    std::fprintf(stderr, "bn-font: cannot write %s\n", outPath.c_str());
    return 1;
  }
  std::size_t pictures = 0;
  std::size_t kerning = 0;
  for (const BuiltFace& face : built.faces) {
    const std::string lent = face.lent > 0 ? ", " + std::to_string(face.lent) + " from the files after the first" : "";
    std::printf(
        "%-8s %-11s %2u px: %4zu glyphs (%zu lacking%s), pictures %7zu bytes; ascent %d, descent %d, line %u, "
        "x-height %u; %s; ",
        std::string(RoleName(face.role)).c_str(), std::string(StyleName(face.style)).c_str(),
        static_cast<unsigned>(face.size), face.glyphs, face.lacking, lent.c_str(), face.pictureBytes,
        static_cast<int>(face.ascent), static_cast<int>(face.descent), static_cast<unsigned>(face.lineHeight),
        static_cast<unsigned>(face.xHeight),
        LinesText(face.underline, face.underlineThickness, face.strikeout, face.strikeoutThickness).c_str());
    if (face.smallCapitals > 0) {
      std::printf("%zu small capitals; ", face.smallCapitals);
    }
    if (face.oldstyleFigures > 0) {
      std::printf("%zu old-style figures; ", face.oldstyleFigures);
    }
    if (face.kerned) {
      std::printf("kerning %zu pairs, %zu by %zu", face.kernedPairs, face.kernFirsts, face.kernSeconds);
      kerning += face.kernFirsts * face.kernSeconds;
    } else {
      std::printf("no kerning");
    }
    // The font's kerning that an image cannot hold.
    if (face.kernLookupsLeftOut > 0) {
      std::printf(", %zu %s at more than two glyphs left out", face.kernLookupsLeftOut,
                  face.kernLookupsLeftOut == 1 ? "lookup that looks" : "lookups that look");
    }
    if (face.kernAdjustmentsLeftOut > 0) {
      std::printf(", %zu pairs move more than an advance", face.kernAdjustmentsLeftOut);
    }
    if (face.ligatures > 0) {
      std::printf("; %zu ligatures", face.ligatures);
      if (face.ligatureGlyphs > 0) {
        std::printf(", %zu of their glyphs no character's", face.ligatureGlyphs);
      }
    } else {
      std::printf("; no ligatures");
    }
    if (face.ligaturesLeftOut > 0) {
      std::printf(", %zu left out", face.ligaturesLeftOut);
    }
    if ((face.style & bn::draw::kItalic) == 0) {
      std::printf("; stems lined up in %zu glyphs", face.stemsLinedUp);
    }
    std::printf("\n");
    pictures += face.pictureBytes;
  }
  std::size_t outlines = 0;
  for (const bn::font_tool::BuiltOutlines& face : built.outlines) {
    std::printf(
        "%-8s %-11s outlines: %4zu glyphs (%zu lacking, %zu left out), %zu points, %zu bytes; %u units to the "
        "em, ascent %d, descent %d, capitals %u, x-height %u\n",
        std::string(RoleName(face.role)).c_str(), std::string(StyleName(face.style)).c_str(), face.glyphs, face.lacking,
        face.leftOut, face.points, face.outlineBytes, static_cast<unsigned>(face.units), static_cast<int>(face.ascent),
        static_cast<int>(face.descent), static_cast<unsigned>(face.capHeight), static_cast<unsigned>(face.xHeight));
    outlines += face.outlineBytes;
  }
  if (!built.outlines.empty()) {
    std::printf("faces of outlines %zu, outlines %zu bytes\n", built.outlines.size(), outlines);
  }
  std::printf("faces %zu, pictures %zu bytes, kerning %zu bytes, image %zu bytes\n", built.faces.size(), pictures,
              kerning, built.image.size());
  return 0;
}

// Prints what `face` has for each of `characters`.
void PrintGlyphs(const bn::draw::Face& face, const std::vector<bn::font_tool::CodePoints>& characters) {
  for (const auto& [first, last] : characters) {
    for (std::uint32_t codePoint = first; codePoint <= last; ++codePoint) {
      bn::draw::Glyph glyph;
      if (!face.Find(codePoint, glyph)) {
        std::printf("  U+%04X: no glyph\n", static_cast<unsigned>(codePoint));
        continue;
      }
      unsigned ink = 0;
      for (std::uint32_t y = 0; y < glyph.height; ++y) {
        for (std::uint32_t x = 0; x < glyph.width; ++x) {
          ink += glyph.Ink(x, y);
        }
      }
      std::printf(
          "  U+%04X: glyph %u, advance %u, %u by %u at %d, %d, ink %u, kerns as %u and %u, sides moved %d and %d\n",
          static_cast<unsigned>(codePoint), static_cast<unsigned>(glyph.index), static_cast<unsigned>(glyph.advance),
          static_cast<unsigned>(glyph.width), static_cast<unsigned>(glyph.height), static_cast<int>(glyph.left),
          static_cast<int>(glyph.top), ink, static_cast<unsigned>(glyph.kernFirst),
          static_cast<unsigned>(glyph.kernSecond), static_cast<int>(glyph.leftMoved),
          static_cast<int>(glyph.rightMoved));
    }
  }
}

// Prints every pair of `characters` that `face` kerns, and by how much.
void PrintKerning(const bn::draw::Face& face, const std::vector<bn::font_tool::CodePoints>& characters) {
  std::vector<std::pair<std::uint32_t, bn::draw::Glyph>> glyphs;
  for (const auto& [first, last] : characters) {
    for (std::uint32_t codePoint = first; codePoint <= last; ++codePoint) {
      bn::draw::Glyph glyph;
      if (face.Find(codePoint, glyph)) {
        glyphs.emplace_back(codePoint, glyph);
      }
    }
  }
  for (const auto& [first, firstGlyph] : glyphs) {
    for (const auto& [second, secondGlyph] : glyphs) {
      const std::int8_t quarters = face.Kern(firstGlyph, secondGlyph);
      if (quarters != 0) {
        std::printf("  U+%04X U+%04X: %d\n", static_cast<unsigned>(first), static_cast<unsigned>(second),
                    static_cast<int>(quarters));
      }
    }
  }
}

// Prints every sequence of two or three of `characters` that `face` draws
// as one glyph: the characters, the glyph's number and its advance width.
void PrintLigatures(const bn::draw::Face& face, const std::vector<bn::font_tool::CodePoints>& characters) {
  std::vector<std::pair<std::uint32_t, bn::draw::Glyph>> glyphs;
  for (const auto& [first, last] : characters) {
    for (std::uint32_t codePoint = first; codePoint <= last; ++codePoint) {
      bn::draw::Glyph glyph;
      if (face.Find(codePoint, glyph)) {
        glyphs.emplace_back(codePoint, glyph);
      }
    }
  }
  for (const auto& [first, firstGlyph] : glyphs) {
    for (const auto& [second, secondGlyph] : glyphs) {
      // The two by themselves, and then with each third.
      bn::draw::Glyph ligature;
      const std::array<bn::draw::Glyph, 2> two = {firstGlyph, secondGlyph};
      if (face.Ligature(two, ligature) == 2) {
        std::printf("  U+%04X U+%04X: glyph %u, advance %u\n", static_cast<unsigned>(first),
                    static_cast<unsigned>(second), static_cast<unsigned>(ligature.index),
                    static_cast<unsigned>(ligature.advance));
      }
      for (const auto& [third, thirdGlyph] : glyphs) {
        const std::array<bn::draw::Glyph, 3> three = {firstGlyph, secondGlyph, thirdGlyph};
        if (face.Ligature(three, ligature) == 3) {
          std::printf("  U+%04X U+%04X U+%04X: glyph %u, advance %u\n", static_cast<unsigned>(first),
                      static_cast<unsigned>(second), static_cast<unsigned>(third),
                      static_cast<unsigned>(ligature.index), static_cast<unsigned>(ligature.advance));
        }
      }
    }
  }
}

// Prints what a face of outlines has for each of `characters`.
void PrintOutlines(const bn::draw::OutlineFace& face, const std::vector<bn::font_tool::CodePoints>& characters) {
  for (const auto& [first, last] : characters) {
    for (std::uint32_t codePoint = first; codePoint <= last; ++codePoint) {
      bn::draw::OutlineGlyph glyph;
      if (!face.Find(codePoint, glyph)) {
        std::printf("  U+%04X: no outline\n", static_cast<unsigned>(codePoint));
        continue;
      }
      bn::draw::OutlineBox box;
      std::uint32_t points = 0;
      if (!bn::draw::OutlineReader::Measure(glyph.outline, box, points)) {
        std::printf("  U+%04X: glyph %u, an outline that cannot be read\n", static_cast<unsigned>(codePoint),
                    static_cast<unsigned>(glyph.index));
        continue;
      }
      std::printf("  U+%04X: glyph %u, advance %u, outline %zu bytes, %u points, from %d,%d to %d,%d\n",
                  static_cast<unsigned>(codePoint), static_cast<unsigned>(glyph.index),
                  static_cast<unsigned>(glyph.advance), glyph.outline.size(), static_cast<unsigned>(points),
                  static_cast<int>(box.left), static_cast<int>(box.bottom), static_cast<int>(box.right),
                  static_cast<int>(box.top));
    }
  }
}

// Reads a role and a style as a preset names them. Returns false if either
// name is unknown.
bool ReadRoleAndStyle(const std::string& role, const std::string& style, bn::draw::FaceRole& which,
                      std::uint8_t& bits) {
  for (std::uint8_t r = 0; r <= 3; ++r) {
    for (std::uint8_t s = 0; s <= 3; ++s) {
      if (role == RoleName(static_cast<bn::draw::FaceRole>(r)) && style == StyleName(s)) {
        which = static_cast<bn::draw::FaceRole>(r);
        bits = s;
        return true;
      }
    }
  }
  return false;
}

int RunLetter(const std::vector<std::string>& arguments) {
  std::vector<std::string> words;
  std::string against;
  std::size_t rows = bn::draw::LetterPainter::kMostStripRows;
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    if (arguments[i] == "--against" && i + 1 < arguments.size()) {
      against = arguments[++i];
    } else if (arguments[i] == "--rows" && i + 1 < arguments.size()) {
      rows = static_cast<std::size_t>(std::strtoul(arguments[++i].c_str(), nullptr, 10));
    } else if (!arguments[i].starts_with("--")) {
      words.push_back(arguments[i]);
    } else {
      return -1;
    }
  }
  if (words.size() != 6) {
    return -1;
  }
  bn::draw::FaceRole role = bn::draw::FaceRole::kSerif;
  std::uint8_t style = 0;
  bn::font_tool::CodePoints codePoints;
  char* end = nullptr;
  const double size = std::strtod(words[4].c_str(), &end);
  if (!ReadRoleAndStyle(words[1], words[2], role, style) || !bn::font_tool::ReadCodePoints(words[3], codePoints) ||
      codePoints.first != codePoints.second || end == words[4].c_str() || *end != '\0' || !(size > 0.0) ||
      size > 1024.0 || rows == 0) {
    return -1;
  }
  std::string bytes;
  if (!ReadFile(words[0], bytes)) {
    return 1;
  }
  bn::draw::FontImage fonts;
  const bn::draw::FontStatus status = fonts.Open(
      {reinterpret_cast<const std::uint8_t*>(bytes.data()),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
       bytes.size()});
  if (status != bn::draw::FontStatus::kOk) {
    std::fprintf(stderr, "bn-font: %s: %s\n", words[0].c_str(), bn::draw::FontStatusName(status));
    return 1;
  }
  const bn::draw::OutlineFace face = fonts.FindOutlines(role, style);
  bn::draw::OutlineGlyph glyph;
  if (!face.Valid() || !face.Find(codePoints.first, glyph)) {
    std::fprintf(stderr, "bn-font: the image has no outline of U+%04X for %s %s\n",
                 static_cast<unsigned>(codePoints.first), words[1].c_str(), words[2].c_str());
    return 1;
  }
  // The size as the firmware has one, in 4096ths of a pixel.
  const auto fixed = static_cast<bn::draw::Fixed>(std::lround(size * bn::draw::kFixedOne));
  rows = std::min(rows, bn::draw::LetterPainter::kMostStripRows);
  std::vector<std::int16_t> cells(bn::draw::LetterPainter::CellsFor(255, rows));
  std::vector<std::uint8_t> gray(bn::draw::LetterPainter::GrayFor(255, rows));
  std::vector<std::uint8_t> picture(bn::draw::PictureBytes(255, 255));
  bn::draw::LetterPainter painter(cells, gray);
  bn::draw::LetterStatus drawn = painter.Begin(glyph, face.Units(), fixed, picture);
  while (drawn == bn::draw::LetterStatus::kOk && painter.Step()) {
  }
  drawn = painter.Status();
  if (drawn != bn::draw::LetterStatus::kOk) {
    std::fprintf(stderr, "bn-font: U+%04X at %s px: %s\n", static_cast<unsigned>(codePoints.first), words[4].c_str(),
                 bn::draw::LetterStatusName(drawn));
    return 1;
  }
  const bn::draw::LetterMeasures& measures = painter.Measures();
  const auto inkAt = [&](int x, int y) {
    const std::size_t bit = ((static_cast<std::size_t>(y) * measures.width) + static_cast<std::size_t>(x)) * 2;
    return (std::uint32_t{picture[bit / 8]} >> (6U - (bit % 8))) & 3U;
  };
  std::size_t ink = 0;
  std::ofstream out(words[5], std::ios::binary);
  out << "P5\n" << static_cast<unsigned>(measures.width) << " " << static_cast<unsigned>(measures.height) << "\n255\n";
  for (int y = 0; y < measures.height; ++y) {
    for (int x = 0; x < measures.width; ++x) {
      ink += inkAt(x, y);
      out.put(static_cast<char>(255U - (85U * inkAt(x, y))));
    }
  }
  out.close();
  if (!out) {
    std::fprintf(stderr, "bn-font: cannot write %s\n", words[5].c_str());
    return 1;
  }
  std::printf("U+%04X at %s px: advance %u, picture %u by %u, left %d, top %d, ink %zu; capitals %u 64ths high\n",
              static_cast<unsigned>(codePoints.first), words[4].c_str(), static_cast<unsigned>(measures.advance),
              static_cast<unsigned>(measures.width), static_cast<unsigned>(measures.height),
              static_cast<int>(measures.left), static_cast<int>(measures.top), ink,
              static_cast<unsigned>(bn::draw::LetterPainter::CapitalsAt(face, fixed)));
  std::printf("filled %zu rows at a time: %u lines, %u cells added to, %u pixels looked at\n", painter.StripRows(),
              static_cast<unsigned>(painter.Lines()), static_cast<unsigned>(painter.CellsTouched()),
              static_cast<unsigned>(painter.PixelsVisited()));
  if (against.empty()) {
    return 0;
  }
  // Compare with the same letter as FreeType rasterizes it from the font,
  // pixel by pixel over the area that the two pictures cover together.
  const bn::font_tool::DrawnLetter other = bn::font_tool::DrawWithFreeType(against, codePoints.first, size);
  if (!other.ok) {
    std::fprintf(stderr, "bn-font: %s\n", other.error.c_str());
    return 1;
  }
  const int left = std::min<int>(measures.left, other.left);
  const int right = std::max<int>(measures.left + measures.width, other.left + other.width);
  const int top = std::max<int>(measures.top, other.top);
  const int bottom = std::min<int>(measures.top - measures.height, other.top - other.height);
  std::size_t same = 0;
  std::size_t byOne = 0;
  std::size_t byMore = 0;
  for (int y = top; y > bottom; --y) {
    for (int x = left; x < right; ++x) {
      const int mineX = x - measures.left;
      const int mineY = measures.top - y;
      const int otherX = x - other.left;
      const int otherY = other.top - y;
      const unsigned mine =
          mineX >= 0 && mineX < measures.width && mineY >= 0 && mineY < measures.height ? inkAt(mineX, mineY) : 0U;
      const unsigned theirs =
          otherX >= 0 && otherX < other.width && otherY >= 0 && otherY < other.height
              ? other.ink[(static_cast<std::size_t>(otherY) * static_cast<std::size_t>(other.width)) +
                          static_cast<std::size_t>(otherX)]
              : 0U;
      const unsigned apart = mine > theirs ? mine - theirs : theirs - mine;
      same += apart == 0 ? 1 : 0;
      byOne += apart == 1 ? 1 : 0;
      byMore += apart > 1 ? 1 : 0;
    }
  }
  std::printf("beside FreeType's drawing of it: %zu pixels the same, %zu a level of ink apart, %zu more\n", same, byOne,
              byMore);
  return 0;
}

int RunInfo(const std::vector<std::string>& arguments) {
  if (arguments.empty() || arguments[0].starts_with("--")) {
    return -1;
  }
  // The characters named after --glyphs, those after --kerning, and those
  // after --ligatures.
  std::vector<bn::font_tool::CodePoints> characters;
  std::vector<bn::font_tool::CodePoints> kerned;
  std::vector<bn::font_tool::CodePoints> joined;
  std::vector<bn::font_tool::CodePoints> outlined;
  std::vector<bn::font_tool::CodePoints>* named = nullptr;
  bool lastWasAnOption = false;
  for (std::size_t i = 1; i < arguments.size(); ++i) {
    if (arguments[i] == "--glyphs" || arguments[i] == "--kerning" || arguments[i] == "--ligatures" ||
        arguments[i] == "--outlines") {
      if (lastWasAnOption) {
        return -1;
      }
      named = arguments[i] == "--glyphs"      ? &characters
              : arguments[i] == "--kerning"   ? &kerned
              : arguments[i] == "--ligatures" ? &joined
                                              : &outlined;
      lastWasAnOption = true;
      continue;
    }
    bn::font_tool::CodePoints codePoints;
    if (named == nullptr || !bn::font_tool::ReadCodePoints(arguments[i], codePoints)) {
      return -1;
    }
    named->push_back(codePoints);
    lastWasAnOption = false;
  }
  if (lastWasAnOption) {
    return -1;  // An option with no characters after it.
  }
  std::string bytes;
  if (!ReadFile(arguments[0], bytes)) {
    return 1;
  }
  const std::span<const std::uint8_t> image(
      reinterpret_cast<const std::uint8_t*>(bytes.data()),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
      bytes.size());
  bn::draw::FontImage fonts;
  const bn::draw::FontStatus status = fonts.Open(image);
  if (status != bn::draw::FontStatus::kOk) {
    std::fprintf(stderr, "bn-font: %s: %s\n", arguments[0].c_str(), bn::draw::FontStatusName(status));
    return 1;
  }
  std::printf("image %zu bytes, faces %zu\n", bytes.size(), fonts.Faces());
  for (std::size_t i = 0; i < fonts.Faces(); ++i) {
    const bn::draw::Face face = fonts.FaceAt(i);
    const bn::draw::FaceLines lines = fonts.Lines(face);
    std::printf(
        "%-8s %-11s %2u px: %4u glyphs; ascent %d, descent %d, line %u, x-height %u; %s; kerning %u by %u; "
        "ligatures %u\n",
        std::string(RoleName(face.Role())).c_str(), std::string(StyleName(face.Style())).c_str(),
        static_cast<unsigned>(face.Size()), static_cast<unsigned>(face.Glyphs()), static_cast<int>(face.Ascent()),
        static_cast<int>(face.Descent()), static_cast<unsigned>(face.LineHeight()),
        static_cast<unsigned>(face.XHeight()),
        LinesText(lines.underline, lines.underlineThickness, lines.strikeout, lines.strikeoutThickness).c_str(),
        static_cast<unsigned>(face.KernFirsts()), static_cast<unsigned>(face.KernSeconds()),
        static_cast<unsigned>(face.Ligatures()));
    PrintGlyphs(face, characters);
    PrintKerning(face, kerned);
    PrintLigatures(face, joined);
  }
  for (std::size_t i = 0; i < fonts.OutlineFaces(); ++i) {
    const bn::draw::OutlineFace face = fonts.OutlinesAt(i);
    std::printf(
        "%-8s %-11s outlines: %4u glyphs; %u units to the em, ascent %d, descent %d, capitals %u, x-height %u\n",
        std::string(RoleName(face.Role())).c_str(), std::string(StyleName(face.Style())).c_str(),
        static_cast<unsigned>(face.Glyphs()), static_cast<unsigned>(face.Units()), static_cast<int>(face.Ascent()),
        static_cast<int>(face.Descent()), static_cast<unsigned>(face.CapHeight()),
        static_cast<unsigned>(face.XHeight()));
    PrintOutlines(face, outlined);
  }
  return 0;
}

// Prints a count of bytes, and its share of `whole`.
void PrintShare(const char* name, std::size_t bytes, std::size_t whole) {
  std::printf("  %-22s %9zu bytes  %3zu%%\n", name, bytes, whole == 0 ? 0 : ((bytes * 100) + (whole / 2)) / whole);
}

int RunSizes(const std::vector<std::string>& arguments) {
  if (arguments.size() != 1 || arguments[0].starts_with("--")) {
    return -1;
  }
  std::string bytes;
  if (!ReadFile(arguments[0], bytes)) {
    return 1;
  }
  const bn::font_tool::ImageSizes sizes = bn::font_tool::MeasureImage(
      {reinterpret_cast<const std::uint8_t*>(bytes.data()),  // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast)
       bytes.size()});
  if (!sizes.ok) {
    std::fprintf(stderr, "bn-font: %s: %s\n", arguments[0].c_str(), sizes.error.c_str());
    return 1;
  }
  std::printf("image %zu bytes: tables %zu, pictures %zu\n", sizes.imageBytes, sizes.tableBytes,
              sizes.all.pictures.asTheyAre);
  const auto print = [](const bn::font_tool::SizeOfFaces& faces) {
    const bn::font_tool::PictureSizes& pictures = faces.pictures;
    const std::size_t whole = pictures.asTheyAre;
    PrintShare("as they are", pictures.asTheyAre, whole);
    PrintShare("run-length, a glyph", pictures.runLength, whole);
    PrintShare("DEFLATE, a glyph", pictures.deflate, whole);
    PrintShare("the best, a glyph", pictures.best, whole);
    PrintShare("DEFLATE, groups of 16", pictures.groupsOf16, whole);
    PrintShare("DEFLATE, groups of 64", pictures.groupsOf64, whole);
    PrintShare("DEFLATE, groups of 256", pictures.groupsOf256, whole);
    PrintShare("DEFLATE, a face", pictures.wholeFaces, whole);
  };
  for (const bn::font_tool::SizeOfFaces& faces : sizes.sizes) {
    std::printf("%u px: %zu faces, %zu glyphs\n", static_cast<unsigned>(faces.size), faces.faces, faces.glyphs);
    print(faces);
  }
  std::printf("all: %zu faces, %zu glyphs\n", sizes.all.faces, sizes.all.glyphs);
  print(sizes.all);
  std::printf("the best, a glyph: %zu as they are, %zu run-length, %zu DEFLATE\n", sizes.all.pictures.bestAsTheyAre,
              sizes.all.pictures.bestRunLength, sizes.all.pictures.bestDeflate);
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  const std::vector<std::string> all(argv, argv + argc);
  int result = -1;
  if (all.size() >= 2) {
    const std::vector<std::string> arguments(all.begin() + 2, all.end());
    if (all[1] == "build") {
      result = RunBuild(arguments);
    } else if (all[1] == "info") {
      result = RunInfo(arguments);
    } else if (all[1] == "sizes") {
      result = RunSizes(arguments);
    } else if (all[1] == "letter") {
      result = RunLetter(arguments);
    }
  }
  if (result < 0) {
    PrintUsage(all.empty() ? "bn-font" : all[0].c_str());
    return 1;
  }
  return result;
}
