#include "epub/mark_composer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/text.h"
#include "core/utf8.h"
#include "unicode/composition.h"

namespace bn::epub {
namespace {

// A position that means "no character".
constexpr std::size_t kNone = static_cast<std::size_t>(-1);

// The first byte of U+0300 (0xCC 0x80), the first character that may compose
// with a character before it. A character whose first byte is lower is below
// U+0300.
constexpr std::uint8_t kFirstMayCompose = 0xCC;

}  // namespace

void MarkComposer::Reset() noexcept {
  count_ = 0;
  starter_ = false;
  composed_ = false;
  text_ = {};
  at_ = 0;
}

void MarkComposer::Hold(std::uint32_t character, bool starter) noexcept {
  held_[0] = character;
  count_ = 1;
  starter_ = starter;
  composed_ = false;
}

void MarkComposer::Compose() noexcept {
  if (composed_) {
    return;
  }
  composed_ = true;
  // Sorts the marks by class. Marks of the same class must keep their order, so
  // the sort is stable.
  const std::size_t first = starter_ ? 1 : 0;
  for (std::size_t i = first + 1; i < count_; ++i) {
    const std::uint32_t mark = held_[i];
    const std::uint8_t ofIt = unicode::CombiningClass(mark);
    std::size_t j = i;
    while (j > first && unicode::CombiningClass(held_[j - 1]) > ofIt) {
      held_[j] = held_[j - 1];
      --j;
    }
    held_[j] = mark;
  }
  if (!starter_) {
    return;
  }
  // Composes one mark after another with the starter. A mark that stays
  // separate blocks the later marks of its class (UAX #15). The marks are
  // sorted, so comparing with the last such mark is enough.
  std::size_t kept = 1;
  std::uint8_t lastKept = 0;
  for (std::size_t i = 1; i < count_; ++i) {
    const std::uint8_t ofIt = unicode::CombiningClass(held_[i]);
    const std::uint32_t composed = lastKept < ofIt ? unicode::Composed(held_[0], held_[i]) : 0;
    if (composed != 0) {
      held_[0] = composed;
    } else {
      held_[kept++] = held_[i];
      lastKept = ofIt;
    }
  }
  count_ = kept;
}

std::string_view MarkComposer::Emit() noexcept {
  Compose();
  std::size_t length = 0;
  for (std::size_t i = 0; i < count_; ++i) {
    length += core::EncodeCharacter(held_[i], std::span<char>(out_).subspan(length).first<core::kMostCharacterBytes>());
  }
  count_ = 0;
  composed_ = false;
  return {out_.data(), length};
}

std::string_view MarkComposer::Onward() noexcept {
  while (at_ < text_.size()) {
    if (count_ > 0) {
      // Adds the marks that follow to the held characters. At any other
      // character, returns the held characters, unless that character composes
      // with the held starter, as a Hangul vowel can.
      const core::Character next = core::CharacterAt(text_, at_);
      if (!next.good) {
        return Emit();
      }
      const std::uint8_t ofIt = unicode::CombiningClass(next.codePoint);
      if (ofIt != 0) {
        if (count_ - (starter_ ? 1 : 0) < kMostMarks) {
          held_[count_++] = next.codePoint;
          composed_ = false;
          at_ += next.bytes;
          continue;
        }
        // The held run is at its limit, so this mark begins a run with no
        // starter.
        const std::string_view out = Emit();
        Hold(next.codePoint, false);
        at_ += next.bytes;
        return out;
      }
      Compose();
      if (starter_ && count_ == 1) {
        const std::uint32_t composed = unicode::Composed(held_[0], next.codePoint);
        if (composed != 0) {
          held_[0] = composed;
          composed_ = false;
          at_ += next.bytes;
          continue;
        }
      }
      return Emit();
    }
    // The composer holds nothing. Returns the text unchanged up to the first
    // character that may compose, and holds the starter before that character,
    // or the character itself if no starter precedes it.
    const std::size_t from = at_;
    const std::string_view text = text_;  // A local copy, so that the loop does not read the member for each byte.
    const std::size_t size = text.size();
    std::size_t previous = kNone;  // The position of the starter before `i`.
    std::size_t i = from;
    while (i < size) {
      // No ASCII character composes with a character before it.
      if (static_cast<std::uint8_t>(text[i]) < 0x80) {
        do {
          ++i;
        } while (i < size && static_cast<std::uint8_t>(text[i]) < 0x80);
        previous = i - 1;
        continue;
      }
      // A fast path for characters of two and three bytes. It decodes only
      // enough bits to find the character's run of 32, and for most runs the
      // table shows that no character composes with one before it. It excludes
      // the first bytes that can begin an overlong encoding or a surrogate. All
      // other bytes go through CharacterAt() below.
      const std::uint32_t lead = static_cast<std::uint8_t>(text[i]);
      if (lead >= 0xC2 && lead <= 0xDF && size - i >= 2) {
        const std::uint32_t next = static_cast<std::uint8_t>(text[i + 1]);
        if (core::ContinuesCharacter(text[i + 1]) &&
            (lead < kFirstMayCompose || !unicode::RunMayCompose(((lead & 0x1FU) << 1U) | ((next >> 5U) & 1U)))) {
          previous = i;
          i += 2;
          continue;
        }
      } else if (lead >= 0xE1 && lead <= 0xEF && lead != 0xED && size - i >= 3) {
        const std::uint32_t second = static_cast<std::uint8_t>(text[i + 1]);
        const std::uint32_t third = static_cast<std::uint8_t>(text[i + 2]);
        if (core::ContinuesCharacter(text[i + 1]) && core::ContinuesCharacter(text[i + 2]) &&
            !unicode::RunMayCompose(((lead & 0x0FU) << 7U) | ((second & 0x3FU) << 1U) | ((third >> 5U) & 1U))) {
          previous = i;
          i += 3;
          continue;
        }
      }
      const core::Character c = core::CharacterAt(text, i);
      if (!c.good) {
        previous = kNone;
        ++i;
        continue;
      }
      if (lead < kFirstMayCompose || !unicode::MayCompose(c.codePoint)) {
        previous = i;
        i += c.bytes;
        continue;
      }
      if (previous != kNone) {
        const core::Character starter = core::CharacterAt(text, previous);
        Hold(starter.codePoint, true);
        at_ = i;
        if (previous > from) {
          return core::Part(text, from, previous);
        }
      } else {
        Hold(c.codePoint, unicode::CombiningClass(c.codePoint) == 0);
        at_ = i + c.bytes;
        if (i > from) {
          return core::Part(text, from, i);
        }
      }
      break;
    }
    if (i < size) {
      continue;
    }
    // The piece is used up. Holds the last character if it could compose with
    // the first character of the next piece. Any other last character can be
    // returned now, because sorting the marks at the start of the next piece
    // does not require it.
    at_ = text_.size();
    if (previous != kNone) {
      const core::Character last = core::CharacterAt(text_, previous);
      if (unicode::MayBeginComposition(last.codePoint)) {
        Hold(last.codePoint, true);
        if (previous > from) {
          return core::Part(text_, from, previous);
        }
        continue;
      }
    }
    if (text_.size() > from) {
      return core::Part(text_, from, text_.size());
    }
  }
  return {};
}

}  // namespace bn::epub
