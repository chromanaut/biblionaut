// The fuzz target for the composer of a letter and its marks
// (epub/mark_composer.h), which reads a book's text as it comes.
//
// What it is given:
//
//   byte 0   bits 0 to 3:  one less than how many bytes each piece of the
//                          text is given in
//            bit 4:        pieces end only where a character does, so that
//                          none is cut in two (and a piece is longer for
//                          it); otherwise anywhere
//            bits 5 to 7:  the composer let go of after every so many
//                          pieces, as where an element begins or ends; 0
//                          for never but at the end
//
//   then the text.
//
// What has to hold, whatever the bytes are:
//
//   - the text that comes out is the text as Unicode's own way of composing
//     makes it (UAX #15, its sample code's way), worked out here over all
//     of it at once: each piece read as UTF-8 by itself, so that a
//     character cut in two is bytes that are none; those bytes, and each
//     letting go, ending what composes; a run of more than kMostMarks
//     marks cut as by a character that composes with nothing; and each run
//     of marks put in order of its classes first. The composer holds back
//     and lets go of text piece by piece, and has to come to the same;
//   - nothing comes out longer than it went in, composing only ever making
//     text shorter or leaving it as long;
//   - each piece is done with in a number of calls no more than its bytes
//     and two, and once let go of the composer holds nothing.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/utf8.h"
#include "epub/mark_composer.h"
#include "fuzz_support.h"
#include "unicode/composition.h"

namespace {

using bn::epub::MarkComposer;

// What the text is, read as the composer is given it: a character, a byte
// that is none, or where the composer was let go of. A barrier is where a
// run of marks was cut, a starter that composes with nothing.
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

// A stretch of characters with nothing that ends composing in it, composed:
// a barrier after every kMostMarks marks in a row; each run of marks put in
// order of its classes, stably; and then UAX #15's sample code's composing.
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
  // The sample code: the starter so far and the class of the last
  // character kept after it, 256 where the stretch begins with a mark.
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

// The text as composing makes it, worked out over all of it at once.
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
  const std::string_view text(reinterpret_cast<const char*>(data + 1), size - 1);  // NOLINT: bytes as text.

  MarkComposer composer;
  std::string out;
  std::vector<Unit> units;
  std::size_t pieces = 0;
  std::size_t from = 0;
  while (from < text.size()) {
    std::size_t to = std::min(text.size(), from + pieceBytes);
    if (wholeCharacters) {
      // On to the end of the character the piece would end in.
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
