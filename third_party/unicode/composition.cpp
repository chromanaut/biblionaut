#include "unicode/composition.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bn::unicode {
namespace {

// The data that composition.cmake extracted from Unicode's data, as it
// wrote it: the characters with a class, in order, and the pairs that
// compose, sorted by their second character and then by their first. The
// program holds only the tables that the code below packs from them.
struct RawClass {
  std::uint32_t character;
  std::uint32_t combiningClass;
};
struct RawPair {
  std::uint32_t composite;
  std::uint32_t first;
  std::uint32_t second;
};
constexpr auto kRawClasses = std::to_array<RawClass>({
#include "composition_classes.inc"
});
constexpr auto kRawPairs = std::to_array<RawPair>({
#include "composition_pairs.inc"
});

// Every character the tables hold is below this, which lets the code pack
// each entry into 32 bits. A version of Unicode with a character at or
// above it would stop the build (Fits(), below) rather than produce wrong
// tables.
constexpr std::uint32_t kPackedCharacters = 0x20000;

// Hangul's syllables, which compose by rule (the Unicode Standard, 3.12).
constexpr std::uint32_t kSyllableBase = 0xAC00;
constexpr std::uint32_t kLeadBase = 0x1100;
constexpr std::uint32_t kVowelBase = 0x1161;
constexpr std::uint32_t kTrailBase = 0x11A7;
constexpr std::uint32_t kLeadCount = 19;
constexpr std::uint32_t kVowelCount = 21;
constexpr std::uint32_t kTrailCount = 28;
constexpr std::uint32_t kSyllableCount = kLeadCount * kVowelCount * kTrailCount;

constexpr bool IsVowel(std::uint32_t c) { return c >= kVowelBase && c < kVowelBase + kVowelCount; }
constexpr bool IsTrail(std::uint32_t c) { return c > kTrailBase && c < kTrailBase + kTrailCount; }

// The classes, as runs of characters one after another with the same class,
// each packed as its first character (17 bits), its length less one (6
// bits) and its class (8 bits).
constexpr std::uint32_t kRunShift = 14;
constexpr std::uint32_t kLengthShift = 8;
constexpr std::uint32_t kMostRun = 64;

struct Runs {
  std::array<std::uint32_t, kRawClasses.size()> packed{};
  std::size_t count = 0;
};

constexpr Runs MakeRuns() {
  Runs runs;
  std::uint32_t start = 0;
  std::uint32_t length = 0;
  std::uint32_t combiningClass = 0;
  const auto end = [&] {
    if (length > 0) {
      runs.packed[runs.count++] = (start << kRunShift) | ((length - 1) << kLengthShift) | combiningClass;
    }
  };
  for (const RawClass& c : kRawClasses) {
    if (length > 0 && c.character == start + length && c.combiningClass == combiningClass && length < kMostRun) {
      ++length;
      continue;
    }
    end();
    start = c.character;
    length = 1;
    combiningClass = c.combiningClass;
  }
  end();
  return runs;
}

constexpr auto kClassRuns = [] {
  constexpr Runs kAll = MakeRuns();
  std::array<std::uint32_t, kAll.count> runs{};
  std::copy_n(kAll.packed.begin(), kAll.count, runs.begin());
  return runs;
}();

// The pairs, grouped by their second character. kSeconds holds, for each
// second character in order, the index at which its group begins among the
// pairs, packed as the second character (17 bits) and the index (10 bits),
// and one more entry for where the last group ends. kPairs holds the pairs
// of each group in order of their first character, each packed as the
// first character (17 bits) and the distance from it to its composite (15
// bits, stored with 16,384 added).
constexpr std::uint32_t kGroupShift = 10;
constexpr std::uint32_t kPairShift = 15;
constexpr std::int32_t kDistanceBias = 16384;

constexpr bool BeginsGroup(std::size_t i) { return i == 0 || kRawPairs[i].second != kRawPairs[i - 1].second; }

constexpr std::size_t CountSeconds() {
  std::size_t seconds = 0;
  for (std::size_t i = 0; i < kRawPairs.size(); ++i) {
    seconds += BeginsGroup(i) ? 1 : 0;
  }
  return seconds;
}

constexpr auto kSeconds = [] {
  std::array<std::uint32_t, CountSeconds() + 1> seconds{};
  std::size_t at = 0;
  for (std::size_t i = 0; i < kRawPairs.size(); ++i) {
    if (BeginsGroup(i)) {
      seconds[at++] = (kRawPairs[i].second << kGroupShift) | static_cast<std::uint32_t>(i);
    }
  }
  seconds[at] = ((kPackedCharacters - 1) << kGroupShift) | static_cast<std::uint32_t>(kRawPairs.size());
  return seconds;
}();

constexpr std::int32_t DistanceOf(const RawPair& pair) {
  return static_cast<std::int32_t>(pair.composite) - static_cast<std::int32_t>(pair.first);
}

constexpr auto kPairs = [] {
  std::array<std::uint32_t, kRawPairs.size()> pairs{};
  for (std::size_t i = 0; i < kRawPairs.size(); ++i) {
    pairs[i] =
        (kRawPairs[i].first << kPairShift) | static_cast<std::uint32_t>(DistanceOf(kRawPairs[i]) + kDistanceBias);
  }
  return pairs;
}();

// Whether the extracted data is in order and fits the packing, so that the
// packing loses nothing. The static_assert below checks it as the program
// compiles.
constexpr bool Fits() {
  for (std::size_t i = 0; i < kRawClasses.size(); ++i) {
    if (kRawClasses[i].character >= kPackedCharacters || kRawClasses[i].combiningClass > 255 ||
        (i > 0 && kRawClasses[i].character <= kRawClasses[i - 1].character)) {
      return false;
    }
  }
  for (std::size_t i = 0; i < kRawPairs.size(); ++i) {
    const RawPair& pair = kRawPairs[i];
    if (pair.first >= kPackedCharacters || pair.second >= kPackedCharacters || DistanceOf(pair) < -kDistanceBias ||
        DistanceOf(pair) >= kDistanceBias || (i > 0 && !BeginsGroup(i) && pair.first <= kRawPairs[i - 1].first) ||
        (i > 0 && BeginsGroup(i) && pair.second < kRawPairs[i - 1].second)) {
      return false;
    }
  }
  return kRawPairs.size() < (1U << kGroupShift);
}
static_assert(Fits(), "Unicode's data has a character or a pair the tables cannot pack");

// The pairs with a given second character, as a range of indexes into
// kPairs: empty if there are none.
struct Group {
  std::size_t from = 0;
  std::size_t to = 0;
};

constexpr Group GroupOf(std::uint32_t second) {
  const auto at = std::upper_bound(kSeconds.begin(), kSeconds.end() - 1, second,
                                   [](std::uint32_t c, std::uint32_t packed) { return c < (packed >> kGroupShift); });
  if (at == kSeconds.begin() || ((*(at - 1)) >> kGroupShift) != second) {
    return {};
  }
  return {.from = (*(at - 1)) & ((1U << kGroupShift) - 1), .to = (*at) & ((1U << kGroupShift) - 1)};
}

constexpr std::uint8_t ClassOf(std::uint32_t c) {
  if (c < 0x300 || c >= kPackedCharacters) {
    return 0;
  }
  const auto at =
      std::upper_bound(kClassRuns.begin(), kClassRuns.end(), c,
                       [](std::uint32_t character, std::uint32_t packed) { return character < (packed >> kRunShift); });
  if (at == kClassRuns.begin()) {
    return 0;
  }
  const std::uint32_t run = *(at - 1);
  const std::uint32_t start = run >> kRunShift;
  const std::uint32_t length = ((run >> kLengthShift) & (kMostRun - 1)) + 1;
  return c < start + length ? static_cast<std::uint8_t>(run & 0xFFU) : std::uint8_t{0};
}

constexpr bool IsSecond(std::uint32_t c) { return IsVowel(c) || IsTrail(c) || GroupOf(c).to > GroupOf(c).from; }

constexpr auto kRuns = [] {
  std::array<std::uint8_t, 256> runs{};
  const auto mark = [&](std::uint32_t c) {
    if (c <= 0xFFFF) {
      runs[c >> 8U] = static_cast<std::uint8_t>(runs[c >> 8U] | (1U << ((c >> 5U) & 7U)));
    }
  };
  for (const RawClass& c : kRawClasses) {
    mark(c.character);
  }
  for (const RawPair& pair : kRawPairs) {
    mark(pair.second);
  }
  for (std::uint32_t c = kVowelBase; c < kVowelBase + kVowelCount; ++c) {
    mark(c);
  }
  for (std::uint32_t c = kTrailBase + 1; c < kTrailBase + kTrailCount; ++c) {
    mark(c);
  }
  return runs;
}();

// The characters that begin a composition: the first of each pair, and
// Hangul's leading consonants and its syllables with no trailing one.
constexpr auto kFirsts = [] {
  struct Firsts {
    std::array<std::uint8_t, 16> ascii{};
    std::array<std::uint8_t, 256> runs{};
  } firsts;
  const auto mark = [&](std::uint32_t c) {
    if (c < 0x80) {
      firsts.ascii[c >> 3U] = static_cast<std::uint8_t>(firsts.ascii[c >> 3U] | (1U << (c & 7U)));
    }
    if (c <= 0xFFFF) {
      firsts.runs[c >> 8U] = static_cast<std::uint8_t>(firsts.runs[c >> 8U] | (1U << ((c >> 5U) & 7U)));
    }
  };
  for (const RawPair& pair : kRawPairs) {
    mark(pair.first);
  }
  for (std::uint32_t c = kLeadBase; c < kLeadBase + kLeadCount; ++c) {
    mark(c);
  }
  for (std::uint32_t c = kSyllableBase; c < kSyllableBase + kSyllableCount; c += kTrailCount) {
    mark(c);
  }
  return firsts;
}();

// What the tables say of a few characters, checked as the program compiles.
static_assert(ClassOf(0x0301) == 230 && ClassOf(0x0323) == 220 && ClassOf('a') == 0 && ClassOf(0x4E00) == 0);
static_assert(GroupOf(0x0301).to > GroupOf(0x0301).from && GroupOf('a').to == GroupOf('a').from);
constexpr bool AsciiBegins(std::uint32_t c) { return ((std::uint32_t{kFirsts.ascii[c >> 3U]} >> (c & 7U)) & 1U) != 0; }
static_assert(AsciiBegins('a') && !AsciiBegins(' ') && !AsciiBegins('.') && !AsciiBegins('q'));

}  // namespace

