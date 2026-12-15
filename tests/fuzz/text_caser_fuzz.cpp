// The fuzz target for the caser of a book's text (epub/text_caser.h), which
// puts the text in the case that CSS `text-transform` asks for as the
// importer reads it.
//
// The input:
//
//   byte 0   bits 0 and 1: the transform: none, uppercase, lowercase or
//                          capitalize
//            bits 2 to 5:  how many bytes more than kMostCasedBytes each call
//                          has to write in
//   byte 1               how many bytes of the text the caser passes before
//                        it cases the rest, modulo one more than the text's
//                        length
//
//   then the text.
//
// What must hold, whatever the bytes are:
//
//   - each call reads at least one character, writes no more than its room,
//     and writes at most three times the bytes it reads;
//   - the text cased a few bytes at a time is the text cased in one call;
//   - with none, the text comes out as it went in. In uppercase and in
//     lowercase, each character comes out as Unicode's mapping of it
//     (unicode::MapCase()), and each byte that is not UTF-8 as it is. With
//     capitalize, each character comes out as itself or, if it changes in
//     uppercase, as its titlecase mapping;
//   - a caser that passes text follows its words as a caser that copies the
//     same text does: what each makes of the text after it is the same.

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

// Cases `text` with calls that each have `room` bytes to write in, and checks
// each call's bounds.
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

// Checks the cased text against Unicode's mapping of each character.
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
  const std::string_view text(reinterpret_cast<const char*>(data + 2), size - 2);  // NOLINT: bytes as text.
  const std::size_t passed = data[1] % (text.size() + 1);

  // In one call, and in parts.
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

  // Passing the first part of the text, and copying it.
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
