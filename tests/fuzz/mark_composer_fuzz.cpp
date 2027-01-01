// The fuzz target for the composer of letters and combining marks
// (epub/mark_composer.h).
//
// The input:
//
//   byte 0   bits 0 to 3:  the number of bytes in each piece of text, minus one
//            bit 4:        extend each piece to the end of its last character;
//                          otherwise a piece can end inside a character
//            bits 5 to 7:  after how many pieces the target flushes the
//                          composer; 0 to flush only at the end
//   the rest the text
//
// The target checks that:
//
//   - the output equals the text as the target composes it all at once, with
//     the sample code of Unicode Standard Annex #15. Like the composer, the
//     target decodes each piece by itself, composes nothing across a flush or
//     across bytes that are not UTF-8, cuts a run of more than kMostMarks
//     marks, and sorts each run of marks by combining class;
//   - the output is no longer than the input;
//   - a piece needs at most two more calls of Next() than it has bytes, and the
//     composer holds nothing after a flush.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/utf8.h"
#include "epub/mark_composer.h"
#include "fuzz_support.h"
#include "unicode/composition.h"

namespace {

using bn::epub::MarkComposer;

// One unit of the text as the composer receives it: a character, a byte that is
// not UTF-8, or a flush (kLetGo). The target also inserts a barrier where it
// cuts a run of marks. A barrier acts as a starter (a character of combining
// class 0) that composes with nothing.
struct Unit {
  enum class Kind : std::uint8_t { kCharacter, kByte, kLetGo, kBarrier };
  Kind kind = Kind::kCharacter;
  std::uint32_t character = 0;
  char byte = 0;
};

void Append(std::string& out, std::uint32_t c) {
  if (c < 0x80) {
    out += static_cast<char>(c);
  } else if (c < 0x800) {
    out += static_cast<char>(0xC0U | (c >> 6U));
    out += static_cast<char>(0x80U | (c & 0x3FU));
  } else if (c < 0x10000) {
    out += static_cast<char>(0xE0U | (c >> 12U));
    out += static_cast<char>(0x80U | ((c >> 6U) & 0x3FU));
    out += static_cast<char>(0x80U | (c & 0x3FU));
  } else {
    out += static_cast<char>(0xF0U | (c >> 18U));
    out += static_cast<char>(0x80U | ((c >> 12U) & 0x3FU));
    out += static_cast<char>(0x80U | ((c >> 6U) & 0x3FU));
    out += static_cast<char>(0x80U | (c & 0x3FU));
  }
}

std::uint32_t ClassOf(const Unit& unit) {
  return unit.kind == Unit::Kind::kCharacter ? bn::unicode::CombiningClass(unit.character) : 0U;
}

// Composes characters with no flush and no invalid byte among them. Inserts a
// barrier after every kMostMarks consecutive marks, sorts each run of marks
// by combining class with a stable sort, and then composes the characters as
// the sample code of UAX #15 does.
void ComposeStretch(const std::vector<Unit>& stretch, std::string& out) {
  std::vector<Unit> cut;
  std::size_t inRow = 0;
  for (const Unit& unit : stretch) {
    if (ClassOf(unit) == 0) {
      inRow = 0;
    } else if (inRow++ == MarkComposer::kMostMarks) {
      cut.push_back({.kind = Unit::Kind::kBarrier, .character = 0, .byte = 0});
      inRow = 1;
    }
    cut.push_back(unit);
  }
  for (std::size_t from = 0; from < cut.size();) {
    std::size_t to = from;
    while (to < cut.size() && ClassOf(cut[to]) != 0) {
      ++to;
    }
    std::stable_sort(cut.begin() + static_cast<std::ptrdiff_t>(from), cut.begin() + static_cast<std::ptrdiff_t>(to),
                     [](const Unit& a, const Unit& b) { return ClassOf(a) < ClassOf(b); });
    from = to == from ? from + 1 : to;
  }
  if (cut.empty()) {
    return;
  }
  // As in the sample code: the current starter, and the class of the last
  // character kept after it. If the first character is a mark, the class is
  // 256, so that nothing composes with that mark.
  std::vector<Unit> kept = {cut[0]};
  std::size_t starter = 0;
  std::uint32_t lastClass = ClassOf(cut[0]) != 0 ? 256U : 0U;
  for (std::size_t i = 1; i < cut.size(); ++i) {
    const Unit& unit = cut[i];
    const std::uint32_t ofIt = ClassOf(unit);
    const bool canCompose = kept[starter].kind == Unit::Kind::kCharacter && unit.kind == Unit::Kind::kCharacter;
    const std::uint32_t composed = canCompose && (lastClass < ofIt || lastClass == 0)
                                       ? bn::unicode::Composed(kept[starter].character, unit.character)
                                       : 0U;
    if (composed != 0) {
      kept[starter].character = composed;
      continue;
    }
    if (ofIt == 0) {
      starter = kept.size();
    }
    lastClass = ofIt;
    kept.push_back(unit);
  }
  for (const Unit& unit : kept) {
    if (unit.kind == Unit::Kind::kCharacter) {
      Append(out, unit.character);
    }
  }
}

// Composes the whole text at once.
std::string Expected(const std::vector<Unit>& units) {
  std::string out;
  std::vector<Unit> stretch;
  for (const Unit& unit : units) {
    if (unit.kind == Unit::Kind::kCharacter) {
      stretch.push_back(unit);
      continue;
    }
    ComposeStretch(stretch, out);
    stretch.clear();
    if (unit.kind == Unit::Kind::kByte) {
      out += unit.byte;
    }
  }
  ComposeStretch(stretch, out);
  return out;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 1) {
    return 0;
  }
  const std::uint32_t choices = data[0];
  const std::size_t pieceBytes = (choices & 0x0FU) + 1U;
  const bool wholeCharacters = (choices & 0x10U) != 0;
  const std::size_t letGoEvery = (choices >> 5U) & 0x07U;
  const std::string_view text(reinterpret_cast<const char*>(data + 1), size - 1);  // NOLINT: to read bytes as text.