constexpr std::array<std::uint8_t, 256> kComposingRuns = kRuns;
constexpr std::array<std::uint8_t, 16> kAsciiFirsts = kFirsts.ascii;
constexpr std::array<std::uint8_t, 256> kFirstRuns = kFirsts.runs;

std::string_view Version() noexcept { return BN_UNICODE_VERSION; }

std::uint8_t CombiningClass(std::uint32_t character) noexcept { return ClassOf(character); }

std::uint32_t Composed(std::uint32_t first, std::uint32_t second) noexcept {
  // A leading consonant and a vowel compose to a syllable with no trailing
  // consonant, and such a syllable and a trailing consonant compose to a
  // syllable with that trailing consonant.
  if (first >= kLeadBase && first < kLeadBase + kLeadCount && IsVowel(second)) {
    return kSyllableBase + ((((first - kLeadBase) * kVowelCount) + (second - kVowelBase)) * kTrailCount);
  }
  if (first >= kSyllableBase && first < kSyllableBase + kSyllableCount && (first - kSyllableBase) % kTrailCount == 0 &&
      IsTrail(second)) {
    return first + (second - kTrailBase);
  }
  const Group group = GroupOf(second);
  const auto begin = kPairs.begin() + static_cast<std::ptrdiff_t>(group.from);
  const auto end = kPairs.begin() + static_cast<std::ptrdiff_t>(group.to);
  const auto at = std::lower_bound(begin, end, first,
                                   [](std::uint32_t packed, std::uint32_t c) { return (packed >> kPairShift) < c; });
  if (at == end || (*at >> kPairShift) != first) {
    return 0;
  }
  const std::int32_t distance = static_cast<std::int32_t>(*at & ((1U << kPairShift) - 1)) - kDistanceBias;
  return static_cast<std::uint32_t>(static_cast<std::int32_t>(first) + distance);
}

bool MayComposeAbove(std::uint32_t character) noexcept { return ClassOf(character) != 0 || IsSecond(character); }

}  // namespace bn::unicode
