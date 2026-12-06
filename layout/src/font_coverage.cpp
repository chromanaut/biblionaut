#include "layout/font_coverage.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "epub/character_set.h"
#include "layout/face_measure.h"

namespace bn::layout {

namespace {

// Calls `each` with every character of a row of the set.
template <typename Each>
void ForEachCharacter(const epub::CharacterSet& set, std::size_t index, Each each) noexcept {
  const std::uint32_t first = set.RowNumber(index) << 8U;
  const std::span<const std::uint8_t, epub::kCharacterRowBits> bits = set.RowBits(index);
  for (std::uint32_t i = 0; i < 256; ++i) {
    if (((std::uint32_t{bits[i / 8]} >> (i % 8)) & 1U) != 0) {
      each(first + i);
    }
  }
}

}  // namespace

bool FontCoverage::Counts(std::uint32_t codePoint) noexcept {
  return codePoint >= 0x20 && (codePoint < 0x7F || codePoint > 0x9F) && FaceMeasure::Drawn(codePoint);
}

void FontCoverage::Begin(epub::CharacterSet& set, draw::FontImage& fonts) noexcept {
  set_ = &set;
  fonts_ = &fonts;
  faceIndex_ = 0;
  face_ = draw::Face{};
  sifted_ = false;
  row_ = 0;
  done_ = false;
  counted_ = 0;
  lacking_ = 0;
  facesUnread_ = 0;
}

bool FontCoverage::Step() noexcept {
  if (done_) {
    return false;
  }
  epub::CharacterSet& set = *set_;
  if (row_ < set.Rows()) {
    if (!sifted_) {
      ForEachCharacter(set, row_, [&set](std::uint32_t character) {
        if (!Counts(character)) {
          set.Remove(character);
        }
      });
    } else {
      ForEachCharacter(set, row_, [&set, this](std::uint32_t character) {
        draw::Glyph glyph;
        if (face_.Find(character, glyph)) {
          set.Remove(character);
        }
      });
    }
    ++row_;
    return true;
  }
  // The rows are gone through: on to the next face, letting go of this one.
  row_ = 0;
  if (!sifted_) {
    sifted_ = true;
    counted_ = set.Count();
  } else {
    fonts_->ReleaseFaces();
    ++faceIndex_;
  }
  for (; counted_ > 0 && faceIndex_ < fonts_->Faces(); ++faceIndex_) {
    face_ = fonts_->FaceAt(faceIndex_);
    if (fonts_->Hold(face_)) {
      return true;
    }
    ++facesUnread_;
  }
  face_ = draw::Face{};
  lacking_ = set.Count();
  done_ = true;
  return false;
}

std::string_view SayCharacters(const CharactersFound& found, std::span<char, kMostCharactersSaid> room) noexcept {
  std::size_t used = 0;
  const auto add = [&room, &used](int length) {
    used = std::min<std::size_t>(used + (length < 0 ? 0 : static_cast<std::size_t>(length)), room.size() - 1);
  };
  add(std::snprintf(room.data(), room.size(), "characters: %lu in %lu row%s%s", static_cast<unsigned long>(found.count),
                    static_cast<unsigned long>(found.rows), found.rows == 1 ? "" : "s",
                    found.whole ? "" : ", and more with no room"));
  if (found.fonts) {
    add(std::snprintf(room.subspan(used).data(), room.size() - used,
                      "; %lu drawn, %lu of them in no face of the fonts%s", static_cast<unsigned long>(found.counted),
                      static_cast<unsigned long>(found.lacking),
                      found.facesUnread ? ", whose faces were not all read" : ""));
  }
  add(std::snprintf(room.subspan(used).data(), room.size() - used, "."));
  return {room.data(), used};
}

}  // namespace bn::layout
