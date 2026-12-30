#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "core/arena.h"
#include "core/utf8.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/kerning_table.h"

namespace bn::font_tool {

// Visit the same entries in the host and bounded trials, stopping as
// soon as the caller runs out of room.
bool CollectParagraph(const auto& plan, std::string_view text, const auto& add, bool requireCoverage = false,
                      draw::LetterForms forms = {}) {
  const auto hyphen = plan.Index(0x2010);
  if (!add(0) || !add(plan.Index(' ')) || !add(plan.Index('x')) || !add(hyphen != 0 ? hyphen : plan.Index('-'))) {
    return false;
  }
  // Keep substitutions for any two- or three-character slice, including
  // shorter alternatives if the line ends inside a longer ligature.
  std::uint32_t first = 0;
  std::uint32_t second = 0;
  for (std::size_t at = 0; at < text.size();) {
    const auto ch = core::CharacterAt(text, at);
    at += ch.bytes;
    const auto code = ch.good ? ch.codePoint : core::kReplacementCharacter;
    // The setter consumes forced breaks. FaceMeasure omits soft hyphens
    // and word joiners. None can join letters into a ligature across it.
    // This monochrome reader draws the ordinary symbol for either
    // presentation selector, just as FaceMeasure does during placement.
    if (code == '\n' || code == 0xAD || code == 0x2060 || code == 0xFEFF || code == 0xFE0E || code == 0xFE0F) {
      first = second = 0;
      continue;
    }
    const auto current = plan.Index(forms.Code(code));
    // The missing glyph belongs to every selection. Its presence cannot
    // prove that a fixed selection covers a character in the book.
    if (requireCoverage && (!ch.good || current == 0)) {
      return false;
    }
    if (!add(current)) {
      return false;
    }
    if (second != 0 && current != 0) {
      for (std::size_t i = 0; i < plan.Ligatures(); ++i) {
        const auto row = plan.LigatureAt(i);
        if (row.third == 0 ? row.first == second && row.second == current
                           : row.first == first && row.second == second && row.third == current) {
          if (!add(row.glyph)) {
            return false;
          }
        }
      }
    }
    first = second;
    second = current;
  }
  return true;
}

// Keep the existing indices as a prefix. Pass no text to select the
// entire face. An empty result means the request exceeded a limit.
inline std::span<const std::uint32_t> SelectParagraph(const draw::FacePlan& plan, core::Arena& scratch,
                                                      std::span<const std::uint32_t> selected, std::size_t limit,
                                                      std::optional<std::string_view> text,
                                                      bool requireCoverage = false, draw::LetterForms forms = {}) {
  auto next = scratch.AllocateArray<std::uint32_t>(std::min({limit, plan.Glyphs(), draw::KerningTable::kMostGlyphs}));
  const auto prefix = selected.size();
  if (next.empty() || prefix > next.size()) {
    return {};
  }
  std::ranges::copy(selected, next.begin());
  std::size_t count = prefix;
  // At most 64 entries. Append only the new ones, in plan order.
  const auto add = [&](std::uint32_t index) {
    if (std::ranges::contains(next.first(count), index)) {
      return true;
    }
    if (count == next.size()) {
      return false;
    }
    next[count++] = index;
    return true;
  };
  if (!text) {
    for (std::uint32_t i = 0; i < plan.Glyphs(); ++i) {
      if (!add(i)) {
        return {};
      }
    }
  } else if (!CollectParagraph(plan, *text, add, requireCoverage, forms)) {
    return {};
  }
  next = next.first(count);
  std::ranges::sort(next.subspan(prefix));
  return next;
}

}  // namespace bn::font_tool
