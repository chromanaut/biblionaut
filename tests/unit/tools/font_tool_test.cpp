#include <gtest/gtest.h>
#include <zlib.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/byte_map.h"
#include "draw/font.h"
#include "draw/letter.h"
#include "draw/outline.h"
#include "font/build.h"
#include "font/preset.h"
#include "font/sizes.h"
#include "font_image.h"

// BN_COURIER_PRIME_DIR is the folder that the build downloaded Courier Prime's
// font files to (third_party/courier-prime): the real font that these tests run
// the builder on.

namespace {

using bn::draw::Face;
using bn::draw::FaceRole;
using bn::draw::FontImage;
using bn::draw::FontStatus;
using bn::draw::Glyph;
using bn::draw::kBold;
using bn::draw::kItalic;
using bn::font_tool::BuildImage;
using bn::font_tool::Built;
using bn::font_tool::CodePoints;
using bn::font_tool::Preset;
using bn::font_tool::ReadPreset;

// ---- Presets ----

TEST(FontPreset, RejectsAmbiguousOrUnusableFamilies) {
  for (const auto* lines :
       {"family mono Code\nmono regular A.ttf\n",
        "family serif First\nserif regular A.ttf\nfamily serif First\nserif regular B.ttf\n",
        "serif regular A.ttf\nfamily serif Second\nserif regular B.ttf\n", "family sans Missing\nsans bold B.ttf\n",
        "family serif Bad\x01name\nserif regular A.ttf\n"}) {
    EXPECT_FALSE(ReadPreset(std::string("sizes 18\n") + lines, "").ok) << lines;
  }
}

TEST(FontBuild, NamesAndStylesStayWithTheirBitmapAndOutlineFamilies) {
  const auto build = [](const std::string& name) {
    return BuildImage(
        ReadPreset("sizes 18\ncharacters U+0041 U+0061\noutlines U+0041\n"
                   "family serif First Face\nserif regular CourierPrime-Regular.ttf\nserif bold CourierPrime-Bold.ttf\n"
                   "family sans Other\nsans regular CourierPrime-Regular.ttf\nfamily serif " +
                       name + "\nserif regular CourierPrime-Bold.ttf\n",
                   BN_COURIER_PRIME_DIR));
  };
  const Built built = build("Deuxième");
  ASSERT_TRUE(built.ok) << built.error;
  bn::core::MemoryByteMap map(built.image);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(map), FontStatus::kOk);
  const bn::draw::FontCatalog catalog(fonts);
  EXPECT_EQ(catalog.Count(FaceRole::kSerif), 2U);
  EXPECT_EQ(catalog.Count(FaceRole::kSans), 1U);
  EXPECT_EQ(catalog.Name({FaceRole::kSans, 0}), "Other");
  EXPECT_EQ(catalog.Name(catalog.Preferred(FaceRole::kSerif, "Unknown")), "First Face");
  const auto second = catalog.Preferred(FaceRole::kSerif, "Deuxième");
  ASSERT_EQ(second.number, 1U);
  EXPECT_TRUE(catalog.Find({second, 0}, 18).Valid());
  EXPECT_TRUE(catalog.FindOutlines({second, 0}).Valid());
  EXPECT_FALSE(catalog.Find({second, kBold}, 18).Valid());
  EXPECT_FALSE(catalog.FindOutlines({second, kBold}).Valid());
  EXPECT_TRUE(fonts.Find(FaceRole::kSerif, kBold, 18).Valid());
  const Built renamed = build("Second");
  ASSERT_TRUE(renamed.ok) << renamed.error;
  FontImage other;
  ASSERT_EQ(other.Open(renamed.image), FontStatus::kOk);
  EXPECT_NE(other.LayoutChecksum(), catalog.LayoutChecksum());

  const auto table = 16 + 48 * fonts.Faces() + 36 * fonts.OutlineFaces() + 8 * fonts.Faces() + 4;
  const auto names = table + fonts.Faces() + fonts.OutlineFaces();
  auto broken = built.image;
  broken[table] = 2;
  EXPECT_NE(other.Open(broken), FontStatus::kOk);
  broken = built.image;
  broken[names + 2] = 0xff;
  EXPECT_NE(other.Open(broken), FontStatus::kOk);
  broken = built.image;
  std::copy_n(broken.begin() + static_cast<std::ptrdiff_t>(names), 48,
              broken.begin() + static_cast<std::ptrdiff_t>(names + 96));
  EXPECT_NE(other.Open(broken), FontStatus::kOk);
}

TEST(FontPreset, ReadsTheSizesTheFacesAndTheCharacters) {
  const Preset preset = ReadPreset(
      "sizes 26 30 34\n"
      "serif regular      /fonts/Serif-Regular.ttf\n"
      "serif bold-italic  /fonts/Serif-BoldItalic.ttf\n"
      "sans italic        /fonts/Sans-Italic.ttf\n"
      "mono bold          /fonts/Mono-Bold.ttf\n"
      "fallback regular   /fonts/Everything.otf\n"
      "characters U+0020-U+007E u+00a0 U+2010-U+2015\n",
      "/presets");
  ASSERT_TRUE(preset.ok) << preset.error;
  EXPECT_EQ(preset.sizes, (std::vector<std::uint16_t>{26, 30, 34}));
  ASSERT_EQ(preset.faces.size(), 5U);
  EXPECT_EQ(preset.faces[0].role, FaceRole::kSerif);
  EXPECT_EQ(preset.faces[0].style, 0);
  EXPECT_EQ(preset.faces[0].path, "/fonts/Serif-Regular.ttf");
  EXPECT_EQ(preset.faces[0].line, 2U);
  EXPECT_EQ(preset.faces[1].style, kBold | kItalic);
  EXPECT_EQ(preset.faces[2].role, FaceRole::kSans);
  EXPECT_EQ(preset.faces[2].style, kItalic);
  EXPECT_EQ(preset.faces[3].role, FaceRole::kMono);
  EXPECT_EQ(preset.faces[3].style, kBold);
  EXPECT_EQ(preset.faces[4].role, FaceRole::kFallback);
  EXPECT_EQ(preset.faces[4].line, 6U);
  EXPECT_EQ(preset.characters, (std::vector<CodePoints>{{0x20, 0x7E}, {0xA0, 0xA0}, {0x2010, 0x2015}}));
}

TEST(FontPreset, ResolvesAFileAgainstThePresetsFolderUnlessItsPathIsAbsolute) {
  const std::string_view text =
      "sizes 20\n"
      "serif regular  Fonts/My Serif Regular.ttf  \n"
      "serif bold     /Library/Fonts/Bold.ttf\n";
  const Preset preset = ReadPreset(text, "/home/someone/presets");
  ASSERT_TRUE(preset.ok) << preset.error;
  // The file is the rest of the line, with its spaces, but not those at its
  // end.
  EXPECT_EQ(preset.faces[0].path, "/home/someone/presets/Fonts/My Serif Regular.ttf");
  EXPECT_EQ(preset.faces[1].path, "/Library/Fonts/Bold.ttf");
  // With no folder, a file's path is its name as written.
  EXPECT_EQ(ReadPreset(text, "").faces[0].path, "Fonts/My Serif Regular.ttf");
}

TEST(FontPreset, SkipsCommentsAndEmptyLinesAndSortsTheSizes) {
  const Preset preset = ReadPreset(
      "# A preset.\r\n"
      "\r\n"
      "   sizes 34 26   # The large one first.\r\n"
      "sizes 30 26\r\n"
      "\t\n"
      "mono regular Mono.ttf # The only face.\r\n",
      "/p");
  ASSERT_TRUE(preset.ok) << preset.error;
  EXPECT_EQ(preset.sizes, (std::vector<std::uint16_t>{26, 30, 34}));
  ASSERT_EQ(preset.faces.size(), 1U);
  EXPECT_EQ(preset.faces[0].path, "/p/Mono.ttf");
  EXPECT_EQ(preset.faces[0].line, 6U);
  // Naming no characters leaves the choice to the builder.
  EXPECT_TRUE(preset.characters.empty());
  EXPECT_FALSE(bn::font_tool::DefaultCharacters().empty());
}

TEST(FontPreset, IncludesTheReplacementCharacterAmongTheDefaultCharacters) {
  const auto drawn = [](std::uint32_t codePoint) {
    for (const CodePoints& range : bn::font_tool::DefaultCharacters()) {
      if (codePoint >= range.first && codePoint <= range.second) {
        return true;
      }
    }
    return false;
  };
  EXPECT_TRUE(drawn(0x41));
  EXPECT_TRUE(drawn(0x2019));
  // Layout puts U+FFFD in place of a byte that is not UTF-8, so the builder
  // must request U+FFFD from a font that has a glyph for it.
  EXPECT_TRUE(drawn(0xFFFD));
  // And nothing next to it: the builder draws none of the blocks around it.
  EXPECT_FALSE(drawn(0xFFFC));
  EXPECT_FALSE(drawn(0xFFFE));
}

TEST(FontPreset, SeparatesScreenSizesFromReadingSizes) {
  const auto preset = ReadPreset("sizes 24 32\nui-sizes 30 22 30\nserif regular a.ttf\nui regular b.ttf\n", "/p");
  ASSERT_TRUE(preset.ok) << preset.error;
  EXPECT_EQ(preset.sizes, (std::vector<std::uint16_t>{24, 32}));
  EXPECT_EQ(preset.uiSizes, (std::vector<std::uint16_t>{22, 30}));
  ASSERT_EQ(preset.faces.size(), 2U);
  EXPECT_EQ(preset.faces.back().role, bn::draw::FaceRole::kUi);
}

TEST(FontPreset, RequiresAnExplicitRequestToOmitReadingBitmaps) {
  const auto installed = ReadPreset("sizes 22 30\nserif regular a.ttf\n", "/p");
  ASSERT_TRUE(installed.ok) << installed.error;
  EXPECT_FALSE(installed.runtimeReading);
  const auto runtime =
      ReadPreset("runtime-reading\nsizes 22 30\nserif regular a.ttf\nui regular b.ttf\nfallback regular c.ttf\n", "/p");
  ASSERT_TRUE(runtime.ok) << runtime.error;
  EXPECT_TRUE(runtime.runtimeReading);
  EXPECT_EQ(runtime.faces.size(), 3U);
}