  MarkComposer composer;
  std::string out;
  std::vector<Unit> units;
  std::size_t pieces = 0;
  std::size_t from = 0;
  while (from < text.size()) {
    std::size_t to = std::min(text.size(), from + pieceBytes);
    if (wholeCharacters) {
      // Extends the piece to the end of its last character.
      std::size_t at = from;
      while (at < to) {
        at += bn::core::CharacterAt(text, at).bytes;
      }
      to = at;
    }
    const std::string_view piece = text.substr(from, to - from);
    for (std::size_t at = 0; at < piece.size();) {
      const bn::core::Character c = bn::core::CharacterAt(piece, at);
      units.push_back(c.good ? Unit{.kind = Unit::Kind::kCharacter, .character = c.codePoint, .byte = 0}
                             : Unit{.kind = Unit::Kind::kByte, .character = 0, .byte = piece[at]});
      at += c.good ? c.bytes : 1;
    }
    composer.Give(piece);
    std::size_t calls = 0;
    for (std::string_view next = composer.Next(); !next.empty(); next = composer.Next()) {
      out += next;
      ++calls;
      BN_FUZZ_CHECK(calls <= piece.size() + 2, "a piece took more calls than it has bytes");
    }
    ++pieces;
    if (letGoEvery != 0 && pieces % letGoEvery == 0) {
      out += composer.Flush();
      units.push_back({.kind = Unit::Kind::kLetGo, .character = 0, .byte = 0});
      BN_FUZZ_CHECK(!composer.Holding(), "something held after it was let go of");
    }
    from = to;
  }
  out += composer.Flush();
  BN_FUZZ_CHECK(!composer.Holding(), "something held after it was let go of");
  BN_FUZZ_CHECK(out.size() <= text.size(), "the text came out longer than it went in");
  BN_FUZZ_CHECK(out == Expected(units), "the text is not as composing it all at once makes it");
  return 0;
}
