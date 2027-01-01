// bn-builtin-pack builds the image of the book viewer's fonts partition
// (docs/fonts.md; draw/builtin_face.h describes the layout).
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/byte_map.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "draw/builtin_face.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "font/build.h"
#include "font/preset.h"
#include "font/size_metrics.h"
#include "fonts/script_faces.h"
#include "hw/read_file.h"

namespace {
using bn::draw::BuiltinFace;
using bn::draw::FaceRole;

// Returns whether FreeType hints the character's glyph. The auto-hinter
// allocates tables for each script and feature that it meets, and only the
// tables for these characters are known to fit on an X4. Superscripts and
// ordinals, even those in Latin-1, would need more tables.
bool HintCharacter(std::uint32_t c) {
  return (c >= 0x20 && c <= 0x7E) || (c >= 0xA0 && c <= 0xA9) || (c >= 0xAB && c <= 0xB1) || (c >= 0xB4 && c <= 0xB8) ||
         (c >= 0xBB && c <= 0x24F) || (c >= 0x1E00 && c <= 0x1EFF) || (c >= 0x2000 && c <= 0x200A) ||
         (c >= 0x2010 && c <= 0x2027) || (c >= 0x202F && c <= 0x203A) || c == 0x20AC ||
         (c >= bn::draw::kFirstSmallCapital && c < bn::draw::kFirstSmallCapital + 26) ||
         (c >= bn::draw::kFirstOldstyleFigure && c < bn::draw::kFirstOldstyleFigure + 10);
}

bool Add(std::span<std::uint8_t> pack, std::size_t index, const char* path, std::size_t& page) {
  // Map every character that the font has. The plan needs only a few bytes for
  // each, and does not depend on the sizes.
  constexpr std::array<bn::font_tool::CodePoints, 2> kScalars{{{0, 0xD7FF}, {0xE000, 0x10FFFF}}};
  const auto role = BuiltinFace::kFiles[index].family.kind;
  std::vector<std::uint8_t> file;
  bn::font_tool::SizeMetrics metrics;
  const bool variants = role == FaceRole::kSerif || role == FaceRole::kSans;
  if (!bn::hw::host::ReadWholeFile(path, file) ||
      !metrics.Open(file, role, kScalars, {}, {.smallCapitals = variants, .oldstyleFigures = variants})) {
    return false;
  }
  const bool symbols = role == FaceRole::kFallback;
  const auto plan = metrics.PlanImage(
      symbols ? +[](std::uint32_t c) { return c == ' ' || c == 'x' || c == '-' || c == 0x2010; } : HintCharacter);
  bn::draw::FacePlan mapped;
  if (!mapped.Bind(file, plan)) {
    return false;
  }
  // The characters whose measurements each row holds. The last two words add
  // the glyphs of the font's ligatures. Two characters can share a glyph, so
  // the index can have fewer entries than this text has characters.
  constexpr std::string_view kText =
      " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_\x60"
      "abcdefghijklmnopqrstuvwxyz{|}~ “”—‘’–…«» ffi ffl";
  const auto pages =
      (BuiltinFace::kHeaderBytes + file.size() + plan.size() + BuiltinFace::kPageBytes - 1) / BuiltinFace::kPageBytes;
  if (pages > BuiltinFace::kMaxPages || page + pages > BuiltinFace::kStoreAt / BuiltinFace::kPageBytes) {
    return false;
  }
  const auto directory = pack.subspan(BuiltinFace::kImageLimit, BuiltinFace::kDirectoryBytes);
  bn::core::StoreLe16(directory, 4 + 4 * index, static_cast<std::uint16_t>(page));
  bn::core::StoreLe16(directory, 6 + 4 * index, static_cast<std::uint16_t>(pages));
  const auto slot = pack.subspan(page * BuiltinFace::kPageBytes, pages * BuiltinFace::kPageBytes);
  page += pages;
  const auto data = slot.subspan(BuiltinFace::kHeaderBytes);
  if (plan.empty() || file.size() > data.size() || plan.size() > data.size() - file.size()) {
    return false;
  }
  bn::core::StoreLe32(slot, 0, BuiltinFace::kMagic);
  bn::core::StoreLe32(slot, 4, static_cast<std::uint32_t>(index));
  bn::core::StoreLe32(slot, 8, static_cast<std::uint32_t>(file.size()));
  bn::core::StoreLe32(slot, 12, static_cast<std::uint32_t>(plan.size()));
  // These measurements let the viewer lay out common text without opening the
  // font.
  const auto rows = slot.subspan(20, BuiltinFace::kMetricsBytes);
  // A symbol file's rows need only the line metrics and the space.
  for (auto size = BuiltinFace::kFirstSize; size <= BuiltinFace::kLastSize; ++size) {
    if (metrics.PrepareParagraph(size, symbols ? " " : kText, BuiltinFace::kBaseCount,
                                 bn::font_tool::SizeMetrics::Coverage::kReplace) !=
        bn::font_tool::SizeMetrics::Preparation::kReady) {
      return false;
    }
    const auto face = metrics.Face();
    const auto lines = metrics.Lines();
    bn::draw::Glyph space;
    if (!face.Find(' ', space) || face.LineHeight() == 0) {
      return false;
    }
    const auto row = rows.subspan(BuiltinFace::kIndexBytes + (size - BuiltinFace::kFirstSize) * BuiltinFace::kRowBytes,
                                  BuiltinFace::kRowBytes);
    bn::core::StoreLe16(row, 0, static_cast<std::uint16_t>(face.Ascent()));
    bn::core::StoreLe16(row, 2, static_cast<std::uint16_t>(face.Descent()));
    bn::core::StoreLe16(row, 4, face.LineHeight());
    bn::core::StoreLe16(row, 6, space.advance);
    bn::core::StoreLe16(row, 8, static_cast<std::uint16_t>(lines.underline));
    bn::core::StoreLe16(row, 10, lines.underlineThickness);
    bn::core::StoreLe16(row, 12, static_cast<std::uint16_t>(lines.strikeout));
    bn::core::StoreLe16(row, 14, lines.strikeoutThickness);
    std::map<std::uint32_t, std::uint32_t> base;
    for (std::uint32_t i = 0; i < face.Glyphs(); ++i) {
      const auto number = metrics.FontGlyph(i);
      if (!mapped.LightHint(number)) {
        return false;
      }
      base.emplace(number, i);
    }
    // All rows share one index, so each size must select the same glyphs.
    std::size_t at = 0;
    auto records = row.subspan(BuiltinFace::kLines);
    for (const auto& [number, local] : base) {
      if (size == BuiltinFace::kFirstSize) {
        bn::core::StoreLe32(rows, at, number);
      } else if (bn::core::LoadLe32(rows, at) != number) {
        return false;
      }
      at += 4;
      bn::draw::Glyph glyph;
      if (!face.GlyphAt(local, glyph)) {
        return false;
      }
      const bn::draw::StoredGlyph stored{glyph.advance, glyph.width,     glyph.height,     glyph.left,
                                         glyph.top,     glyph.leftMoved, glyph.rightMoved, {}};
      std::ranges::copy(stored.Head(), records.begin());
      records = records.subspan(BuiltinFace::kRecord);
    }
    if (at < BuiltinFace::kIndexBytes && bn::core::LoadLe32(rows, at) != UINT32_MAX) {
      return false;
    }
  }
  bn::core::StoreLe32(slot, 16, bn::core::Crc32(rows, bn::core::Crc32(file)));
  std::ranges::copy(file, data.begin());
  // The plan ends at the end of the last page. The viewer can then map the plan
  // without the font file, and a plan that fits in a page needs only one page
  // of address space.
  std::ranges::copy(plan, slot.last(plan.size()).begin());
  std::printf("%s: %zu font bytes, %zu plan bytes\n", path, file.size(), plan.size());
  return true;
}
bool AddScript(std::span<std::uint8_t> slot, const std::string& path) {
  std::vector<std::uint8_t> file;
  if (!bn::hw::host::ReadWholeFile(path.c_str(), file) || file.empty() ||
      file.size() > slot.size() - BuiltinFace::kScriptHeader) {
    std::fprintf(stderr, "Cannot install interface fallback %s.\n", path.c_str());
    return false;
  }
  bn::core::StoreLe32(slot, 0, BuiltinFace::kScriptMagic);
  bn::core::StoreLe32(slot, 4, static_cast<std::uint32_t>(file.size()));
  bn::core::StoreLe32(slot, 8, bn::core::Crc32(file));
  std::ranges::copy(file, slot.subspan(BuiltinFace::kScriptHeader).begin());
  return true;
}

// Builds the raster image with the reading families of the preset `path`, so
// that the Text menu shows their names. `preset` receives the combined presets,
// which also name the files for the directory.
bool ReadingImage(const std::string& path, const std::string& presets, const std::string& fonts,
                  bn::font_tool::Preset& preset, std::vector<std::uint8_t>& pack) {
  std::vector<bn::font_tool::PresetText> texts;
  for (const auto* name : {"builtin", "noto", "mono-noto", "oldstyle-figures", "small-capitals"}) {
    auto& part = texts.emplace_back();
    part.name = presets + "/" + name + ".preset";
    part.folder = fonts;
    if (!bn::hw::host::ReadWholeFile(part.name, part.text)) {
      std::fprintf(stderr, "Cannot read %s.\n", part.name.c_str());
      return false;
    }
  }
  std::string text;
  if (!bn::hw::host::ReadWholeFile(path, text)) {
    std::fprintf(stderr, "Cannot read %s.\n", path.c_str());
    return false;
  }
  preset = bn::font_tool::ReadPresets(texts);
  const auto folder = std::filesystem::path(path).parent_path().string();
  if (!preset.ok || !bn::font_tool::ReplaceReadingFamilies(preset, text, folder)) {
    std::fprintf(stderr, "%s: %s\n", path.c_str(), preset.error.c_str());
    return false;
  }
  auto built = bn::font_tool::BuildImage(preset);
  if (!built.ok) {
    std::fprintf(stderr, "%s: %s\n", path.c_str(), built.error.c_str());
    return false;
  }
  pack = std::move(built.image);
  return true;
}
}  // namespace

