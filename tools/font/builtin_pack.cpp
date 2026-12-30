// Build the optional partition image without linking font data into the app.
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <span>
#include <utility>
#include <vector>

#include "core/byte_map.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "draw/builtin_face.h"
#include "draw/font.h"
#include "font/preset.h"
#include "font/size_metrics.h"
#include "hw/read_file.h"

namespace {
using bn::draw::BuiltinFace;
using bn::draw::FaceRole;

bool Add(std::span<std::uint8_t> pack, FaceRole role, const char* path) {
  std::vector<std::uint8_t> file;
  bn::font_tool::SizeMetrics metrics;
  const bool variants = role == FaceRole::kSerif || role == FaceRole::kSans;
  if (!bn::hw::host::ReadWholeFile(path, file) ||
      !metrics.Open(file, role, bn::font_tool::DefaultCharacters(), {},
                    {.smallCapitals = variants, .oldstyleFigures = variants})) {
    return false;
  }
  const auto plan = metrics.PlanImage();
  const auto index = std::to_underlying(role);
  const auto slot = pack.subspan(BuiltinFace::kImageLimit + index * BuiltinFace::kSlotBytes, BuiltinFace::kSlotBytes);
  const auto data = slot.subspan(BuiltinFace::kHeaderBytes);
  if (plan.empty() || file.size() > data.size() || plan.size() > data.size() - file.size()) {
    return false;
  }
  bn::core::StoreLe32(slot, 0, BuiltinFace::kMagic);
  bn::core::StoreLe32(slot, 4, index);
  bn::core::StoreLe32(slot, 8, static_cast<std::uint32_t>(file.size()));
  bn::core::StoreLe32(slot, 12, static_cast<std::uint32_t>(plan.size()));
  // A block needs its line box before the first word reaches the setter.
  const auto rows = slot.subspan(20, BuiltinFace::kMetricsBytes);
  for (auto size = BuiltinFace::kFirstSize; size <= BuiltinFace::kLastSize; ++size) {
    if (metrics.PrepareParagraph(size, "x ", 8) != bn::font_tool::SizeMetrics::Preparation::kReady) {
      return false;
    }
    const auto face = metrics.Face();
    const auto lines = metrics.Lines();
    bn::draw::Glyph space;
    if (!face.Find(' ', space) || face.LineHeight() == 0) {
      return false;
    }
    const auto row = rows.subspan((size - BuiltinFace::kFirstSize) * BuiltinFace::kRowBytes, BuiltinFace::kRowBytes);
    bn::core::StoreLe16(row, 0, static_cast<std::uint16_t>(face.Ascent()));
    bn::core::StoreLe16(row, 2, static_cast<std::uint16_t>(face.Descent()));
    bn::core::StoreLe16(row, 4, face.LineHeight());
    bn::core::StoreLe16(row, 6, space.advance);
    bn::core::StoreLe16(row, 8, static_cast<std::uint16_t>(lines.underline));
    bn::core::StoreLe16(row, 10, lines.underlineThickness);
    bn::core::StoreLe16(row, 12, static_cast<std::uint16_t>(lines.strikeout));
    bn::core::StoreLe16(row, 14, lines.strikeoutThickness);
  }
  bn::core::StoreLe32(slot, 16, bn::core::Crc32(rows, bn::core::Crc32(file)));
  std::ranges::copy(file, data.begin());
  std::ranges::copy(plan, data.subspan(file.size()).begin());
  bn::core::MemoryByteMap map(pack);
  BuiltinFace check;
  if (!check.Open(map, role)) {
    return false;
  }
  std::printf("%s: %zu font bytes, %zu plan bytes\n", path, file.size(), plan.size());
  return true;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 6) {
    std::fprintf(stderr, "usage: bn-builtin-pack IMAGE SERIF SANS MONO OUT\n");
    return 1;
  }
  std::vector<std::uint8_t> pack;
  bn::draw::FontImage image;
  if (!bn::hw::host::ReadWholeFile(argv[1], pack) || pack.size() > BuiltinFace::kImageLimit ||
      image.Open(pack) != bn::draw::FontStatus::kOk || bn::core::LoadLe32(pack, 8) != pack.size() ||
      bn::draw::FontCatalog(image).NearestSize({{FaceRole::kUi}, 0}, 1) == 0) {
    std::fprintf(stderr, "Expected a complete raster image with an interface face in at most 11 MiB.\n");
    return 1;
  }
  image.Close();
  pack.resize(BuiltinFace::kPartitionBytes, 0xFF);
  for (const auto role : {FaceRole::kSerif, FaceRole::kSans, FaceRole::kMono}) {
    const auto* path = argv[2 + std::to_underlying(role)];
    if (!Add(pack, role, path)) {
      std::fprintf(stderr, "Cannot prepare a built-in font slot for %s.\n", path);
      return 1;
    }
  }
  std::ofstream out(argv[5], std::ios::binary);
  out.write(reinterpret_cast<const char*>(pack.data()), static_cast<std::streamsize>(pack.size()));
  out.close();
  if (!out) {
    std::fprintf(stderr, "Cannot write %s.\n", argv[5]);
    return 1;
  }
  return 0;
}
