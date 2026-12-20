#include "reader/card_paths.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

#include "core/checksum.h"
#include "core/text.h"
#include "core/utf8.h"

namespace bn::reader {

namespace {

void AppendHex(std::string& name, std::uint32_t value, unsigned bits) {
  constexpr std::string_view kHex = "0123456789abcdef";
  for (unsigned shift = bits; shift != 0; shift -= 4) {
    name += kHex[(value >> (shift - 4)) & 0xFU];
  }
}

}  // namespace

std::string BundleName(std::string_view epubPath) {
  constexpr std::string_view kBundleEnding = ".bundle";
  const std::size_t slash = epubPath.rfind('/');
  std::string_view name = epubPath;
  if (slash != std::string_view::npos) {
    name.remove_prefix(slash + 1);
  }
  if (core::EndsWithButForCase(name, kBookEnding)) {
    name.remove_suffix(kBookEnding.size());
  }
  // The start ends between two characters, not inside one.
  name = core::Part(name, 0, core::WholeCharacterBytes(name, kBundleNameStart));
  // The checksum of the path in lower case, a piece at a time.
  std::uint32_t sum = 0;
  std::array<std::uint8_t, 64> piece{};
  for (std::size_t at = 0; at < epubPath.size(); at += piece.size()) {
    const std::size_t count = std::min(piece.size(), epubPath.size() - at);
    for (std::size_t i = 0; i < count; ++i) {
      piece[i] = static_cast<std::uint8_t>(core::AsciiLower(epubPath[at + i]));
    }
    sum = core::Crc32(std::span<const std::uint8_t>(piece.data(), count), sum);
  }
  std::string bundle(name);
  bundle += '~';
  AppendHex(bundle, sum, 32);
  bundle += kBundleEnding;
  return bundle;
}

std::string PageIndexPath(std::string_view epubPath, std::uint16_t documents, std::uint32_t layout) {
  std::string path(kPageIndexFolder);
  path += '/';
  path += BundleName(epubPath);
  path += '.';
  AppendHex(path, documents, 16);
  path += '.';
  AppendHex(path, layout, 32);
  return path;
}

}  // namespace bn::reader
