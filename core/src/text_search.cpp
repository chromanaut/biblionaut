#include "core/text_search.h"

#include <algorithm>

#include "core/text.h"

namespace bn::core {

namespace {

// Returns the unsigned value of a character, by which the method orders the
// bytes. If `anyCase`, returns the value of the lowercase letter.
unsigned Byte(char ch, bool anyCase) noexcept { return static_cast<unsigned char>(anyCase ? AsciiLower(ch) : ch); }

// The suffix of a part that sorts last among all its suffixes: its start, and
// its shortest period.
struct LastSuffix {
  std::size_t start = 0;
  std::size_t period = 1;
};

// Finds that suffix, with bytes in ascending order, or in descending order if
// `reversed`. Compares fewer than two pairs of bytes for each byte of the part,
// because each comparison raises start + next + alike, which stays below twice
// the part's length.
LastSuffix FindLastSuffix(std::string_view part, bool anyCase, bool reversed, std::size_t& compared) noexcept {
  LastSuffix last;
  std::size_t next = 1;   // The start of the suffix to compare with `last`.
  std::size_t alike = 0;  // How many bytes of the two suffixes are equal so far.
  while (next + alike < part.size()) {
    ++compared;
    const unsigned theirs = Byte(part[next + alike], anyCase);
    const unsigned ours = Byte(part[last.start + alike], anyCase);
    if (theirs == ours) {
      ++alike;
      if (alike == last.period) {
        next += alike;
        alike = 0;
      }
    } else if ((theirs < ours) != reversed) {
      // No suffix that starts before the difference sorts after `last`.
      next += alike + 1;
      alike = 0;
      last.period = next - last.start;
    } else {
      last = {.start = next, .period = 1};
      ++next;
      alike = 0;
    }
  }
  return last;
}

// Returns whether `part` occurs in `text`. The part must not be empty or longer
// than the text.
bool Search(std::string_view text, std::string_view part, bool anyCase, std::size_t& compared) noexcept {
  const auto same = [anyCase, &compared](char a, char b) {
    ++compared;
    return Byte(a, anyCase) == Byte(b, anyCase);
  };

  // The search cuts the part in two at the start of the shorter of its two last
  // suffixes, in ascending and in descending order. It compares the right piece
  // from left to right, and then the left piece from right to left. At this
  // cut, the shortest repetition across the cut is as long as the part's own
  // period. A mismatch in the right piece therefore rules out every position up
  // to the mismatch.
  const LastSuffix up = FindLastSuffix(part, anyCase, false, compared);
  const LastSuffix down = FindLastSuffix(part, anyCase, true, compared);
  const LastSuffix& last = up.start > down.start ? up : down;
  const std::size_t cut = last.start;

  // Find out whether the suffix's period is also the period of the whole part.
  // If it is, the search moves by the period, and the part's first `kept` bytes
  // then match without a new comparison. If it is not, the part's period is
  // longer than either piece.
  std::size_t left = 0;
  while (left < cut && same(part[left], part[left + last.period])) {
    ++left;
  }
  const bool repeats = left == cut;
  const std::size_t move = repeats ? last.period : std::max(cut, part.size() - cut) + 1;
  const std::size_t kept = repeats ? part.size() - last.period : 0;

  std::size_t known = 0;  // How many of the part's first bytes are known to match at `at`.
  for (std::size_t at = 0; at <= text.size() - part.size();) {
    std::size_t right = std::max(cut, known);
    while (right < part.size() && same(part[right], text[at + right])) {
      ++right;
    }
    if (right < part.size()) {
      at += right - cut + 1;
      known = 0;
      continue;
    }
    left = cut;
    while (left > known && same(part[left - 1], text[at + left - 1])) {
      --left;
    }
    if (left <= known) {
      return true;
    }
    at += move;
    known = kept;
  }
  return false;
}

}  // namespace

bool ContainsText(std::string_view text, std::string_view part, bool anyCase, std::uint64_t& compared) noexcept {
  if (part.empty() || text.size() < part.size()) {
    return part.empty();
  }
  // Count in a std::size_t, which is faster on a 32-bit processor.
  std::size_t count = 0;
  const bool found = Search(text, part, anyCase, count);
  compared += count;
  return found;
}

}  // namespace bn::core
