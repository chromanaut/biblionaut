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
  if (!bn::hw::host::ReadWholeFile(path, file) || !metrics.Open(file, role, bn::font_tool::DefaultCharacters())) {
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
