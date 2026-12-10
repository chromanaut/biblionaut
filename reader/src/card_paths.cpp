#include "reader/card_paths.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

#include "core/checksum.h"

namespace bn::reader {

std::string BundleName(std::string_view epubPath) {
  constexpr std::string_view kEpubEnding = ".epub";
  constexpr std::string_view kBundleEnding = ".bundle";
  const std::size_t slash = epubPath.rfind('/');
  std::string_view name = epubPath;
  if (slash != std::string_view::npos) {
    name.remove_prefix(slash + 1);
  }
  if (name.size() >= kEpubEnding.size()) {
    std::string_view ending = name;
    ending.remove_prefix(name.size() - kEpubEnding.size());
    bool same = true;
    for (std::size_t at = 0; at < ending.size(); ++at) {
      const char ch = ending[at];
      same = same && (ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch) == kEpubEnding[at];
    }
    if (same) {
      name.remove_suffix(kEpubEnding.size());
    }
  }
  if (name.size() > kBundleNameStart) {
    // The start ends between two characters, not inside one: a byte of the
    // form 10xxxxxx continues a character of UTF-8.
    std::size_t kept = kBundleNameStart;
    while (kept > 0 && (static_cast<unsigned char>(name[kept]) & 0xC0U) == 0x80U) {
      --kept;
    }
    name.remove_suffix(name.size() - kept);
  }
  // The checksum of the path in lower case, a piece at a time.
  std::uint32_t sum = 0;
  std::array<std::uint8_t, 64> piece{};
  for (std::size_t at = 0; at < epubPath.size(); at += piece.size()) {
    const std::size_t count = std::min(piece.size(), epubPath.size() - at);
    for (std::size_t i = 0; i < count; ++i) {
      const auto byte = static_cast<std::uint8_t>(epubPath[at + i]);
      piece[i] = byte >= 'A' && byte <= 'Z' ? static_cast<std::uint8_t>(byte - 'A' + 'a') : byte;
    }
    sum = core::Crc32(std::span<const std::uint8_t>(piece.data(), count), sum);
  }
  std::string bundle(name);
  bundle += '~';
  constexpr std::string_view kHex = "0123456789abcdef";
  for (unsigned shift = 32; shift != 0; shift -= 4) {
    bundle += kHex[(sum >> (shift - 4)) & 0xFU];
  }
  bundle += kBundleEnding;
  return bundle;
}

}  // namespace bn::reader
