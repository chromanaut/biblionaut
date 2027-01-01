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

namespace bn::fonts {

// Calls `add` with the plan index of every glyph that setting `text` may need:
// the missing glyph, the space, the x, the hyphen, each character, and each
// ligature of two or three consecutive characters. Returns false as soon as
// `add` does. With `requireCoverage`, also returns false at a character that
// the font lacks.
bool CollectParagraph(const auto& plan, std::string_view text, const auto& add, bool requireCoverage = false,
                      draw::LetterForms forms = {}) {
  const auto hyphen = plan.Index(0x2010);
  if (!add(0) || !add(plan.Index(' ')) || !add(plan.Index('x')) || !add(hyphen != 0 ? hyphen : plan.Index('-'))) {
    return false;
  }
  // The last two characters. Collect every ligature that ends at the current
  // character. Include a short ligature that is part of a longer ligature,
  // because a line can end inside the longer ligature.
  std::uint32_t first = 0;
  std::uint32_t second = 0;
  for (std::size_t at = 0; at < text.size();) {
    const auto ch = core::CharacterAt(text, at);
    at += ch.bytes;
    const auto code = ch.good ? ch.codePoint : core::kReplacementCharacter;
    // layout::FaceMeasure draws nothing for the soft hyphen, the word joiners,
    // and the two presentation selectors, and the setter consumes the line
    // break. No ligature crosses any of them.
    if (code == '\n' || code == 0xAD || code == 0x2060 || code == 0xFEFF || code == 0xFE0E || code == 0xFE0F) {
      first = second = 0;
      continue;
    }
    const auto current = plan.Index(forms.Code(code));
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

// Returns the plan indices that `text` needs, in memory from `scratch`. They
// begin with `selected`, in the same order, and the new ones follow in the
// plan's order. Without `text`, selects the whole face. Returns an empty span
// if the selection would exceed `limit`, KerningTable::kMostGlyphs, or
// `scratch`, or if `requireCoverage` is true and the font lacks a character.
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

}  // namespace bn::fonts
