// The fuzz target for the caser, which applies CSS's `text-transform` to a
// book's text (epub/text_caser.h).
//
// The input:
//
//   byte 0   bits 0 and 1: the transform: none, uppercase, lowercase, or
//                          capitalize
//            bits 2 to 5:  how much more room than kMostCasedBytes each call
//                          has to write into
//   byte 1   how many bytes of the text the caser passes before it cases the
//            rest, modulo the text's length plus one
//   the rest the text
//
// The target checks that:
//
//   - each call reads at least one character, and writes at most its room and
//     at most three times the bytes that it reads;
//   - the text cased in several calls equals the text cased in one call;
//   - with no transform, the text stays the same. In uppercase and lowercase,
//     each character becomes its mapping by unicode::MapCase(), and bytes that
//     are not UTF-8 stay the same. With capitalize, a character stays the same
//     or, if uppercase would change it, becomes its titlecase mapping;
//   - Pass(), which skips text, leaves the caser in the same state as copying
//     that text, so the caser treats the text that follows in the same way.

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "core/utf8.h"
#include "epub/style_stack.h"
#include "epub/text_caser.h"
#include "fuzz_support.h"
#include "unicode/case.h"

namespace {

using bn::epub::StyleTransform;
using bn::epub::TextCaser;

std::string Encoded(const bn::unicode::CaseMapping& mapping) {
  std::string out;
  for (std::size_t i = 0; i < mapping.count; ++i) {
    std::array<char, bn::core::kMostCharacterBytes> bytes{};
    out.append(bytes.data(), bn::core::EncodeCharacter(mapping.characters[i], bytes));
  }
  return out;
}

// Cases `text` in calls that each have `room` bytes to write into, and checks
// the bounds of each call.
std::string CasedInParts(TextCaser& caser, std::string_view text, StyleTransform transform, std::size_t room) {
  std::string out;
  std::string part(room, '\0');
  std::size_t from = 0;
  while (from < text.size()) {
    const TextCaser::Cased done = caser.Case(text.substr(from), transform, part);
    BN_FUZZ_CHECK(done.read > 0, "a call with room for a character read none");
    BN_FUZZ_CHECK(from + done.read <= text.size(), "a call read past the text");
    BN_FUZZ_CHECK(done.written <= room, "a call wrote past its room");
    BN_FUZZ_CHECK(done.written <= 3 * done.read, "a call wrote more than three times what it read");
    if (done.read == 0) {
      break;
    }
    out.append(part.data(), done.written);
    from += done.read;
  }
  return out;
}

// Checks the cased text against the mapping of each character.
void CheckMapped(std::string_view text, std::string_view out, StyleTransform transform) {
  std::size_t at = 0;
  std::size_t written = 0;
  while (at < text.size()) {
    const bn::core::Character c = bn::core::CharacterAt(text, at);
    const std::string_view own = text.substr(at, c.bytes);
    std::string allowed(own);
    std::string other;
    if (c.good && transform == StyleTransform::kUppercase) {
      allowed = Encoded(bn::unicode::MapCase(c.codePoint, bn::unicode::Case::kUpper));
    } else if (c.good && transform == StyleTransform::kLowercase) {
      allowed = Encoded(bn::unicode::MapCase(c.codePoint, bn::unicode::Case::kLower));
    } else if (c.good && transform == StyleTransform::kCapitalize) {
      const std::string upper = Encoded(bn::unicode::MapCase(c.codePoint, bn::unicode::Case::kUpper));
      if (upper != own) {
        other = Encoded(bn::unicode::MapCase(c.codePoint, bn::unicode::Case::kTitle));
      }
    }
    const std::string_view next = out.substr(written);
    if (next.starts_with(allowed)) {
      written += allowed.size();
    } else {
      BN_FUZZ_CHECK(!other.empty() && next.starts_with(other), "a character came out other than as its case maps it");
      written += other.size();
    }
    at += c.bytes;
  }
  BN_FUZZ_CHECK(written == out.size(), "the cased text has more than its characters' mappings");
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  if (size < 2) {
    return 0;
  }
  const auto transform = static_cast<StyleTransform>(unsigned{data[0]} & 0x03U);
  const std::size_t room = TextCaser::kMostCasedBytes + ((unsigned{data[0]} >> 2U) & 0x0FU);
  const std::string_view text(reinterpret_cast<const char*>(data + 2), size - 2);  // NOLINT: to read bytes as text.
  const std::size_t passed = data[1] % (text.size() + 1);

  TextCaser whole;
  std::string all(3 * text.size(), '\0');
  const TextCaser::Cased done = whole.Case(text, transform, all);
  BN_FUZZ_CHECK(done.read == text.size(), "a call with room for all the text cased only part of it");
  all.resize(done.written);
  TextCaser inParts;
  BN_FUZZ_CHECK(CasedInParts(inParts, text, transform, room) == all, "the text cased in parts came out otherwise");
  BN_FUZZ_CHECK(whole.BeginsWord() == inParts.BeginsWord(), "the text cased in parts ended otherwise among words");
  if (transform == StyleTransform::kNone) {
    BN_FUZZ_CHECK(all == text, "text that is not cased came out changed");
  }
  CheckMapped(text, all, transform);

  // One caser passes the start of the text, and another copies it. Both must
  // case the rest in the same way.
  const std::string_view before = text.substr(0, passed);
  const std::string_view after = text.substr(passed);
  TextCaser passes;
  TextCaser copies;
  passes.Pass(before);
  BN_FUZZ_CHECK(CasedInParts(copies, before, StyleTransform::kNone, room) == before, "copied text came out changed");
  BN_FUZZ_CHECK(passes.BeginsWord() == copies.BeginsWord(), "passing text ended otherwise among words than copying it");
  BN_FUZZ_CHECK(CasedInParts(passes, after, transform, room) == CasedInParts(copies, after, transform, room),
                "the text after passed text came out otherwise than after copied text");
  return 0;
}