TEST(FontPreset, ReportsWhatIsWrongAndOnWhichLine) {
  const std::vector<std::pair<std::string_view, std::string_view>> wrong = {
      {"", "no sizes are given"},
      {"serif regular a.ttf\n", "no sizes are given"},
      {"sizes 20\n", "no faces are named"},
      {"sizes 20\n\nserif regular a.ttf\nsizes twenty\n",
       "line 4: a size is a number of pixels from 6 to 96, not 'twenty'"},
      {"runtime-reading yes\n", "line 1: runtime-reading is a line by itself, with nothing after it"},
      {"sizes 5\n", "line 1: a size"},
      {"sizes 97\n", "line 1: a size"},
      {"sizes 20\nui-sizes 5\n", "line 2: a size"},
      {"sizes 20\nserif regular a.ttf\nui-sizes 22\n", "the interface needs a regular face"},
      {"sizes 20\nui bold a.ttf\n", "the interface needs a regular face"},
      {"sizes 20px\n", "line 1: a size"},
      {"sizes -20\n", "line 1: a size"},
      {"sizes 20\nserif regular a.ttf\nSerif regular b.ttf\n",
       "line 3: a line begins with sizes, ui-sizes, runtime-reading, characters, family, outlines, small-capitals, "
       "oldstyle-figures, or a role"},
      {"sizes 20\nserif oblique a.ttf\n", "line 2: a style is regular, italic, bold or bold-italic, not 'oblique'"},
      {"sizes 20\nserif\n", "line 2: a style"},
      {"sizes 20\nserif bold\n", "line 2: no font file is named"},
      {"sizes 20\nserif bold # a.ttf\n", "line 2: no font file is named"},
      {"sizes 20\nserif bold a.ttf\nsans bold a.ttf\nserif bold b.ttf\n",
       "line 4: serif bold was named already, on line 2"},
      {"sizes 20\nmono regular a.ttf\ncharacters 0041\n",
       "line 3: characters are written default, U+0041 or U+0041-U+005A, not '0041'"},
      {"sizes 20\nmono regular a.ttf\ncharacters defaults\n", "line 3: characters"},
      {"sizes 20\nmono regular a.ttf\ncharacters U+\n", "line 3: characters"},
      {"sizes 20\nmono regular a.ttf\ncharacters U+110000\n", "line 3: characters"},
      {"sizes 20\nmono regular a.ttf\ncharacters U+0041-\n", "line 3: characters"},
      {"sizes 20\nmono regular a.ttf\ncharacters U+005A-U+0041\n", "line 3: characters"},
      {"sizes 20\nmono regular a.ttf\ncharacters U+00G1\n", "line 3: characters"},
  };
  for (const auto& [text, error] : wrong) {
    const Preset preset = ReadPreset(text, "/p");
    EXPECT_FALSE(preset.ok) << text;
    EXPECT_EQ(preset.error.find(error), 0U) << text << "\nreported: " << preset.error;
  }
}

TEST(FontPreset, AcceptsTheFallbackMoreThanOnceForAStyleAndKeepsItsFilesInTheOrderNamed) {
  const Preset preset = ReadPreset(
      "sizes 20\n"
      "fallback regular First.ttf\n"
      "fallback bold    Bold.ttf\n"
      "fallback regular Second.ttf\n"
      "fallback regular Third.ttf\n",
      "/p");
  ASSERT_TRUE(preset.ok) << preset.error;
  ASSERT_EQ(preset.faces.size(), 4U);
  EXPECT_EQ(preset.faces[0].path, "/p/First.ttf");
  EXPECT_EQ(preset.faces[1].style, kBold);
  EXPECT_EQ(preset.faces[2].path, "/p/Second.ttf");
  EXPECT_EQ(preset.faces[3].path, "/p/Third.ttf");
  EXPECT_EQ(preset.faces[3].line, 5U);
  // A preset names any other role only once for each style.
  for (const std::string role : {"serif", "sans", "mono"}) {
    std::string text = "sizes 20\n";
    text += role;
    text += " regular a.ttf\n";
    text += role;
    text += " regular b.ttf\n";
    std::string error = "line 3: ";
    error += role;
    error += " regular was named already, on line 2";
    EXPECT_EQ(ReadPreset(text, "/p").error, error);
  }
}

TEST(FontPreset, ReadsDefaultAmongTheCharactersAsTheSetDrawnWhenNoneAreNamed) {
  const Preset preset = ReadPreset("sizes 20\nmono regular a.ttf\ncharacters U+E000 default U+2070-U+209F\n", "/p");
  ASSERT_TRUE(preset.ok) << preset.error;
  std::vector<CodePoints> wanted = {{0xE000, 0xE000}};
  wanted.insert(wanted.end(), bn::font_tool::DefaultCharacters().begin(), bn::font_tool::DefaultCharacters().end());
  wanted.emplace_back(0x2070, 0x209F);
  EXPECT_EQ(preset.characters, wanted);
}

TEST(FontPreset, NamesTheRolesAndStylesAsAPresetWritesThem) {
  EXPECT_EQ(bn::font_tool::RoleName(FaceRole::kSerif), "serif");
  EXPECT_EQ(bn::font_tool::RoleName(FaceRole::kSans), "sans");
  EXPECT_EQ(bn::font_tool::RoleName(FaceRole::kMono), "mono");
  EXPECT_EQ(bn::font_tool::RoleName(FaceRole::kFallback), "fallback");
  EXPECT_EQ(bn::font_tool::StyleName(0), "regular");
  EXPECT_EQ(bn::font_tool::StyleName(kBold), "bold");
  EXPECT_EQ(bn::font_tool::StyleName(kItalic), "italic");
  EXPECT_EQ(bn::font_tool::StyleName(kBold | kItalic), "bold-italic");
}

// ---- Presets in parts, and the repository's own ----

