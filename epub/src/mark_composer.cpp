#include "epub/mark_composer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/utf8.h"
#include "unicode/composition.h"

namespace bn::epub {
namespace {

// Where there is no character.
constexpr std::size_t kNone = static_cast<std::size_t>(-1);

// The first byte of the first two-byte character that may compose: U+0300 is
// 0xCC 0x80, so a byte below this begins a character below U+0300, is inside a
// character, or is not part of one.
constexpr std::uint8_t kFirstMayCompose = 0xCC;

// Part of some text, which must lie inside it: as substr() returns it, but
// without anything that can throw.
std::string_view Mid(std::string_view text, std::size_t at, std::size_t count) noexcept {
  return {text.data() + at, count};
}

std::size_t Encode(std::uint32_t c, std::span<char> out) noexcept {
  const auto byte = [](std::uint32_t value) { return static_cast<char>(static_cast<std::uint8_t>(value)); };
  if (c < 0x80) {
    out[0] = byte(c);
    return 1;
  }
  if (c < 0x800) {
    out[0] = byte(0xC0U | (c >> 6U));
    out[1] = byte(0x80U | (c & 0x3FU));
    return 2;
  }
  if (c < 0x10000) {
    out[0] = byte(0xE0U | (c >> 12U));
    out[1] = byte(0x80U | ((c >> 6U) & 0x3FU));
    out[2] = byte(0x80U | (c & 0x3FU));
    return 3;
  }
  out[0] = byte(0xF0U | (c >> 18U));
  out[1] = byte(0x80U | ((c >> 12U) & 0x3FU));
  out[2] = byte(0x80U | ((c >> 6U) & 0x3FU));
  out[3] = byte(0x80U | (c & 0x3FU));
  return 4;
}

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
  // Sorts the marks by their classes, and keeps the marks of one class in the
  // order they arrived.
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
  // Composes each mark in turn with the starter as composed so far, except a
  // mark that a kept mark of the same class before it blocks. Since the marks
  // are in order, a kept mark has a class below the mark's or equal to it.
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
    length += Encode(held_[i], std::span<char>(out_).subspan(length));
  }
  count_ = 0;
  composed_ = false;
  return {out_.data(), length};
}

std::string_view MarkComposer::Onward() noexcept {
  while (at_ < text_.size()) {
    if (count_ > 0) {
      // What is held takes the marks after it, and is returned when something
      // else arrives. A starter that arrives is first composed with it, if it
      // can be.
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
        // One mark too many: the composer returns what is held, and this mark
        // begins a run of marks with no starter.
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
    // Nothing is held: the text passes through as it is up to the first
    // character that may compose. The composer holds that character, together
    // with the starter before it, if it has one.
    const std::size_t from = at_;
    const std::string_view text = text_;  // A local copy, so that the loop does not read the member for each byte.
    const std::size_t size = text.size();
    std::size_t previous = kNone;  // Where the starter before `i` begins.
    std::size_t i = from;
    while (i < size) {
      // A run of ASCII, none of which composes with what is before it: one
      // comparison a byte.
      if (static_cast<std::uint8_t>(text[i]) < 0x80) {
        do {
          ++i;
        } while (i < size && static_cast<std::uint8_t>(text[i]) < 0x80);
        previous = i - 1;
        continue;
      }
      // Here the composer reads a character of two or three bytes only as far
      // as the run of 32 characters it is in, which for most characters shows
      // that it composes with nothing before it. This fast path takes a
      // character whose first byte cannot begin an overlong encoding or a
      // surrogate, and whose next bytes are continuation bytes. Any other
      // character, and any byte that is not part of a character, takes the slow
      // path below.
      const std::uint32_t lead = static_cast<std::uint8_t>(text[i]);
      if (lead >= 0xC2 && lead <= 0xDF && size - i >= 2) {
        const std::uint32_t next = static_cast<std::uint8_t>(text[i + 1]);
        if ((next & 0xC0U) == 0x80U &&
            (lead < kFirstMayCompose || !unicode::RunMayCompose(((lead & 0x1FU) << 1U) | ((next >> 5U) & 1U)))) {
          previous = i;
          i += 2;
          continue;
        }
      } else if (lead >= 0xE1 && lead <= 0xEF && lead != 0xED && size - i >= 3) {
        const std::uint32_t second = static_cast<std::uint8_t>(text[i + 1]);
        const std::uint32_t third = static_cast<std::uint8_t>(text[i + 2]);
        if ((second & 0xC0U) == 0x80U && (third & 0xC0U) == 0x80U &&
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
      // This may compose.
      if (previous != kNone) {
        const core::Character starter = core::CharacterAt(text, previous);
        Hold(starter.codePoint, true);
        at_ = i;
        if (previous > from) {
          return Mid(text, from, previous - from);
        }
      } else {
        Hold(c.codePoint, unicode::CombiningClass(c.codePoint) == 0);
        at_ = i + c.bytes;
        if (i > from) {
          return Mid(text, from, i - from);
        }
      }
      break;
    }
    if (i < size) {
      continue;
    }
    // The text reached its end. The composer holds the last character if it is
    // a starter that might compose with a mark that begins the next piece. A
    // last character that composes with nothing, as most do, is returned with
    // the rest: the marks that follow it in the next piece are still put in
    // canonical order among themselves.
    at_ = text_.size();
    if (previous != kNone) {
      const core::Character last = core::CharacterAt(text_, previous);
      if (unicode::MayBeginComposition(last.codePoint)) {
        Hold(last.codePoint, true);
        if (previous > from) {
          return Mid(text_, from, previous - from);
        }
        continue;
      }
    }
    if (text_.size() > from) {
      return Mid(text_, from, text_.size() - from);
    }
  }
  return {};
}

}  // namespace bn::epub
