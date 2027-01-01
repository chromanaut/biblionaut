#include "layout/hyphenator.h"

#include <algorithm>
#include <string_view>

#include "core/endian.h"
#include "core/text.h"
#include "core/utf8.h"

namespace bn::layout {

namespace {

// The sizes of the table's parts, in bytes.
constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kListedBytes = 4;
constexpr std::size_t kEdgeBytes = 5;

constexpr std::uint8_t kVersion = 2;
constexpr std::uint32_t kNoNext = 0xFFFF;    // The next state of an edge after which no pattern continues.
constexpr std::uint32_t kLastEdge = 0x8000;  // The bit in an edge's value that marks the last edge of a state.
constexpr std::uint32_t kValueMask = 0x7FFF;

// The symbols that are not letters of the language. A table numbers its letters
// from 1 to 254.
constexpr std::uint8_t kWordEnd = 0;      // An end of a word.
constexpr std::uint8_t kNoLetter = 0xFF;  // A character that divides a word.

// Reads a little-endian number of three bytes. The caller must ensure that
// `bytes` contains them.
std::uint32_t Read24(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
  return core::LoadLe16(bytes, at) | (std::uint32_t{bytes[at + 2]} << 16U);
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
  table_ = {};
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
  const std::size_t listed = core::LoadLe16(table, 8);
  const std::size_t edges = core::LoadLe16(table, 10);
  const std::size_t values = core::LoadLe16(table, 12);
  const std::uint8_t widest = table[14];
  if (left == 0 || right == 0 || deepest == 0 || deepest > kMaxDeepest || widest == 0 || listed > kMaxListed ||
      languageBytes > kMaxLanguageBytes) {
    return status_;
  }
  // The table must contain its parts and nothing more.
  const std::size_t listedAt = kHeaderBytes + languageBytes;
  const std::size_t listedBytes = listed * kListedBytes;
  const std::size_t edgeBytes = edges * kEdgeBytes;
  if (table.size() != listedAt + listedBytes + edgeBytes + values) {
    return status_;
  }
  const std::span<const std::uint8_t> list = table.subspan(listedAt, listedBytes);
  // LetterOf() needs the letter list in ascending order for its binary search.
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

  table_ = table;
  listed_ = list;
  edges_ = table.subspan(listedAt + listedBytes, edgeBytes);
  values_ = table.subspan(listedAt + listedBytes + edgeBytes, values);
  leftMin_ = left;
  rightMin_ = right;
  deepest_ = deepest;
  widest_ = widest;
  // LetterOf() reads listed_, so this loop must follow the assignment above.
  for (std::uint32_t codePoint = 0; codePoint < plain_.size(); ++codePoint) {
    plain_[codePoint] = LetterOf(codePoint);
  }
  // The cache must give the edge that FindIn() would find by a search, even in
  // a table that has two edges for one letter or no edge marked last.
  first_.fill(0);
  for (std::size_t n = 0; n < widest_ && n < edges; ++n) {
    const std::size_t at = n * kEdgeBytes;
    if (first_[edges_[at]] == 0) {
      first_[edges_[at]] = static_cast<std::uint8_t>(n + 1);
    }
    if ((core::LoadLe16(edges_, at + 3) & kLastEdge) != 0) {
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
  return core::TextOf(table_.subspan(kHeaderBytes, table_[15]));
}

std::uint32_t Hyphenator::MostWorkFor(std::size_t letters) const noexcept {
  if (status_ != HyphenStatus::kOk) {
    return 0;
  }
  // FindIn() starts from each letter of a stretch, and from both of its ends.
  // Stretches are at least one character apart, so a word of n characters has
  // at most 2n + 1 starts.
  const auto starts = static_cast<std::uint32_t>((2 * std::min(letters, kMaxLetters)) + 1);
  // A start has at most as many steps as the longest pattern has letters. Each
  // step examines the edges of one state, and applies the numbers of at most
  // one pattern, which has at most one more number than letters.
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
  // Each letter has at least one byte, so this word has too few letters for a
  // break.
  if (word.size() < std::size_t{leftMin_} + rightMin_) {
    return 0;
  }
  std::size_t letters = 0;
  for (std::size_t at = 0; at < word.size();) {
    if (letters == kMaxLetters) {
      return 0;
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

  // Each stretch of letters is a separate word.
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
  // The symbols are the letters with kWordEnd at each end. There is a level for
  // the position before each symbol, and one for the position after the last.
  const std::size_t symbols = length + 2;
  const auto symbolAt = [&](std::size_t n) noexcept {
    return n == 0 || n == length + 1 ? kWordEnd : symbols_[first + n - 1];
  };
  std::array<std::uint8_t, kMaxLetters + 3> levels{};

  const std::size_t edgeCount = edges_.size() / kEdgeBytes;
  for (std::size_t from = 0; from < symbols; ++from) {
    // Follows the trie to apply every pattern that matches at `from`.
    std::size_t state = 0;
    const std::size_t reach = std::min<std::size_t>(symbols - from, deepest_);
    for (std::size_t step = 0; step < reach; ++step) {
      const std::uint8_t wanted = symbolAt(from + step);
      // The offset in edges_ of the edge for `wanted`.
      bool found = false;
      std::size_t taken = 0;
      if (state == 0) {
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
      const std::uint32_t next = core::LoadLe16(edges_, taken + 1);
      const std::uint32_t value = core::LoadLe16(edges_, taken + 3) & kValueMask;
      if (value != 0) {
        Apply(static_cast<std::uint16_t>(value), from, step + 1, levels);
      }
      if (next == kNoNext) {
        break;
      }
      state = next;
    }
  }

  // A line may end where the level is odd.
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
  // A damaged table may point outside its values, or give a pattern more
  // numbers than any pattern has positions.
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