std::string FileText(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  EXPECT_TRUE(file.good()) << path;
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

TEST(FontPreset, ReadsSeveralPresetsAsOne) {
  const std::vector<bn::font_tool::PresetText> parts = {
      {.name = "ladder.preset", .text = "sizes 30 22\n", .folder = "/fonts"},
      {.name = "faces.preset", .text = "serif regular a/Serif.ttf\nsans regular /abs/Sans.ttf\n", .folder = "/fonts"},
      {.name = "mono.preset",
       .text = "# The monospace face.\nmono bold Mono-Bold.ttf\nsizes 26\ncharacters U+0041\n",
       .folder = "/elsewhere"},
  };
  const Preset preset = bn::font_tool::ReadPresets(parts);
  ASSERT_TRUE(preset.ok) << preset.error;
  EXPECT_EQ(preset.sizes, (std::vector<std::uint16_t>{22, 26, 30}));
  ASSERT_EQ(preset.faces.size(), 3U);
  // Each part's files are found from its own folder.
  EXPECT_EQ(preset.faces[0].path, "/fonts/a/Serif.ttf");
  EXPECT_EQ(preset.faces[1].path, "/abs/Sans.ttf");
  EXPECT_EQ(preset.faces[2].path, "/elsewhere/Mono-Bold.ttf");
  EXPECT_EQ(preset.faces[2].line, 2U);
  EXPECT_EQ(preset.characters, (std::vector<CodePoints>{{0x41, 0x41}}));

  // An error names the part that it is in, and a face may be named only once
  // across all the parts.
  std::vector<bn::font_tool::PresetText> wrong = parts;
  wrong[2].text = "mono bold Mono-Bold.ttf\nmono heavy Mono-Heavy.ttf\n";
  EXPECT_EQ(bn::font_tool::ReadPresets(wrong).error.rfind("mono.preset: line 2: a style is ", 0), 0U);
  wrong[2].text = "serif regular Other.ttf\n";
  EXPECT_EQ(bn::font_tool::ReadPresets(wrong).error, "mono.preset: line 1: serif regular was named already, on line 1");
  // Parts that list no sizes among them, or name no faces, are not a preset.
  EXPECT_EQ(bn::font_tool::ReadPresets(std::span(parts).subspan(1, 1)).error, "no sizes are given");
  EXPECT_EQ(bn::font_tool::ReadPresets(std::span(parts).first(1)).error, "no faces are named");
  EXPECT_EQ(bn::font_tool::ReadPresets({}).error, "no sizes are given");
}

TEST(FontPreset, ReadsEachOfTheRepositorysPresetsAsAWholePresetWithEitherMonospaceFace) {
  const std::string folder = BN_FONT_PRESETS_DIR;
  for (const std::string family : {"noto", "plex", "source"}) {
    for (const std::string& mono : {std::string("courier-prime"), family}) {
      std::vector<bn::font_tool::PresetText> parts;
      for (const std::string& name : {std::string("ladder"), family, "mono-" + mono}) {
        std::string path = folder;
        path += '/';
        path += name;
        path += ".preset";
        parts.push_back({.name = name, .text = FileText(path), .folder = "/downloaded"});
      }
      const Preset preset = bn::font_tool::ReadPresets(parts);
      ASSERT_TRUE(preset.ok) << family << " with " << mono << ": " << preset.error;
      // The five steps of the ladder.
      EXPECT_EQ(preset.sizes, (std::vector<std::uint16_t>{22, 26, 30, 34, 38}));
      EXPECT_TRUE(preset.characters.empty());
      // And the capitals a paragraph may begin with, as outlines.
      EXPECT_EQ(preset.outlines.size(), bn::font_tool::DefaultOutlines().size());
      // A serif and a sans in four styles each, and a monospace face in two.
      // Every family except Noto also has a fallback face, because Noto is what
      // the others fall back to (symbols.preset adds faces of symbols to the
      // fallback of each).
      std::map<FaceRole, std::set<std::uint8_t>> styles;
      for (const bn::font_tool::FaceFile& face : preset.faces) {
        styles[face.role].insert(face.style);
        // Each file is in the folder that the build downloads to, in its
        // family's own folder.
        EXPECT_EQ(face.path.rfind("/downloaded/", 0), 0U) << face.path;
        const std::string in = face.path.substr(12, face.path.find('/', 12) - 12);
        const std::string wanted = face.role == FaceRole::kMono       ? mono
                                   : face.role == FaceRole::kFallback ? "noto"
                                                                      : family;
        EXPECT_EQ(in, wanted) << face.path;
        EXPECT_EQ(face.path.substr(face.path.size() - 4), ".ttf") << face.path;
      }
      EXPECT_EQ(styles[FaceRole::kSerif], (std::set<std::uint8_t>{0, 1, 2, 3}));
      EXPECT_EQ(styles[FaceRole::kSans], (std::set<std::uint8_t>{0, 1, 2, 3}));
      EXPECT_EQ(styles[FaceRole::kMono], (std::set<std::uint8_t>{0, kBold}));
      EXPECT_EQ(styles.count(FaceRole::kFallback), family == "noto" ? 0U : 1U);
      EXPECT_EQ(preset.faces.size(), family == "noto" ? 10U : 11U);
    }
  }
}

TEST(FontPreset, AddsTheRepositorysSymbolCharactersAndNotosSymbolFacesAfterAnyFallback) {
  const std::string folder = BN_FONT_PRESETS_DIR;
  const std::string symbols = FileText(folder + "/symbols.preset");
  for (const std::string family : {"noto", "plex", "source"}) {
    std::string faces = folder;
    faces += '/';
    faces += family;
    faces += ".preset";
    const std::vector<bn::font_tool::PresetText> parts = {
        {.name = "ladder", .text = FileText(folder + "/ladder.preset"), .folder = "/downloaded"},
        {.name = family, .text = FileText(faces), .folder = "/downloaded"},
        {.name = "mono", .text = FileText(folder + "/mono-courier-prime.preset"), .folder = "/downloaded"},
        {.name = "symbols", .text = symbols, .folder = "/downloaded"},
    };
    const Preset preset = bn::font_tool::ReadPresets(parts);
    ASSERT_TRUE(preset.ok) << family << ": " << preset.error;
    // The default set, the blocks of symbols, the full block that books black
    // out text with and the three shades, and the two- and three-em dashes.
    std::vector<CodePoints> wanted = bn::font_tool::DefaultCharacters();
    wanted.insert(wanted.end(), {{0x2070, 0x209F},
                                 {0x2300, 0x23FF},
                                 {0x2588, 0x2588},
                                 {0x2591, 0x2593},
                                 {0x25A0, 0x25FF},
                                 {0x2600, 0x27BF},
                                 {0x2E3A, 0x2E3B}});
    EXPECT_EQ(preset.characters, wanted) << family;
    // The fallback's files, in the order in which they lend glyphs: the
    // family's own fallback first, if it has one, then Noto's faces of symbols.
    std::vector<std::string> fallback;
    for (const bn::font_tool::FaceFile& face : preset.faces) {
      if (face.role == FaceRole::kFallback) {
        EXPECT_EQ(face.style, 0) << face.path;
        fallback.push_back(face.path);
      }
    }
    std::vector<std::string> wantedFallback;
    if (family != "noto") {
      wantedFallback.emplace_back("/downloaded/noto/NotoSans-Regular.ttf");
    }
    for (const std::string_view file :
         {"NotoSansMath-Regular", "NotoSansSymbols-Regular", "NotoSansSymbols2-Regular"}) {
      std::string path = "/downloaded/noto/";
      path += file;
      path += ".ttf";
      wantedFallback.push_back(path);
    }
    EXPECT_EQ(fallback, wantedFallback) << family;
    EXPECT_EQ(preset.sizes, (std::vector<std::uint16_t>{22, 26, 30, 34, 38}));
  }
}

// ---- The image, from a real font ----

// A preset of Courier Prime's regular and bold as the monospace face, with
// `rest` after them.
Preset CourierPreset(const std::string& rest) {
  const Preset preset = ReadPreset(
      "mono regular CourierPrime-Regular.ttf\n"
      "mono bold    CourierPrime-Bold.ttf\n" +
          rest,
      BN_COURIER_PRIME_DIR);
  EXPECT_TRUE(preset.ok) << preset.error;
  return preset;
}

// How much ink a glyph's picture has.
std::uint32_t InkOf(const Glyph& glyph) {
  std::uint32_t ink = 0;
  for (std::uint32_t y = 0; y < glyph.height; ++y) {
    for (std::uint32_t x = 0; x < glyph.width; ++x) {
      ink += glyph.Ink(x, y);
    }
  }
  return ink;
}

TEST(FontBuild, DrawsEachFaceAtEachSizeIntoAnImageThatFontImageOpens) {
  const Built built = BuildImage(CourierPreset("sizes 28 16\ncharacters U+0020-U+007E\n"));
  ASSERT_TRUE(built.ok) << built.error;
  EXPECT_TRUE(built.warnings.empty());
  FontImage fonts;
  ASSERT_EQ(fonts.Open(built.image), FontStatus::kOk);
  // The regular at both sizes, then the bold.
  ASSERT_EQ(fonts.Faces(), 4U);
  ASSERT_EQ(built.faces.size(), 4U);
  const std::vector<std::pair<std::uint8_t, std::uint16_t>> wanted = {{0, 16}, {0, 28}, {kBold, 16}, {kBold, 28}};
  for (std::size_t i = 0; i < 4; ++i) {
    const Face face = fonts.FaceAt(i);
    EXPECT_EQ(face.Role(), FaceRole::kMono);
    EXPECT_EQ(face.Style(), wanted[i].first);
    EXPECT_EQ(face.Size(), wanted[i].second);
    // Every ASCII character that the preset requests, and glyph 0.
    EXPECT_EQ(face.Glyphs(), 96U);
    EXPECT_EQ(built.faces[i].glyphs, 96U);
    EXPECT_EQ(built.faces[i].lacking, 0U);
    EXPECT_EQ(built.faces[i].size, face.Size());
    EXPECT_EQ(built.faces[i].ascent, face.Ascent());
    EXPECT_EQ(built.faces[i].descent, face.Descent());
    EXPECT_EQ(built.faces[i].lineHeight, face.LineHeight());
    EXPECT_EQ(built.faces[i].xHeight, face.XHeight());
    // A face's metrics are plausible for a typeface at that size.
    EXPECT_GT(face.Ascent(), face.Size() / 2);
    EXPECT_LE(face.Ascent(), face.Size() * 3 / 2);
    EXPECT_GT(face.Descent(), 0);
    EXPECT_LT(face.Descent(), face.Size());
    EXPECT_GE(face.LineHeight(), face.Size());
    EXPECT_GT(face.XHeight(), face.Size() / 4);
    EXPECT_LT(face.XHeight(), face.Ascent());
    // Its pictures are those of its characters and of glyph 0.
    Glyph glyph;
    ASSERT_TRUE(face.Missing(glyph));
    std::size_t pictures = glyph.picture.size();
    for (std::uint32_t codePoint = 0x20; codePoint <= 0x7E; ++codePoint) {
      ASSERT_TRUE(face.Find(codePoint, glyph)) << codePoint;
      pictures += glyph.picture.size();
    }
    EXPECT_EQ(built.faces[i].pictureBytes, pictures);
  }
  EXPECT_TRUE(fonts.Find(FaceRole::kMono, kBold, 28).Valid());
  EXPECT_FALSE(fonts.Find(FaceRole::kMono, kItalic, 28).Valid());
}

TEST(FontBuild, StoresTheFontsUnderlineAndStrikeOutForEachFaceInWholePixels) {
  const Built built = BuildImage(CourierPreset("sizes 6 16 28\ncharacters U+0020-U+007E\n"));
  ASSERT_TRUE(built.ok) << built.error;
  FontImage fonts;
  ASSERT_EQ(fonts.Open(built.image), FontStatus::kOk);
  EXPECT_TRUE(fonts.HasLines());
  // Courier Prime's em is 2048 units. The top of its regular's underline is 185
  // units below the baseline and the underline is 130 thick; the bold's is 155
  // below and as thick. Both strike out 554 up, 130 thick. The builder converts
  // each to pixels at the size, rounded to the nearest pixel with a half
  // rounded up. At 16, the regular's top is 1.45 below, the bold's 1.21, and
  // the strike-out is 4.33 up and 1.02 thick. At 28, the tops are 2.53 and 2.12
  // below, and the strike-out is 7.57 up and 1.78 thick. At 6 the lines are
  // 0.38 thick, and are drawn a pixel thick: the regular's top is 0.54 below,
  // the bold's 0.45, which puts it on the baseline, and the strike-out 1.62 up.
  struct Wanted {
    std::int16_t underline;
    std::uint16_t thickness;
    std::int16_t strikeout;
    std::uint16_t strikeoutThickness;
  };
  const std::vector<Wanted> wanted = {{-1, 1, 2, 1}, {-1, 1, 4, 1}, {-3, 2, 8, 2},
                                      {0, 1, 2, 1},  {-1, 1, 4, 1}, {-2, 2, 8, 2}};
  ASSERT_EQ(fonts.Faces(), wanted.size());
  for (std::size_t i = 0; i < wanted.size(); ++i) {
    const bn::draw::FaceLines lines = fonts.Lines(fonts.FaceAt(i));
    EXPECT_EQ(lines.underline, wanted[i].underline) << i;
    EXPECT_EQ(lines.underlineThickness, wanted[i].thickness) << i;
    EXPECT_EQ(lines.strikeout, wanted[i].strikeout) << i;
    EXPECT_EQ(lines.strikeoutThickness, wanted[i].strikeoutThickness) << i;
    // And the build reports what it put in the image.
    EXPECT_EQ(built.faces[i].underline, lines.underline) << i;
    EXPECT_EQ(built.faces[i].underlineThickness, lines.underlineThickness) << i;
    EXPECT_EQ(built.faces[i].strikeout, lines.strikeout) << i;
    EXPECT_EQ(built.faces[i].strikeoutThickness, lines.strikeoutThickness) << i;
  }
}

TEST(FontBuild, StoresTheSameAdvanceForEveryGlyphOfAMonospaceFace) {
  const Built built = BuildImage(CourierPreset("sizes 20 40\ncharacters U+0020-U+007E\n"));
  ASSERT_TRUE(built.ok) << built.error;
  FontImage fonts;
  ASSERT_EQ(fonts.Open(built.image), FontStatus::kOk);
  std::uint16_t at20 = 0;
  for (const std::uint16_t size : {std::uint16_t{20}, std::uint16_t{40}}) {
    const Face face = fonts.Find(FaceRole::kMono, 0, size);
    ASSERT_TRUE(face.Valid());
    Glyph glyph;
    ASSERT_TRUE(face.Find('M', glyph));
    const std::uint16_t advance = glyph.advance;
    // About six tenths of the size, in quarters of a pixel.
    EXPECT_GT(advance, size * 2);
    EXPECT_LT(advance, size * 3);
    for (std::uint32_t codePoint = 0x20; codePoint <= 0x7E; ++codePoint) {
      ASSERT_TRUE(face.Find(codePoint, glyph));
      EXPECT_EQ(glyph.advance, advance) << codePoint;
    }
    if (size == 20) {
      at20 = advance;
    } else {
      // The advance is the outline's, so twice the size is twice as far.
      EXPECT_EQ(advance, at20 * 2);
    }
  }
}

TEST(FontBuild, DrawsALetterWithInkInItsPlaceAndASpaceWithNone) {
  const Built built = BuildImage(CourierPreset("sizes 30\ncharacters U+0020-U+007E\n"));
  ASSERT_TRUE(built.ok) << built.error;
  FontImage fonts;
  ASSERT_EQ(fonts.Open(built.image), FontStatus::kOk);
  const Face regular = fonts.Find(FaceRole::kMono, 0, 30);
  const Face bold = fonts.Find(FaceRole::kMono, kBold, 30);

  Glyph space;
  ASSERT_TRUE(regular.Find(' ', space));
  EXPECT_TRUE(space.picture.empty());
  EXPECT_GT(space.advance, 0);

  Glyph x;
  ASSERT_TRUE(regular.Find('x', x));
  // It stands on the baseline and is as tall as the face's x-height.
  EXPECT_EQ(x.top, regular.XHeight());
  EXPECT_LE(x.height - x.top, 1);
  EXPECT_GE(x.height, x.top);
  EXPECT_GT(InkOf(x), 0U);
  // Some pixel of it is in full ink, but it is not a solid block of ink.
  bool full = false;
  for (std::uint32_t y = 0; y < x.height; ++y) {
    for (std::uint32_t at = 0; at < x.width; ++at) {
      full = full || x.Ink(at, y) == 3;
    }
  }
  EXPECT_TRUE(full);
  EXPECT_LT(InkOf(x), 3U * x.width * x.height / 2);

  // A p goes below the baseline, a d above the x; a full stop is small and
  // low.
  Glyph p;
  Glyph d;
  Glyph stop;
  ASSERT_TRUE(regular.Find('p', p));
  ASSERT_TRUE(regular.Find('d', d));
  ASSERT_TRUE(regular.Find('.', stop));
  EXPECT_GT(p.height - p.top, 3);
  EXPECT_GT(d.top, x.top + 3);
  EXPECT_LT(stop.top, x.top);
  EXPECT_LT(InkOf(stop), InkOf(x));

  // The bold has more ink than the regular for the same letter.
  Glyph boldX;
  ASSERT_TRUE(bold.Find('x', boldX));
  EXPECT_GT(InkOf(boldX), InkOf(x));

  // Glyph 0 is the font's own glyph for a character it lacks, and the face
  // draws something for it.
  Glyph missing;
  ASSERT_TRUE(regular.Missing(missing));
  EXPECT_GT(missing.advance, 0);
}

TEST(FontBuild, LeavesOutCharactersTheFontHasNoGlyphFor) {
  // Characters of the private use area, where Courier Prime has no glyphs,
  // among letters that it has, with some characters named twice.
  const Built built =
      BuildImage(CourierPreset("sizes 18\ncharacters U+0061-U+0063 U+E000-U+E00F\ncharacters U+0062-U+0064 U+0041\n"));
  ASSERT_TRUE(built.ok) << built.error;
  ASSERT_EQ(built.faces.size(), 2U);
  EXPECT_EQ(built.faces[0].glyphs, 6U);  // A, a to d, and glyph 0.
  EXPECT_EQ(built.faces[0].lacking, 16U);
  FontImage fonts;
  ASSERT_EQ(fonts.Open(built.image), FontStatus::kOk);
  const Face face = fonts.FaceAt(0);
  Glyph glyph;
  for (const std::uint32_t has : {0x41U, 0x61U, 0x62U, 0x63U, 0x64U}) {
    EXPECT_TRUE(face.Find(has, glyph)) << has;
  }
  for (const std::uint32_t lacks : {0x42U, 0x60U, 0x65U, 0xE000U, 0xE00FU}) {
    EXPECT_FALSE(face.Find(lacks, glyph)) << lacks;
  }
}

TEST(FontBuild, MakesTheSameImageEveryTime) {
  const Preset preset = CourierPreset("sizes 17 23\n");
  const Built first = BuildImage(preset);
  const Built second = BuildImage(preset);
  ASSERT_TRUE(first.ok) << first.error;
  ASSERT_TRUE(second.ok);
  EXPECT_EQ(first.image, second.image);
  // With no characters named, the builder draws the set that the firmware is
  // built to show: more than ASCII, and less than the whole set, because no
  // font has all of it.
  EXPECT_GT(first.faces[0].glyphs, 200U);
  EXPECT_GT(first.faces[0].lacking, 0U);
  // The image records its own length.
  ASSERT_GE(first.image.size(), 16U);
  std::size_t said = 0;
  for (std::size_t i = 0; i < 4; ++i) {
    said |= std::size_t{first.image[8 + i]} << (8 * i);
  }
  EXPECT_EQ(said, first.image.size());
}

TEST(FontBuild, RecordsTheLayoutChecksumWhereAMappedReaderCanReadIt) {
  const Built first = BuildImage(CourierPreset("sizes 17\ncharacters U+0041-U+005A\n"));
  const Built other = BuildImage(CourierPreset("sizes 23\ncharacters U+0041-U+005A\n"));
  ASSERT_TRUE(first.ok) << first.error;
  ASSERT_TRUE(other.ok) << other.error;
  bn::core::MemoryByteMap map(first.image);
  FontImage mapped;
  ASSERT_EQ(mapped.Open(map), FontStatus::kOk);
  ASSERT_TRUE(mapped.LayoutChecksum());
  EXPECT_EQ(map.Maps(), 2U);  // The header, then the head including the checksum.
  EXPECT_LT(map.MappedBytes(), first.image.size());
  FontImage whole;
  ASSERT_EQ(whole.Open(first.image), FontStatus::kOk);
  EXPECT_EQ(whole.LayoutChecksum(), mapped.LayoutChecksum());
  ASSERT_EQ(whole.Open(other.image), FontStatus::kOk);
  ASSERT_TRUE(whole.LayoutChecksum());
  EXPECT_NE(whole.LayoutChecksum(), mapped.LayoutChecksum());
}

TEST(FontBuild, WarnsOfEachStyleThatASerifOrSansLacks) {
  // Courier Prime standing in for a serif with a regular and a bold, and a
  // sans with an italic alone.
  const Preset preset = ReadPreset(
      "sizes 16\n"
      "characters U+0041-U+005A\n"
      "serif regular CourierPrime-Regular.ttf\n"
      "serif bold    CourierPrime-Bold.ttf\n"
      "mono regular  CourierPrime-Regular.ttf\n",
      BN_COURIER_PRIME_DIR);
  ASSERT_TRUE(preset.ok) << preset.error;
  const Built built = BuildImage(preset);
  ASSERT_TRUE(built.ok) << built.error;
  // The monospace face need not have more styles than it has.
  ASSERT_EQ(built.warnings.size(), 2U);
  EXPECT_EQ(built.warnings[0].find("serif italic is not named"), 0U) << built.warnings[0];
  EXPECT_EQ(built.warnings[1].find("serif bold-italic is not named"), 0U) << built.warnings[1];
  // The serif's faces come before the monospace one's, whatever the order
  // they were named in.
  ASSERT_EQ(built.faces.size(), 3U);
  EXPECT_EQ(built.faces[0].role, FaceRole::kSerif);
  EXPECT_EQ(built.faces[1].style, kBold);
  EXPECT_EQ(built.faces[2].role, FaceRole::kMono);

  const Preset noRegular =
      ReadPreset("sizes 16\ncharacters U+0041\nmono bold CourierPrime-Bold.ttf\n", BN_COURIER_PRIME_DIR);
  const Built bold = BuildImage(noRegular);
  ASSERT_TRUE(bold.ok) << bold.error;
  ASSERT_EQ(bold.warnings.size(), 1U);
  EXPECT_EQ(bold.warnings[0], "no role has a regular face");
}

// The glyph that a face assigns a character, in the form that a test compares:
// its measures and its picture's bytes.
struct GlyphSeen {
  std::uint16_t advance = 0;
  std::uint8_t width = 0;
  std::uint8_t height = 0;
  std::int8_t left = 0;
  std::int8_t top = 0;
  std::vector<std::uint8_t> picture;
  bool operator==(const GlyphSeen&) const = default;
};

GlyphSeen Seen(const Glyph& glyph) {
  return {.advance = glyph.advance,
          .width = glyph.width,
          .height = glyph.height,
          .left = glyph.left,
          .top = glyph.top,
          .picture = std::vector<std::uint8_t>(glyph.picture.begin(), glyph.picture.end())};
}

TEST(FontBuild, DrawsWhatTheFallbacksFirstFileLacksFromTheFirstFileAfterItThatHasIt) {
  // Noto Sans kerns, and Courier Prime has some mathematical symbols that Noto
  // Sans lacks, such as the division slash. Noto Sans has Greek, which Courier
  // Prime lacks, and neither has U+E000. Courier Prime's glyph for the division
  // slash is number 395, which is Noto Sans's number for the omicron, and Noto
  // Sans kerns the omicron after a tau. The first file's kerning must not apply
  // to a lent glyph through the glyph's number in the file that lends it.
  const std::string noto = std::string(BN_TEST_NOTO_DIR) + "/NotoSans-Regular.ttf";
  const std::string courier = std::string(BN_COURIER_PRIME_DIR) + "/CourierPrime-Regular.ttf";
  const std::string characters = "sizes 24\ncharacters U+0041 U+0056 U+03A4 U+03B1 U+03BF U+2215 U+E000\n";
  const auto build = [&](const std::vector<std::string>& files) {
    std::string text = characters;
    for (const std::string& file : files) {
      text += "fallback regular ";
      text += file;
      text += '\n';
    }
    const Preset preset = ReadPreset(text, "/");
    EXPECT_TRUE(preset.ok) << preset.error;
    Built built = BuildImage(preset);
    EXPECT_TRUE(built.ok) << built.error;
    return built;
  };
  const Built alone = build({noto});
  const Built lender = build({courier});
  const Built both = build({noto, courier});
  const Built turned = build({courier, noto});
  ASSERT_TRUE(alone.ok && lender.ok && both.ok && turned.ok);
  // Each image has one face, the fallback's regular, with its glyph 0 and the
  // characters that any of its files has.
  ASSERT_EQ(both.faces.size(), 1U);
  EXPECT_EQ(alone.faces[0].glyphs, 6U);
  EXPECT_EQ(alone.faces[0].lent, 0U);
  EXPECT_EQ(both.faces[0].glyphs, 7U);
  EXPECT_EQ(both.faces[0].lacking, 1U);
  EXPECT_EQ(both.faces[0].lent, 1U);
  EXPECT_EQ(turned.faces[0].glyphs, 7U);
  EXPECT_EQ(turned.faces[0].lacking, 1U);
  EXPECT_EQ(turned.faces[0].lent, 3U);

  FontImage aloneImage;
  FontImage lenderImage;
  FontImage bothImage;
  FontImage turnedImage;
  ASSERT_EQ(aloneImage.Open(alone.image), FontStatus::kOk);
  ASSERT_EQ(lenderImage.Open(lender.image), FontStatus::kOk);
  ASSERT_EQ(bothImage.Open(both.image), FontStatus::kOk);
  ASSERT_EQ(turnedImage.Open(turned.image), FontStatus::kOk);
  const Face notoFace = aloneImage.FaceAt(0);
  const Face courierFace = lenderImage.FaceAt(0);
  const Face bothFace = bothImage.FaceAt(0);
  const Face turnedFace = turnedImage.FaceAt(0);
  // The face is the first file's: its measures, its lines and its glyph 0.
  EXPECT_EQ(bothFace.Role(), FaceRole::kFallback);
  EXPECT_EQ(bothFace.Ascent(), notoFace.Ascent());
  EXPECT_EQ(bothFace.Descent(), notoFace.Descent());
  EXPECT_EQ(bothFace.LineHeight(), notoFace.LineHeight());
  EXPECT_EQ(both.faces[0].underline, alone.faces[0].underline);
  EXPECT_EQ(both.faces[0].strikeoutThickness, alone.faces[0].strikeoutThickness);
  EXPECT_EQ(turnedFace.Ascent(), courierFace.Ascent());
  Glyph seen;
  Glyph want;
  ASSERT_TRUE(bothFace.Missing(seen));
  ASSERT_TRUE(notoFace.Missing(want));
  EXPECT_EQ(Seen(seen), Seen(want));
  ASSERT_TRUE(turnedFace.Missing(seen));
  ASSERT_TRUE(courierFace.Missing(want));
  EXPECT_EQ(Seen(seen), Seen(want));
  // The face draws each character as the first file that has it draws it.
  for (const std::uint32_t codePoint : {0x41U, 0x56U, 0x3A4U, 0x3B1U, 0x3BFU}) {
    ASSERT_TRUE(bothFace.Find(codePoint, seen)) << codePoint;
    ASSERT_TRUE(notoFace.Find(codePoint, want)) << codePoint;
    EXPECT_EQ(Seen(seen), Seen(want)) << codePoint;
  }
  for (const std::uint32_t codePoint : {0x41U, 0x56U, 0x2215U}) {
    ASSERT_TRUE(turnedFace.Find(codePoint, seen)) << codePoint;
    ASSERT_TRUE(courierFace.Find(codePoint, want)) << codePoint;
    EXPECT_EQ(Seen(seen), Seen(want)) << codePoint;
  }
  for (const std::uint32_t codePoint : {0x3A4U, 0x3B1U, 0x3BFU}) {
    ASSERT_TRUE(turnedFace.Find(codePoint, seen)) << codePoint;
    ASSERT_TRUE(notoFace.Find(codePoint, want)) << codePoint;
    EXPECT_EQ(Seen(seen), Seen(want)) << codePoint;
  }
  Glyph slash;
  ASSERT_TRUE(bothFace.Find(0x2215, slash));
  ASSERT_TRUE(courierFace.Find(0x2215, want));
  EXPECT_EQ(Seen(slash), Seen(want));
  EXPECT_FALSE(bothFace.Find(0xE000, seen));
  // The first file's kerning is the face's, and a lent glyph kerns with
  // nothing.
  Glyph tau;
  Glyph omicron;
  Glyph aloneTau;
  Glyph aloneOmicron;
  ASSERT_TRUE(bothFace.Find(0x3A4, tau) && bothFace.Find(0x3BF, omicron));
  ASSERT_TRUE(notoFace.Find(0x3A4, aloneTau) && notoFace.Find(0x3BF, aloneOmicron));
  EXPECT_NE(notoFace.Kern(aloneTau, aloneOmicron), 0);
  EXPECT_EQ(bothFace.Kern(tau, omicron), notoFace.Kern(aloneTau, aloneOmicron));
  EXPECT_EQ(slash.kernFirst, 0);
  EXPECT_EQ(slash.kernSecond, 0);
  for (const std::uint32_t codePoint : {0x41U, 0x56U, 0x3A4U, 0x3BFU}) {
    Glyph other;
    ASSERT_TRUE(bothFace.Find(codePoint, other));
    EXPECT_EQ(bothFace.Kern(other, slash), 0) << codePoint;
    EXPECT_EQ(bothFace.Kern(slash, other), 0) << codePoint;
  }
  // A face of one file is unchanged.
  EXPECT_EQ(build({noto}).image, alone.image);
}

TEST(FontBuild, ReportsWhichFileItCannotReadAsAFont) {
  const Preset missing =
      ReadPreset("sizes 16\nmono regular CourierPrime-Regular.ttf\nmono bold No-Such-Font.ttf\n", BN_COURIER_PRIME_DIR);
  ASSERT_TRUE(missing.ok);
  const Built built = BuildImage(missing);
  EXPECT_FALSE(built.ok);
  EXPECT_TRUE(built.image.empty());
  EXPECT_NE(built.error.find("No-Such-Font.ttf: FreeType cannot read it as a font (named on line 3)"),
            std::string::npos)
      << built.error;

  // A file that exists and is not a font: this test's own source file.
  const Preset notAFont = ReadPreset(std::string("sizes 16\nmono regular ") + __FILE__ + "\n", "");
  ASSERT_TRUE(notAFont.ok);
  const Built second = BuildImage(notAFont);
  EXPECT_FALSE(second.ok);
  EXPECT_NE(second.error.find("FreeType cannot read it as a font (named on line 2)"), std::string::npos)
      << second.error;

  // And a file that would lend glyphs to the fallback.
  const Built lending =
      BuildImage(ReadPreset("sizes 16\nfallback regular CourierPrime-Regular.ttf\nfallback regular No-Such-Font.ttf\n",
                            BN_COURIER_PRIME_DIR));
  EXPECT_FALSE(lending.ok);
  EXPECT_NE(lending.error.find("No-Such-Font.ttf: FreeType cannot read it as a font (named on line 3)"),
            std::string::npos)
      << lending.error;
}

// ---- How many bytes an image's pictures would occupy ----

// A glyph made from `ink`, one level per pixel, `width` pixels wide.
struct Drawn {
  std::vector<std::uint8_t> packed;
  Glyph glyph;
};
Drawn GlyphOf(const std::vector<std::uint8_t>& ink, std::uint8_t width) {
  Drawn drawn;
  drawn.packed = bn::test::PackedInk(ink);
  drawn.glyph.width = width;
  drawn.glyph.height = static_cast<std::uint8_t>(ink.size() / width);
  drawn.glyph.picture = drawn.packed;
  return drawn;
}

// The levels of the pixels that `runs` encode, decoded as font/sizes.h states
// they are written.
std::vector<std::uint8_t> RunsUndone(const std::vector<std::uint8_t>& runs) {
  std::vector<std::uint8_t> ink;
  for (const std::uint8_t run : runs) {
    ink.insert(ink.end(), std::size_t{run & 0x3FU} + 1, static_cast<std::uint8_t>(run >> 6U));
  }
  return ink;
}

// What zlib inflates `deflated` to, with room for `size` bytes. `deflated` is a
// stream with nothing around it.
std::vector<std::uint8_t> Inflated(const std::vector<std::uint8_t>& deflated, std::size_t size) {
  std::vector<std::uint8_t> out(size + 1);
  z_stream stream{};
  EXPECT_EQ(inflateInit2(&stream, -15), Z_OK);
  std::vector<std::uint8_t> in = deflated;
  stream.next_in = in.data();
  stream.avail_in = static_cast<uInt>(in.size());
  stream.next_out = out.data();
  stream.avail_out = static_cast<uInt>(out.size());
  EXPECT_EQ(inflate(&stream, Z_FINISH), Z_STREAM_END);
  out.resize(stream.total_out);
  inflateEnd(&stream);
  return out;
}

TEST(FontSizes, WritesAPictureAsRunsOfPixelsOfOneLevel) {
  // Eighty pixels of full ink: a run of 64, the longest a run can be, and one
  // of 16.
  const Drawn block = GlyphOf(std::vector<std::uint8_t>(80, 3), 8);
  EXPECT_EQ(bn::font_tool::RunLength(block.glyph), (std::vector<std::uint8_t>{0xFF, 0xCF}));
  // Runs continue from one row to the next, and a single pixel is a run.
  const std::vector<std::uint8_t> ink = {0, 0, 0, 1, 1, 0, 3, 3, 3, 3, 3, 2};
  const Drawn mixed = GlyphOf(ink, 4);
  EXPECT_EQ(bn::font_tool::RunLength(mixed.glyph), (std::vector<std::uint8_t>{0x02, 0x41, 0x00, 0xC4, 0x80}));
  // A picture of no pixels has no runs.
  EXPECT_TRUE(bn::font_tool::RunLength(Glyph{}).empty());

  // Whatever the picture, its runs decode to its pixels. The test makes up
  // pictures of every shape, with runs of every length among them.
  std::uint32_t state = 12345;
  for (int trial = 0; trial < 300; ++trial) {
    const auto next = [&] {
      state = (state * 1664525U) + 1013904223U;
      return state >> 16U;
    };
    const auto width = static_cast<std::uint8_t>(1 + (next() % 40));
    const std::size_t height = 1 + (next() % 40);
    std::vector<std::uint8_t> made;
    while (made.size() < width * height) {
      made.insert(made.end(), 1 + (next() % (trial % 2 == 0 ? 3 : 200)), static_cast<std::uint8_t>(next() % 4));
    }
    made.resize(width * height);
    const Drawn drawn = GlyphOf(made, width);
    const std::vector<std::uint8_t> runs = bn::font_tool::RunLength(drawn.glyph);
    ASSERT_EQ(RunsUndone(runs), made) << trial;
    // And no two adjacent runs could have been written as one.
    for (std::size_t i = 1; i < runs.size(); ++i) {
      ASSERT_TRUE((runs[i] >> 6U) != (runs[i - 1] >> 6U) || (runs[i - 1] & 0x3FU) == 63) << trial;
    }
  }
}

TEST(FontSizes, CompressesBytesSoThatZlibRestoresThem) {
  std::vector<std::uint8_t> bytes;
  bytes.reserve(5000);
  for (int i = 0; i < 5000; ++i) {
    bytes.push_back(static_cast<std::uint8_t>((i % 7) * (i % 13)));
  }
  const std::vector<std::uint8_t> deflated = bn::font_tool::Deflated(bytes);
  EXPECT_LT(deflated.size(), bytes.size() / 4);
  EXPECT_EQ(Inflated(deflated, bytes.size()), bytes);
  // A byte, and none.
  EXPECT_EQ(Inflated(bn::font_tool::Deflated(std::vector<std::uint8_t>{0x5A}), 1), (std::vector<std::uint8_t>{0x5A}));
  EXPECT_TRUE(Inflated(bn::font_tool::Deflated({}), 0).empty());
}

TEST(FontSizes, TotalsTheBytesEachEncodingOfThePicturesTakes) {
  // Two sizes. At 20, a face of 300 glyphs, each twelve by twelve and all alike
  // except for one pixel, and a face of two glyphs; at 30, a face of 40 glyphs.
  bn::test::ImageFace many = bn::test::EmptyFace(0, 0, 20);
  for (std::uint32_t i = 0; i < 300; ++i) {
    bn::test::ImageGlyph glyph = bn::test::Block(40, 12, 12, 3);
    glyph.ink[i % 144] = 1;
    many.glyphs[0x100 + i] = glyph;
  }
  bn::test::ImageFace few = bn::test::EmptyFace(1, 0, 20);
  few.glyphs['a'] = bn::test::Block(40, 9, 9, 2);
  few.glyphs[' '] = bn::test::Blank(20);
  bn::test::ImageFace large = bn::test::EmptyFace(0, 0, 30);
  for (std::uint32_t i = 0; i < 40; ++i) {
    large.glyphs['A' + i] =
        bn::test::Block(60, static_cast<std::uint8_t>(10 + (i % 5)), 15, static_cast<std::uint8_t>(1 + (i % 3)));
  }
  const std::vector<std::uint8_t> image = bn::test::FontImageBytes({large, many, few});
  const bn::font_tool::ImageSizes sizes = bn::font_tool::MeasureImage(image);
  ASSERT_TRUE(sizes.ok) << sizes.error;
  EXPECT_EQ(sizes.imageBytes, image.size());

  // MeasureImage adds up the faces of each size together, in order of size, and
  // counts glyph 0 of each face, eight by twelve, with the rest.
  ASSERT_EQ(sizes.sizes.size(), 2U);
  EXPECT_EQ(sizes.sizes[0].size, 20);
  EXPECT_EQ(sizes.sizes[0].faces, 2U);
  EXPECT_EQ(sizes.sizes[0].glyphs, 301U + 3U);
  EXPECT_EQ(sizes.sizes[0].pictures.asTheyAre, (300U * 36U) + 24U + 21U + 24U);
  EXPECT_EQ(sizes.sizes[1].size, 30);
  EXPECT_EQ(sizes.sizes[1].faces, 1U);
  EXPECT_EQ(sizes.sizes[1].glyphs, 41U);
  EXPECT_EQ(sizes.all.faces, 3U);
  EXPECT_EQ(sizes.all.glyphs, 345U);
  EXPECT_EQ(sizes.all.pictures.asTheyAre, sizes.sizes[0].pictures.asTheyAre + sizes.sizes[1].pictures.asTheyAre);
  EXPECT_EQ(sizes.tableBytes, image.size() - sizes.all.pictures.asTheyAre);

  // Each way's total adds up what its own function produces for each glyph.
  bn::draw::FontImage fonts;
  ASSERT_EQ(fonts.Open(image), bn::draw::FontStatus::kOk);
  std::size_t runs = 0;
  std::size_t deflated = 0;
  std::size_t best = 0;
  for (std::size_t face = 0; face < fonts.Faces(); ++face) {
    for (std::uint32_t index = 0; index < fonts.FaceAt(face).Glyphs(); ++index) {
      Glyph glyph;
      ASSERT_TRUE(fonts.FaceAt(face).GlyphAt(index, glyph));
      const std::size_t asRuns = bn::font_tool::RunLength(glyph).size();
      const std::size_t byDeflate = glyph.picture.empty() ? 0 : bn::font_tool::Deflated(glyph.picture).size();
      runs += asRuns;
      deflated += byDeflate;
      best += std::min({glyph.picture.size(), asRuns, byDeflate});
    }
  }
  const bn::font_tool::PictureSizes& all = sizes.all.pictures;
  EXPECT_EQ(all.runLength, runs);
  EXPECT_EQ(all.deflate, deflated);
  EXPECT_EQ(all.best, best);
  EXPECT_EQ(all.bestAsTheyAre + all.bestRunLength + all.bestDeflate, 345U);
  // Blocks of one level are a few runs each: the best way for them.
  EXPECT_GT(all.bestRunLength, 300U);
  EXPECT_LT(all.runLength, all.asTheyAre / 4);
  EXPECT_LE(all.best, all.runLength);

  // Glyphs alike compress far better together than apart, and the more
  // together the better.
  const bn::font_tool::PictureSizes& alike = sizes.sizes[0].pictures;
  EXPECT_LT(alike.groupsOf16, alike.deflate / 2);
  EXPECT_LT(alike.groupsOf64, alike.groupsOf16);
  EXPECT_LT(alike.groupsOf256, alike.groupsOf64);
  EXPECT_LT(alike.wholeFaces, alike.groupsOf256);
  // A face of fewer glyphs than a group is one group, whatever the group.
  const bn::font_tool::PictureSizes& larger = sizes.sizes[1].pictures;
  EXPECT_EQ(larger.groupsOf64, larger.wholeFaces);
  EXPECT_EQ(larger.groupsOf256, larger.wholeFaces);
  EXPECT_GT(larger.groupsOf16, larger.wholeFaces);

  // MeasureImage rejects bytes that are not an image.
  const bn::font_tool::ImageSizes none = bn::font_tool::MeasureImage(std::span(image).first(image.size() - 1));
  EXPECT_FALSE(none.ok);
  EXPECT_EQ(none.error, "bad image");
}

TEST(FontSizes, MeasuresTheImageOfARealFont) {
  const Built built = BuildImage(CourierPreset("sizes 30 18\ncharacters U+0020-U+007E\n"));
  ASSERT_TRUE(built.ok) << built.error;
  const bn::font_tool::ImageSizes sizes = bn::font_tool::MeasureImage(built.image);
  ASSERT_TRUE(sizes.ok) << sizes.error;
  ASSERT_EQ(sizes.sizes.size(), 2U);
  EXPECT_EQ(sizes.sizes[0].size, 18);
  EXPECT_EQ(sizes.sizes[1].size, 30);
  // What the builder reported for each face.
  EXPECT_EQ(sizes.sizes[0].pictures.asTheyAre, built.faces[0].pictureBytes + built.faces[2].pictureBytes);
  EXPECT_EQ(sizes.sizes[1].pictures.asTheyAre, built.faces[1].pictureBytes + built.faces[3].pictureBytes);
  EXPECT_EQ(sizes.all.glyphs, 4U * 96U);
  // Letters drawn in grays compress, and better together.
  const bn::font_tool::PictureSizes& all = sizes.all.pictures;
  EXPECT_LT(all.best, all.asTheyAre);
  EXPECT_LT(all.groupsOf16, all.best);
  EXPECT_LT(all.wholeFaces, all.groupsOf16);
  EXPECT_GT(all.wholeFaces, all.asTheyAre / 10);
}

// ---- Outlines ----

TEST(FontPreset, ReadsTheOutlinesAPresetRequests) {
  const Preset none = ReadPreset("sizes 20\nserif regular a.ttf\n", "/p");
  ASSERT_TRUE(none.ok);
  EXPECT_TRUE(none.outlines.empty());
  const Preset some =
      ReadPreset("sizes 20\nserif regular a.ttf\noutlines U+0041-U+0043 U+00C9\noutlines U+0058  # And an X.\n", "/p");
  ASSERT_TRUE(some.ok) << some.error;
  EXPECT_EQ(some.outlines, (std::vector<CodePoints>{{0x41, 0x43}, {0xC9, 0xC9}, {0x58, 0x58}}));
  // `capitals` names the capitals that a paragraph may begin with, and a preset
  // may name other characters beside it.
  const Preset capitals = ReadPreset("sizes 20\nserif regular a.ttf\noutlines capitals U+1E9E\n", "/p");
  ASSERT_TRUE(capitals.ok) << capitals.error;
  ASSERT_EQ(capitals.outlines.size(), bn::font_tool::DefaultOutlines().size() + 1);
  EXPECT_EQ(capitals.outlines.back(), (CodePoints{0x1E9E, 0x1E9E}));
  for (const std::string_view wrong : {"outlines caps\n", "outlines 0041\n", "outlines U+0041-\n"}) {
    const Preset preset = ReadPreset("sizes 20\nserif regular a.ttf\n" + std::string(wrong), "/p");
    EXPECT_FALSE(preset.ok) << wrong;
    EXPECT_EQ(preset.error.find("line 3: outlines are written capitals, U+0041 or U+0041-U+005A, not '"), 0U)
        << preset.error;
  }
}

TEST(FontPreset, ReadsTheRepositorysPresetForSmallCapitalsAsARequestForThemAlone) {
  std::ifstream file(std::string(BN_FONT_PRESETS_DIR) + "/small-capitals.preset");
  ASSERT_TRUE(file.good());
  const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  // The test reads it after a preset of sizes and a face, as the build reads it
  // with other presets: it adds nothing else.
  const Preset preset = ReadPreset("sizes 20\nserif regular a.ttf\n" + text, BN_FONT_PRESETS_DIR);
  ASSERT_TRUE(preset.ok) << preset.error;
  EXPECT_TRUE(preset.smallCapitals);
  EXPECT_EQ(preset.faces.size(), 1U);
  EXPECT_TRUE(preset.characters.empty());
  EXPECT_TRUE(preset.outlines.empty());
}

TEST(FontPreset, ReadsWhetherAPresetRequestsSmallCapitals) {
  const Preset none = ReadPreset("sizes 20\nserif regular a.ttf\n", "/p");
  ASSERT_TRUE(none.ok);
  EXPECT_FALSE(none.smallCapitals);
  const Preset asked = ReadPreset("sizes 20\nsmall-capitals   # Of a to z.\nserif regular a.ttf\n", "/p");
  ASSERT_TRUE(asked.ok) << asked.error;
  EXPECT_TRUE(asked.smallCapitals);
  const Preset wrong = ReadPreset("sizes 20\nserif regular a.ttf\nsmall-capitals U+0061\n", "/p");
  EXPECT_FALSE(wrong.ok);
  EXPECT_EQ(wrong.error, "line 3: small-capitals is a line by itself, with nothing after it");
}

TEST(FontPreset, ReadsTheRepositorysPresetForOldstyleFiguresAsARequestForThemAlone) {
  std::ifstream file(std::string(BN_FONT_PRESETS_DIR) + "/oldstyle-figures.preset");
  ASSERT_TRUE(file.good());
  const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  const Preset preset = ReadPreset("sizes 20\nserif regular a.ttf\n" + text, BN_FONT_PRESETS_DIR);
  ASSERT_TRUE(preset.ok) << preset.error;
  EXPECT_TRUE(preset.oldstyleFigures);
  EXPECT_FALSE(preset.smallCapitals);
  EXPECT_EQ(preset.faces.size(), 1U);
  EXPECT_TRUE(preset.characters.empty());
  EXPECT_TRUE(preset.outlines.empty());
}

TEST(FontPreset, ReadsWhetherAPresetRequestsOldstyleFigures) {
  const Preset none = ReadPreset("sizes 20\nserif regular a.ttf\n", "/p");
  ASSERT_TRUE(none.ok);
  EXPECT_FALSE(none.oldstyleFigures);
  const Preset asked = ReadPreset("sizes 20\noldstyle-figures   # Of 0 to 9.\nserif regular a.ttf\n", "/p");
  ASSERT_TRUE(asked.ok) << asked.error;
  EXPECT_TRUE(asked.oldstyleFigures);
  EXPECT_FALSE(asked.smallCapitals);
  const Preset wrong = ReadPreset("sizes 20\nserif regular a.ttf\noldstyle-figures U+0030\n", "/p");
  EXPECT_FALSE(wrong.ok);
  EXPECT_EQ(wrong.error, "line 3: oldstyle-figures is a line by itself, with nothing after it");
}

TEST(FontBuild, DrawsNoSmallCapitalsOrOldstyleFiguresOfAFontWithoutThemNorOfAMonospaceFace) {
  // Courier Prime has neither, as a serif or as the monospace face that it is,
  // so the image is the same as one built without requesting them.
  const std::string faces =
      "sizes 16\ncharacters U+0020-U+007E\nserif regular CourierPrime-Regular.ttf\n"
      "mono regular  CourierPrime-Regular.ttf\n";
  const Built asked = BuildImage(ReadPreset(faces + "small-capitals\noldstyle-figures\n", BN_COURIER_PRIME_DIR));
  const Built plain = BuildImage(ReadPreset(faces, BN_COURIER_PRIME_DIR));
  ASSERT_TRUE(asked.ok) << asked.error;
  ASSERT_TRUE(plain.ok) << plain.error;
  EXPECT_EQ(asked.image, plain.image);
  for (const bn::font_tool::BuiltFace& face : asked.faces) {
    EXPECT_EQ(face.smallCapitals, 0U);
    EXPECT_EQ(face.oldstyleFigures, 0U);
  }

  // Noto Sans has both. As the sans it draws them, and as the monospace face
  // it draws neither.
  const std::string noto = std::string(BN_TEST_NOTO_DIR) + "/NotoSans-Regular.ttf";
  const Built mono = BuildImage(ReadPreset("sizes 16\ncharacters U+0020-U+007E\nsans regular " + noto +
                                               "\nmono regular " + noto + "\nsmall-capitals\noldstyle-figures\n",
                                           "/"));
  ASSERT_TRUE(mono.ok) << mono.error;
  ASSERT_EQ(mono.faces.size(), 2U);
  for (const bn::font_tool::BuiltFace& face : mono.faces) {
    if (face.role == FaceRole::kMono) {
      EXPECT_EQ(face.smallCapitals, 0U);
      EXPECT_EQ(face.oldstyleFigures, 0U);
    } else {
      EXPECT_GT(face.smallCapitals, 0U);
      EXPECT_GT(face.oldstyleFigures, 0U);
    }
  }
}

TEST(FontPreset, ExpandsTheCapitalsKeywordToTheLatinGreekAndCyrillicCapitalsWithTheirMarksAndTheDigits) {
  std::set<std::uint32_t> all;
  for (const auto& [first, last] : bn::font_tool::DefaultOutlines()) {
    ASSERT_LE(first, last);
    for (std::uint32_t codePoint = first; codePoint <= last; ++codePoint) {
      EXPECT_TRUE(all.insert(codePoint).second) << "U+" << std::hex << codePoint << " appears twice";
    }
  }
  // 434 capitals, the 14 marks that may stand before one, and ten digits.
  EXPECT_EQ(all.size(), 458U);
  for (const std::uint32_t has :
       {0x41U, 0x5AU, 0xC9U, 0xDEU, 0x152U, 0x218U, 0x391U,  0x3A9U,  0x410U,  0x42FU, 0x52EU,
        0x22U, 0x27U, 0xA1U, 0xABU, 0xBBU,  0xBFU,  0x2018U, 0x201EU, 0x203AU, 0x30U,  0x39U}) {
    EXPECT_TRUE(all.contains(has)) << std::hex << has;
  }
  // No lowercase letter, no sign among the letters, and nothing from the blocks
  // that are left for a preset to name.
  for (const std::uint32_t hasNot : {0x61U, 0xD7U, 0xDFU, 0x153U, 0x3B1U, 0x430U, 0x1E00U, 0x1F08U, 0x201BU, 0x20U}) {
    EXPECT_FALSE(all.contains(hasNot)) << std::hex << hasNot;
  }
}

// Courier Prime as a serif in two styles and as the monospace face, at one
// size, with `rest` after them.
Preset SerifPreset(const std::string& rest) {
  const Preset preset = ReadPreset(
      "sizes 16\ncharacters U+0041-U+0044\n"
      "serif regular CourierPrime-Regular.ttf\n"
      "serif bold    CourierPrime-Bold.ttf\n"
      "mono regular  CourierPrime-Regular.ttf\n" +
          rest,
      BN_COURIER_PRIME_DIR);
  EXPECT_TRUE(preset.ok) << preset.error;
  return preset;
}

TEST(FontBuild, KeepsTheOutlinesAPresetRequestsForEveryFaceButAMonospaceOne) {
  const Built built = BuildImage(SerifPreset("outlines U+0041-U+0043 U+0020 U+E000\n"));
  ASSERT_TRUE(built.ok) << built.error;
  ASSERT_EQ(built.outlines.size(), 2U);
  for (const bn::font_tool::BuiltOutlines& outlines : built.outlines) {
    EXPECT_EQ(outlines.role, FaceRole::kSerif);
    // The font's own measures, in its units.
    EXPECT_EQ(outlines.units, 2048);
    EXPECT_EQ(outlines.ascent, 1600);
    EXPECT_EQ(outlines.descent, 700);
    EXPECT_GT(outlines.capHeight, 1100);
    EXPECT_LT(outlines.capHeight, 1300);
    EXPECT_GT(outlines.xHeight, 800);
    EXPECT_LT(outlines.xHeight, outlines.capHeight);
    EXPECT_EQ(outlines.glyphs, 4U);
    EXPECT_EQ(outlines.lacking, 1U);
    EXPECT_EQ(outlines.leftOut, 0U);
    EXPECT_GT(outlines.points, 30U);
    EXPECT_GT(outlines.outlineBytes, 60U);
  }
  EXPECT_EQ(built.outlines[0].style, 0);
  EXPECT_EQ(built.outlines[1].style, kBold);

  FontImage fonts;
  ASSERT_EQ(fonts.Open(built.image), FontStatus::kOk);
  EXPECT_EQ(fonts.Faces(), 3U);
  ASSERT_EQ(fonts.OutlineFaces(), 2U);
  EXPECT_FALSE(fonts.FindOutlines(FaceRole::kMono, 0).Valid());
  const bn::draw::OutlineFace face = fonts.FindOutlines(FaceRole::kSerif, 0);
  ASSERT_TRUE(face.Valid());
  EXPECT_EQ(face.Units(), 2048);
  EXPECT_EQ(face.CapHeight(), built.outlines[0].capHeight);
  EXPECT_EQ(face.Glyphs(), 4U);
  // A capital's outline stands on the baseline and is about as high as the
  // face's capital height. Every glyph of a monospace font has the same
  // advance, and a space has no outline.
  bn::draw::OutlineGlyph space;
  ASSERT_TRUE(face.Find(' ', space));
  EXPECT_TRUE(space.outline.empty());
  for (const std::uint32_t letter : {0x41U, 0x42U, 0x43U}) {
    bn::draw::OutlineGlyph glyph;
    ASSERT_TRUE(face.Find(letter, glyph)) << letter;
    EXPECT_EQ(glyph.advance, space.advance);
    bn::draw::OutlineBox box;
    std::uint32_t points = 0;
    ASSERT_TRUE(bn::draw::OutlineReader::Measure(glyph.outline, box, points));
    EXPECT_GT(points, 8U);
    EXPECT_NEAR(box.top, face.CapHeight(), 40) << letter;
    EXPECT_NEAR(box.bottom, 0, 40) << letter;
    EXPECT_GT(box.left, 0);
    EXPECT_LT(box.right, glyph.advance);
  }
  bn::draw::OutlineGlyph none;
  EXPECT_FALSE(face.Find('D', none));
  EXPECT_FALSE(face.Find(0xE000, none));

  // And LetterPainter fills it into a letter of that height at a given size: at
  // 100 pixels to the em, 58 pixels, with the bold heavier than the regular.
  const auto inkOf = [&fonts, &space](std::uint8_t style) {
    const bn::draw::OutlineFace of = fonts.FindOutlines(FaceRole::kSerif, style);
    bn::draw::OutlineGlyph glyph;
    EXPECT_TRUE(of.Find('B', glyph));
    std::vector<std::int16_t> cells(bn::draw::LetterPainter::CellsFor(255, 16));
    std::vector<std::uint8_t> gray(bn::draw::LetterPainter::GrayFor(255, 16));
    std::vector<std::uint8_t> picture(bn::draw::PictureBytes(255, 255));
    bn::draw::LetterPainter painter(cells, gray);
    EXPECT_EQ(painter.Begin(glyph, of.Units(), 100 * bn::draw::kFixedOne, picture), bn::draw::LetterStatus::kOk);
    while (painter.Step()) {
    }
    EXPECT_EQ(painter.Status(), bn::draw::LetterStatus::kOk);
    EXPECT_NEAR(painter.Measures().height, 58, 3);
    EXPECT_EQ(painter.Measures().advance, ((space.advance * 400) + 1024) / 2048);  // To the nearest quarter.
    std::uint32_t ink = 0;
    for (std::size_t i = 0; i < std::size_t{painter.Measures().width} * painter.Measures().height; ++i) {
      ink += (std::uint32_t{picture[i / 4]} >> (6U - ((i % 4) * 2))) & 3U;
    }
    return ink;
  };
  const std::uint32_t regular = inkOf(0);
  EXPECT_GT(regular, 1500U);
  EXPECT_GT(inkOf(kBold), regular + (regular / 10));
}

TEST(FontBuild, BuildsAnImageWithNoOutlinesUnlessThePresetRequestsThem) {
  const Built without = BuildImage(SerifPreset(""));
  ASSERT_TRUE(without.ok) << without.error;
  EXPECT_TRUE(without.outlines.empty());
  FontImage fonts;
  ASSERT_EQ(fonts.Open(without.image), FontStatus::kOk);
  EXPECT_EQ(fonts.OutlineFaces(), 0U);
  // Its faces match those of an image with outlines: the same pictures, each
  // placed further on by the length of the outlines' records.
  const Built with = BuildImage(SerifPreset("outlines capitals\n"));
  ASSERT_TRUE(with.ok) << with.error;
  ASSERT_EQ(with.outlines.size(), 2U);
  EXPECT_EQ(with.faces.size(), without.faces.size());
  FontImage other;
  ASSERT_EQ(other.Open(with.image), FontStatus::kOk);
  Glyph before;
  Glyph after;
  ASSERT_TRUE(fonts.FaceAt(1).Find('C', before));
  ASSERT_TRUE(other.FaceAt(1).Find('C', after));
  EXPECT_EQ(after.pictureAt, before.pictureAt + (2 * 36));
  EXPECT_EQ(std::vector<std::uint8_t>(after.picture.begin(), after.picture.end()),
            std::vector<std::uint8_t>(before.picture.begin(), before.picture.end()));
  // Courier Prime has the capitals of Latin and little else: of the 458
  // requested, most of the Greek and Cyrillic are lacking.
  EXPECT_EQ(with.outlines[0].glyphs + with.outlines[0].lacking, 458U);
  EXPECT_GT(with.outlines[0].glyphs, 100U);
  EXPECT_GT(with.outlines[0].lacking, 100U);
}

// ---- Stems lined up with the pixels ----

// The runs of ink along the row of a glyph's picture that is `up` pixels above
// the baseline, each written as its pixels' levels: "332" for two pixels of
// full ink and one of dark gray.
std::vector<std::string> RunsAcross(const Glyph& glyph, int up) {
  std::vector<std::string> runs;
  const int y = glyph.top - 1 - up;
  if (y < 0 || y >= glyph.height) {
    return runs;
  }
  std::string run;
  for (std::uint32_t x = 0; x < glyph.width; ++x) {
    const std::uint8_t ink = glyph.Ink(x, static_cast<std::uint32_t>(y));
    if (ink > 0) {
      run += static_cast<char>('0' + ink);
    } else if (!run.empty()) {
      runs.push_back(run);
      run.clear();
    }
  }
  if (!run.empty()) {
    runs.push_back(run);
  }
  return runs;
}

Preset NotoSansPreset(const std::string& rest) {
  const Preset preset =
      ReadPreset("sans regular " + std::string(BN_TEST_NOTO_DIR) + "/NotoSans-Regular.ttf\n" + rest, "/");
  EXPECT_TRUE(preset.ok) << preset.error;
  return preset;
}

TEST(FontBuild, DrawsEveryStemOfAnUprightFaceAlikeInEveryLetter) {
  // Noto Sans's lowercase stems all have the same width, and a row across these
  // letters halfway up the x-height meets their stems and nothing else. Each
  // stem is drawn as the same columns of ink in every one of these letters, at
  // every size of the ladder. Drawn where their outlines put them, the stems of
  // these letters take two to four forms at each size.
  const Built built = BuildImage(NotoSansPreset("sizes 22 26 30 34 38\ncharacters U+0061-U+007A\n"));
  ASSERT_TRUE(built.ok) << built.error;
  FontImage fonts;
  ASSERT_EQ(fonts.Open(built.image), FontStatus::kOk);
  ASSERT_EQ(fonts.Faces(), 5U);
  for (std::size_t i = 0; i < fonts.Faces(); ++i) {
    const Face face = fonts.FaceAt(i);
    // Each way a stem is drawn, and the letters in which it is drawn that way.
    std::map<std::string, std::string> stems;
    for (const char letter : std::string_view("hilmnru")) {
      Glyph glyph;
      ASSERT_TRUE(face.Find(static_cast<std::uint32_t>(letter), glyph)) << letter;
      for (const std::string& run : RunsAcross(glyph, face.XHeight() / 2)) {
        stems[run] += letter;
      }
    }
    std::string said;
    for (const auto& [run, letters] : stems) {
      said.append(" ").append(run).append(" in ").append(letters).append(";");
    }
    EXPECT_EQ(stems.size(), 1U) << face.Size() << " px:" << said;
    // Among them are b, d, h, i, k, l, m, n, p, q, r and u, which have straight
    // stems, and not o, which is round.
    EXPECT_GE(built.faces[i].stemsLinedUp, 12U);
    EXPECT_LT(built.faces[i].stemsLinedUp, 26U);
  }
}

TEST(FontBuild, RecordsHowFarItMovedAGlyphsSidesExceptInAFontOfOneWidth) {
  // In Noto Sans at 30 pixels, the n's stems are moved, and so its sides;
  // an o has no stems, and its sides are where its outline puts them.
  const Built noto = BuildImage(NotoSansPreset("sizes 30\ncharacters U+0061-U+007A\n"));
  ASSERT_TRUE(noto.ok) << noto.error;
  FontImage fonts;
  ASSERT_EQ(fonts.Open(noto.image), FontStatus::kOk);
  std::size_t moved = 0;
  for (std::uint32_t letter = 'a'; letter <= 'z'; ++letter) {
    Glyph glyph;
    ASSERT_TRUE(fonts.FaceAt(0).Find(letter, glyph)) << letter;
    moved += glyph.leftMoved != 0 || glyph.rightMoved != 0 ? 1 : 0;
    // A stem moves at most a pixel, plus a pixel if the builder shifts the
    // whole glyph back.
    EXPECT_LT(std::abs(glyph.leftMoved), 128) << letter;
    EXPECT_LT(std::abs(glyph.rightMoved), 128) << letter;
  }
  EXPECT_GE(moved, 10U);
  Glyph o;
  ASSERT_TRUE(fonts.FaceAt(0).Find('o', o));
  EXPECT_EQ(o.leftMoved, 0);
  EXPECT_EQ(o.rightMoved, 0);

  // Courier Prime's letters all have one width, and keep it: the builder lines
  // up their stems, and the glyphs record no move of their sides.
  const Built courier = BuildImage(CourierPreset("sizes 20 30\ncharacters U+0061-U+007A\n"));
  ASSERT_TRUE(courier.ok) << courier.error;
  ASSERT_EQ(fonts.Open(courier.image), FontStatus::kOk);
  for (std::size_t i = 0; i < fonts.Faces(); ++i) {
    EXPECT_GT(courier.faces[i].stemsLinedUp, 0U);
    for (std::uint32_t letter = 'a'; letter <= 'z'; ++letter) {
      Glyph glyph;
      ASSERT_TRUE(fonts.FaceAt(i).Find(letter, glyph)) << letter;
      EXPECT_EQ(glyph.leftMoved, 0) << letter;
      EXPECT_EQ(glyph.rightMoved, 0) << letter;
    }
  }
}

TEST(FontBuild, LinesUpNoStemOfAnItalicFace) {
  const Built built = BuildImage(NotoSansPreset("sans italic " + std::string(BN_TEST_NOTO_DIR) +
                                                "/NotoSerif-Italic.ttf\nsizes 30\ncharacters U+0061-U+007A\n"));
  ASSERT_TRUE(built.ok) << built.error;
  ASSERT_EQ(built.faces.size(), 2U);
  for (const auto& face : built.faces) {
    if ((face.style & kItalic) != 0) {
      EXPECT_EQ(face.stemsLinedUp, 0U);
    } else {
      EXPECT_GE(face.stemsLinedUp, 12U);
    }
  }
}

}  // namespace
