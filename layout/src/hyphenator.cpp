#include "layout/hyphenator.h"

#include <algorithm>
#include <string_view>

#include "core/utf8.h"

namespace bn::layout {

namespace {

// The sizes of the table's parts, in bytes.
constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kListedBytes = 4;
constexpr std::size_t kEdgeBytes = 5;

constexpr std::uint8_t kVersion = 2;
constexpr std::uint32_t kNoNext = 0xFFFF;    // In an edge's `next`: no pattern continues.
constexpr std::uint32_t kLastEdge = 0x8000;  // In an edge's `value`: the last edge of its state.
constexpr std::uint32_t kValueMask = 0x7FFF;

// Which letter a character is, besides the letters a table names:
constexpr std::uint8_t kWordEnd = 0;      // the mark at each end of a word;
constexpr std::uint8_t kNoLetter = 0xFF;  // not a letter in this language.

// Numbers in the table, low byte first. The caller has checked that the
// bytes are there.
std::uint32_t Read16(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
  return std::uint32_t{bytes[at]} | (std::uint32_t{bytes[at + 1]} << 8U);
}
std::uint32_t Read24(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
  return Read16(bytes, at) | (std::uint32_t{bytes[at + 2]} << 16U);
}

}  // namespace

const char* HyphenStatusName(HyphenStatus status) noexcept {
  switch (status) {
    case HyphenStatus::kOk:
      return "ok";
    case HyphenStatus::kNotOpen:
      return "not open";
    case HyphenStatus::kBadTable:
      return "bad table";
    case HyphenStatus::kOtherVersion:
      return "unsupported version";
  }
  return "unknown";
}

HyphenStatus Hyphenator::Open(std::span<const std::uint8_t> table) noexcept {
  status_ = HyphenStatus::kBadTable;
  language_ = {};
  listed_ = {};
  edges_ = {};
  values_ = {};
  work_ = 0;
  if (table.size() < kHeaderBytes) {
    return status_;
  }
  if (table[0] != 'B' || table[1] != 'N' || table[2] != 'H' || table[3] != 'Y') {
    return status_;
  }
  if (table[4] != kVersion) {
    status_ = HyphenStatus::kOtherVersion;
    return status_;
  }
  const std::size_t languageBytes = table[15];
  const std::uint8_t left = table[5];
  const std::uint8_t right = table[6];
  const std::uint8_t deepest = table[7];
  const std::size_t listed = Read16(table, 8);
  const std::size_t edges = Read16(table, 10);
  const std::size_t values = Read16(table, 12);
  const std::uint8_t widest = table[14];
  if (left == 0 || right == 0 || deepest == 0 || deepest > kMaxDeepest || widest == 0 || listed > kMaxListed ||
      languageBytes > kMaxLanguageBytes) {
    return status_;
  }
  // The table must consist of its parts and nothing more.
  const std::size_t listedAt = kHeaderBytes + languageBytes;
  const std::size_t listedBytes = listed * kListedBytes;
  const std::size_t edgeBytes = edges * kEdgeBytes;
  if (table.size() != listedAt + listedBytes + edgeBytes + values) {
    return status_;
  }
  const std::span<const std::uint8_t> list = table.subspan(listedAt, listedBytes);
  // The letter list must be in order, or a binary search could not find a
  // character in it. It must also name only letters.
  std::uint32_t before = 0;
  for (std::size_t i = 0; i < listed; ++i) {
    const std::uint32_t codePoint = Read24(list, i * kListedBytes);
    const std::uint8_t letter = list[(i * kListedBytes) + 3];
    if (codePoint > core::kLargestCodePoint || (i != 0 && codePoint <= before) || letter == kWordEnd ||
        letter == kNoLetter) {
      return status_;
    }
    before = codePoint;
  }

  language_ = table.subspan(kHeaderBytes, languageBytes);
  listed_ = list;
  edges_ = table.subspan(listedAt + listedBytes, edgeBytes);
  values_ = table.subspan(listedAt + listedBytes + edgeBytes, values);
  leftMin_ = left;
  rightMin_ = right;
  deepest_ = deepest;
  widest_ = widest;
  // Which letter each character below 128 is, found here by the same binary
  // search that finds any other character, so that the answer is the same.
  for (std::uint32_t codePoint = 0; codePoint < plain_.size(); ++codePoint) {
    plain_[codePoint] = LetterOf(codePoint);
  }
  // And which edge of the first state is taken on each letter: the first
  // edge on that letter, among as many edges as FindIn() would search.
  first_.fill(0);
  for (std::size_t n = 0; n < widest_ && n < edges; ++n) {
    const std::size_t at = n * kEdgeBytes;
    if (first_[edges_[at]] == 0) {
      first_[edges_[at]] = static_cast<std::uint8_t>(n + 1);
    }
    if ((Read16(edges_, at + 3) & kLastEdge) != 0) {
      break;
    }
  }
  status_ = HyphenStatus::kOk;
  return status_;
}

std::string_view Hyphenator::Language() const noexcept {
  if (status_ != HyphenStatus::kOk) {
    return {};
  }
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bytes, as the characters they are.
  return {reinterpret_cast<const char*>(language_.data()), language_.size()};
}

std::uint32_t Hyphenator::MostWorkFor(std::size_t letters) const noexcept {
  if (status_ != HyphenStatus::kOk) {
    return 0;
  }
  // FindIn() starts from each letter of a stretch and from the mark at each
  // end of it. A word of this many characters has few enough stretches that
  // the starts number at most twice the characters plus one.
  const auto starts = static_cast<std::uint32_t>((2 * std::min(letters, kMaxLetters)) + 1);
  // From each start, it takes as many steps as the longest pattern has
  // letters, and at each step it examines the edges of one state and the
  // numbers of one pattern.
  return starts * deepest_ * (std::uint32_t{widest_} + deepest_ + 1U);
}

std::uint8_t Hyphenator::LetterOf(std::uint32_t codePoint) const noexcept {
  std::size_t low = 0;
  std::size_t high = listed_.size() / kListedBytes;
  while (low < high) {
    const std::size_t middle = low + ((high - low) / 2);
    const std::uint32_t listed = Read24(listed_, middle * kListedBytes);
    if (listed == codePoint) {
      return listed_[(middle * kListedBytes) + 3];
    }
    if (listed < codePoint) {
      low = middle + 1;
    } else {
      high = middle;
    }
  }
  return kNoLetter;
}

std::size_t Hyphenator::Find(std::string_view word, std::span<std::uint8_t> places) noexcept {
  work_ = 0;
  if (status_ != HyphenStatus::kOk) {
    return 0;
  }
  // A word with fewer bytes than the letters that a break needs around it
  // has no places, whatever its characters are. That is half the words of a
  // page, and Find() returns here for them before it reads any of them.
  if (word.size() < std::size_t{leftMin_} + rightMin_) {
    return 0;
  }
  // The word's characters, each as the letter it is.
  std::size_t letters = 0;
  for (std::size_t at = 0; at < word.size();) {
    if (letters == kMaxLetters) {
      return 0;  // Too long a word to look at.
    }
    const core::Character one = core::CharacterAt(word, at);
    std::uint8_t letter = kNoLetter;
    if (one.good) {
      letter = one.codePoint < plain_.size() ? plain_[one.codePoint] : LetterOf(one.codePoint);
    }
    symbols_[letters] = letter;
    offsets_[letters] = static_cast<std::uint8_t>(at);
    ++letters;
    at += one.bytes;
  }

  // Each stretch of letters is a word of its own.
  std::size_t count = 0;
  for (std::size_t first = 0; first < letters;) {
    if (symbols_[first] == kNoLetter) {
      ++first;
      continue;
    }
    std::size_t end = first;
    while (end < letters && symbols_[end] != kNoLetter) {
      ++end;
    }
    count = FindIn(first, end, places, count);
    first = end;
  }
  return count;
}

std::size_t Hyphenator::FindIn(std::size_t first, std::size_t end, std::span<std::uint8_t> places,
                               std::size_t count) noexcept {
  const std::size_t length = end - first;
  if (length < std::size_t{leftMin_} + rightMin_) {
    return count;
  }
  // The stretch with a mark at each end is `length + 2` symbols. A level
  // belongs to the position before each of them, and one more to the
  // position after the last.
  const std::size_t symbols = length + 2;
  const auto symbolAt = [&](std::size_t n) noexcept {
    return n == 0 || n == length + 1 ? kWordEnd : symbols_[first + n - 1];
  };
  std::array<std::uint8_t, kMaxLetters + 3> levels{};

  const std::size_t edgeCount = edges_.size() / kEdgeBytes;
  for (std::size_t from = 0; from < symbols; ++from) {
    // Every pattern that begins here: follow the trie down for as long as
    // the word has letters to follow.
    std::size_t state = 0;
    const std::size_t reach = std::min<std::size_t>(symbols - from, deepest_);
    for (std::size_t step = 0; step < reach; ++step) {
      const std::uint8_t wanted = symbolAt(from + step);
      // The edge taken on that letter: its bytes begin at `taken`.
      bool found = false;
      std::size_t taken = 0;
      if (state == 0) {
        // The first state, where every start begins and where there is an
        // edge for nearly every letter: cached when the table was opened.
        ++work_;
        if (first_[wanted] != 0) {
          found = true;
          taken = (std::size_t{first_[wanted]} - 1) * kEdgeBytes;
        }
      } else {
        for (std::size_t n = 0; n < widest_ && state + n < edgeCount; ++n) {
          ++work_;
          const std::size_t at = (state + n) * kEdgeBytes;
          if (edges_[at] == wanted) {
            found = true;
            taken = at;
            break;
          }
          if ((edges_[at + 4] & (kLastEdge >> 8U)) != 0) {
            break;
          }
        }
      }
      if (!found) {
        break;
      }
      const std::uint32_t next = Read16(edges_, taken + 1);
      const std::uint32_t value = Read16(edges_, taken + 3) & kValueMask;
      if (value != 0) {
        Apply(static_cast<std::uint16_t>(value), from, step + 1, levels);
      }
      if (next == kNoNext) {
        break;
      }
      state = next;
    }
  }

  // A break may come where the level is odd, with enough letters on each
  // side of it.
  for (std::size_t before = leftMin_; before + rightMin_ <= length; ++before) {
    if ((levels[before + 1] & 1U) != 0 && count < places.size()) {
      places[count] = offsets_[first + before];
      ++count;
    }
  }
  return count;
}

void Hyphenator::Apply(std::uint16_t value, std::size_t from, std::size_t length,
                       std::span<std::uint8_t> levels) noexcept {
  // The hyphenator does not follow a table that points outside its values,
  // or that assigns a pattern more numbers than the pattern has places.
  const std::size_t at = value - 1U;
  if (at >= values_.size()) {
    return;
  }
  const std::size_t count = values_[at];
  if (count > std::size_t{deepest_} + 1 || values_.size() - at - 1 < count * 2) {
    return;
  }
  work_ += static_cast<std::uint32_t>(count);
  for (std::size_t i = 0; i < count; ++i) {
    const std::size_t back = values_[at + 1 + (2 * i)];
    const std::uint8_t number = values_[at + 2 + (2 * i)];
    if (back <= length) {
      std::uint8_t& level = levels[from + length - back];
      level = std::max(level, number);
    }
  }
}

}  // namespace bn::layout