int main(int argc, char** argv) {
  const bool custom = argc > 1 && std::string_view(argv[1]) == "--reading";
  if (custom ? argc != 6 : (argc != 4 && argc != 5)) {
    std::fprintf(stderr,
                 "usage: bn-builtin-pack IMAGE NOTO_DIR OUT [UPDATE]\n"
                 "       bn-builtin-pack --reading PRESET PRESETS_DIR FONTS_DIR OUT_DIR\n");
    return 1;
  }
  std::vector<std::uint8_t> pack;
  bn::font_tool::Preset preset;
  const std::string noto = custom ? std::string(argv[4]) + "/noto" : argv[2];
  if (custom) {
    if (!ReadingImage(argv[2], argv[3], argv[4], preset, pack)) {
      return 1;
    }
  } else if (!bn::hw::host::ReadWholeFile(argv[1], pack)) {
    std::fprintf(stderr, "Cannot read %s.\n", argv[1]);
    return 1;
  }
  bn::draw::FontImage image;
  if (pack.size() > BuiltinFace::kScriptsAt || image.Open(pack) != bn::draw::FontStatus::kOk ||
      bn::core::LoadLe32(pack, 8) != pack.size() ||
      bn::draw::FontCatalog(image).NearestSize({{FaceRole::kUi}, 0}, 1) == 0) {
    std::fprintf(stderr, "Expected a complete raster image with an interface face before the file directory.\n");
    return 1;
  }
  image.Close();
  pack.resize(BuiltinFace::kPartitionBytes, 0xFF);
  std::size_t offset = BuiltinFace::kScriptsAt;
  for (const auto& script : bn::fonts::kScripts) {
    const auto length = std::size_t{4096} * script.sectors;
    if (length > BuiltinFace::kSourcesAt - offset ||
        !AddScript(std::span(pack).subspan(offset, length), noto + "/" + std::string(script.name) + "-Regular.ttf")) {
      return 1;
    }
    offset += length;
  }
  const auto directory = std::span(pack).subspan(BuiltinFace::kImageLimit, BuiltinFace::kDirectoryBytes);
  bn::core::StoreLe32(directory, 0, BuiltinFace::kMagic);
  std::size_t page = BuiltinFace::kFirstPage;
  constexpr std::array kFamilies{"NotoSerif", "NotoSans", "NotoSansMono"};
  constexpr std::array kSymbols{"NotoSansMath", "NotoSansSymbols", "NotoSansSymbols2"};
  constexpr std::array kStyles{"Regular", "Bold", "Italic", "BoldItalic"};
  for (std::size_t i = 0; i < BuiltinFace::kFiles.size(); ++i) {
    const auto id = BuiltinFace::kFiles[i];
    const auto family = id.family.kind == FaceRole::kFallback ? kSymbols[id.family.number]
                                                              : kFamilies[std::to_underlying(id.family.kind)];
    auto path = noto + "/" + family + "-" + kStyles[id.style] + ".ttf";
    if (custom && id.family.kind != FaceRole::kFallback) {
      const auto face = std::ranges::find_if(
          preset.faces, [id](const auto& file) { return file.role == id.family.kind && file.style == id.style; });
      if (face == preset.faces.end()) {
        std::fprintf(stderr, "Missing built-in face at slot %zu.\n", i);
        return 1;
      }
      path = face->path;
    }
    if (!Add(pack, i, path.c_str(), page)) {
      std::fprintf(stderr, "Cannot prepare a built-in font slot for %s.\n", path.c_str());
      return 1;
    }
  }
  bn::core::StoreLe32(directory, directory.size() - 4, bn::core::Crc32(directory.first(directory.size() - 4)));
  bn::core::MemoryByteMap map(pack);
  BuiltinFace check;
  std::ostringstream pins;
  for (const auto id : BuiltinFace::kFiles) {
    if (!check.Open(map, id)) {
      std::fprintf(stderr, "Cannot reopen a built-in font.\n");
      return 1;
    }
    pins << std::hex << std::uppercase << std::setfill('0') << std::setw(8) << check.Plan().Checksum() << '\n';
  }
  // The update ends where the glyph store begins, so the device keeps its
  // glyphs.
  const auto write = [&](const char* path, std::size_t length) {
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(pack.data()), static_cast<std::streamsize>(length));
    out.close();
    if (!out) {
      std::fprintf(stderr, "Cannot write %s.\n", path);
      return false;
    }
    return true;
  };
  if (custom) {
    const auto dir = std::string(argv[5]) + "/";
    if (!write((dir + "fonts.bin").c_str(), pack.size()) ||
        !write((dir + "fonts-update.bin").c_str(), BuiltinFace::kStoreAt)) {
      return 1;
    }
    std::ofstream out(dir + "fonts.crc");
    out << pins.str();
    out.close();
    if (!out) {
      std::fprintf(stderr, "Cannot write %sfonts.crc.\n", dir.c_str());
      return 1;
    }
  } else if (!write(argv[3], pack.size()) || (argc == 5 && !write(argv[4], BuiltinFace::kStoreAt))) {
    return 1;
  }
  return 0;
}
