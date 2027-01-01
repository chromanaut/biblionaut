#include "draw/face_plan.h"

#include "core/checksum.h"
#include "core/endian.h"

namespace bn::draw {

bool FacePlan::Bind(std::span<const std::uint8_t> font, std::span<const std::uint8_t> image) noexcept {
  if (font.empty()) {
    *this = {};
    return false;
  }
  return BindChecked(font, image, core::Crc32(font));
}

bool FacePlan::BindChecked(std::span<const std::uint8_t> font, std::span<const std::uint8_t> image,
                           std::uint32_t fileChecksum) noexcept {
  *this = {};
  if (image.size() < kHeaderBytes + 4) {
    return false;
  }
  const auto magic = core::LoadLe32(image, 0);
  if (magic != kMagic && magic != kHintMapMagic) {
    return false;
  }
  const auto checksum = core::LoadLe32(image, 4);
  const std::size_t characters = core::LoadLe32(image, 8);
  const std::size_t glyphs = core::LoadLe32(image, 12);
  const std::size_t ligatures = core::LoadLe32(image, 16);
  // A plan has at most the missing glyph, every code point, and every 16-bit
  // glyph number. Without this limit, the products below could overflow 32
  // bits.
  if (characters > 0x110000 || glyphs <= characters || glyphs > characters + 65536 || ligatures > 255) {
    return false;
  }
  const auto body = image.subspan(kHeaderBytes, image.size() - kHeaderBytes - 4);
  auto end = 4 * (characters + glyphs) + 8 * ligatures;
  if (end > body.size() || core::LoadLe32(image, image.size() - 4) != core::Crc32(image.first(image.size() - 4)) ||
      checksum != fileChecksum) {
    return false;
  }
  FacePlan plan;
  plan.characters_ = body.first(characters * 4);
  plan.glyphs_ = body.subspan(characters * 4, glyphs * 4);
  plan.ligatures_ = body.subspan((characters + glyphs) * 4, ligatures * 8);
  for (std::uint32_t i = 1; i <= characters; ++i) {
    const auto code = plan.Character(i);
    if (code > 0x10FFFF || (i > 1 && code <= plan.Character(i - 1))) {
      return false;
    }
    if (code == ' ') {
      plan.space_ = i;
    }
  }
  std::uint32_t largest = 0;
  for (std::uint32_t i = 0; i < glyphs; ++i) {
    const auto glyph = plan.FontGlyph(i);
    if (glyph > largest) {
      largest = glyph;
    }
    if (glyph > UINT16_MAX || (glyph == 0) != (i == 0)) {
      return false;
    }
  }
  for (std::size_t i = 0; i < ligatures; ++i) {
    const auto row = plan.LigatureAt(i);
    if (row.first == 0 || row.first >= glyphs || row.second == 0 || row.second >= glyphs || row.third >= glyphs ||
        row.glyph == 0 || row.glyph >= glyphs) {
      return false;
    }
  }
  if (magic == kHintMapMagic) {
    const std::size_t bytes = largest / 8 + 1;
    if (bytes > body.size() - end) {
      return false;
    }
    plan.hints_ = body.subspan(end, bytes);
    end += bytes;
  }
  if (!plan.kerning_.OpenWithChecksum(body.subspan(end), checksum, core::Crc32(plan.glyphs_))) {
    return false;
  }
  plan.font_ = font;
  plan.checksum_ = checksum;
  plan.imageChecksum_ = core::LoadLe32(image, image.size() - 4);
  *this = plan;
  return true;
}

std::uint32_t FacePlan::Index(std::uint32_t code) const noexcept {
  // Most fonts have all of printable ASCII, in code order after the space. Try
  // that position first: it takes one read of flash, and the binary search
  // below takes about a dozen.
  if (code >= ' ' && code <= '~') {
    const auto guess = space_ + (code - ' ');
    if (Character(guess) == code) {
      return guess;
    }
  }
  std::size_t low = 0;
  std::size_t high = characters_.size() / 4;
  while (low < high) {
    const auto mid = low + (high - low) / 2;
    const auto value = core::LoadLe32(characters_, mid * 4);
    if (value == code) {
      return static_cast<std::uint32_t>(mid + 1);
    }
    if (value < code) {
      low = mid + 1;
    } else {
      high = mid;
    }
  }
  return 0;
}

std::uint32_t FacePlan::Character(std::uint32_t index) const noexcept {
  return index == 0 || index > characters_.size() / 4 ? kUnencoded
                                                      : core::LoadLe32(characters_, (index - 1) * std::size_t{4});
}

std::uint32_t FacePlan::FontGlyph(std::uint32_t index) const noexcept {
  return index >= Glyphs() ? 0 : core::LoadLe32(glyphs_, index * std::size_t{4});
}

FacePlan::Ligature FacePlan::LigatureAt(std::size_t index) const noexcept {
  if (index >= Ligatures()) {
    return {};
  }
  const auto at = index * 8;
  return {core::LoadLe16(ligatures_, at), core::LoadLe16(ligatures_, at + 2), core::LoadLe16(ligatures_, at + 4),
          core::LoadLe16(ligatures_, at + 6)};
}

}  // namespace bn::draw
