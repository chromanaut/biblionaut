// The fuzz target for the hyphenator (layout/hyphenator.h), which reads two
// kinds of input that it does not trust: a language's table of patterns, and
// a book's words.
//
// The input:
//
//   byte 0   bit 0:        whether the input supplies the language as a table
//                          (0) or as patterns (1)
//            bits 1 to 3:  how many hyphenation points the target leaves
//                          room for when it queries a word a second time
//
//   then, for a table: the table itself. The target treats the first 16
//   bytes as its header, and after them as many bytes as that header states
//   the language's tag and the table's three pieces occupy, or all the
//   remaining bytes if there are fewer.
//
//   for patterns: one byte, whose bits 0 to 2 are one less than the fewest
//   letters before a break and bits 3 to 5 one less than the fewest after;
//   then the patterns as TeX writes them (hy3ph .un1 4m1p), separated by
//   spaces, up to a line end. The target reads a byte that is not a
//   lowercase letter, a digit, a period or a space as a lowercase letter.
//   It builds a table from the patterns in the plainest way, which stores
//   identical branches once for each place they occur.
//
//   then the words, each up to a line end. With patterns, the target reads a
//   byte of a word that is not a letter from a to z, uppercase or lowercase,
//   as a lowercase letter.
//
// What must hold for any input:
//
//   - the hyphenator either opens a table or rejects it;
//   - a rejected table yields no hyphenation point for any word and has no
//     language;
//   - a table that opens is a header, its language's tag and its three
//     pieces and nothing more, of the version that this code reads, and its
//     language is the tag where it lies in the table;
//   - the hyphenator reports a table of another version as such;
//   - the hyphenator reads nothing outside the table or the word, and writes
//     nothing outside the room for hyphenation points: the target puts each
//     in memory of exactly its size, where the sanitizer sees it;
//   - no word needs more work than MostWorkFor() allows for a word of that
//     many characters;
//   - a word's hyphenation points are in order, each at the start of one of
//     its characters. By the target's own reading of the word and of the
//     table's letter list, at least LeftMin() letters come directly before
//     each point and at least RightMin() directly after it, so that no point
//     is next to anything that is not a letter;
//   - a word of more than kMaxLetters characters has no hyphenation points;
//   - with room for fewer points, the hyphenator returns the first ones;
//   - the same table at another address in memory, opened by a hyphenator
//     that had another table open before, yields the same points;
//   - with a table, the points are the ones that the target finds by reading
//     the table one edge at a time, each stretch of the word's letters by
//     itself;
//   - with patterns, the points are the ones that the target finds by laying
//     every pattern over every position in the word (both in
//     tests/support/hyphen_patterns.h).

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "fuzz_support.h"
#include "hyphen_patterns.h"
#include "layout/hyphenator.h"

namespace {

using bn::layout::Hyphenator;
using bn::layout::HyphenStatus;

// A table's pieces, in bytes, as layout/hyphenator.h lays them out.
constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kListedBytes = 4;
constexpr std::size_t kEdgeBytes = 5;

constexpr std::uint8_t kLineEnd = '\n';
// The most words of one input that the target queries, and the most work
// (Hyphenator::LastWork()) that they may cost before it queries no more. A
// table can make one word cost a million, and the target must finish an input
// in a small fraction of a second.
constexpr std::size_t kMostWords = 16;
constexpr std::uint32_t kMostWork = 200000;
// How many hyphenation points the target leaves room for when it queries a
// word a second time.
constexpr std::array<std::size_t, 8> kRoom = {0, 1, 2, 3, 5, 8, 20, 62};
// For patterns: the most bytes that the target reads, which keeps the table
// built from them within what its two-byte counts can hold; and the most
// letters in one pattern, which keeps the table within the longest pattern
// that a table's header can state.
constexpr std::size_t kMostPatternBytes = 4096;
constexpr std::size_t kMostPatternLetters = 12;

std::uint32_t Number16(std::span<const std::uint8_t> bytes, std::size_t at) {
  return std::uint32_t{bytes[at]} | (std::uint32_t{bytes[at + 1]} << 8U);
}

// Removes the next line from the front of `bytes` and returns it: what comes
// before the first line end, or everything if there is none.
std::span<const std::uint8_t> TakeLine(std::span<const std::uint8_t>& bytes) {
  const auto end = std::find(bytes.begin(), bytes.end(), kLineEnd);
  const auto length = static_cast<std::size_t>(end - bytes.begin());
  const std::span<const std::uint8_t> line = bytes.first(length);
  bytes = bytes.subspan(std::min(length + 1, bytes.size()));
  return line;
}

// The letter list of a table that opened, which follows its language's tag.
std::span<const std::uint8_t> LetterListOf(std::span<const std::uint8_t> table) {
  return table.subspan(kHeaderBytes + table[15], Number16(table, 8) * kListedBytes);
}

// Returns the letter that a letter list assigns to `codePoint`, or 0 if the
// list has no entry for it. Searches from the front, one entry at a time.
std::uint8_t LetterListed(std::span<const std::uint8_t> listed, std::uint32_t codePoint) {
  for (std::size_t at = 0; at + kListedBytes <= listed.size(); at += kListedBytes) {
    if ((Number16(listed, at) | (std::uint32_t{listed[at + 2]} << 16U)) == codePoint) {
      return listed[at + 3];
    }
  }
  return 0;
}

// How many bytes UTF-8 needs for a code point.
std::size_t BytesFor(std::uint32_t codePoint) {
  if (codePoint < 0x80) {
    return 1;
  }
  if (codePoint < 0x800) {
    return 2;
  }
  return codePoint < 0x10000 ? 3 : 4;
}

// One character of a word, as the target's own reading of the word finds it.
struct Character {
  std::size_t at = 0;       // How many bytes of the word come before it.
  bool letter = false;      // Whether it is one of the language's letters,
  std::uint8_t symbol = 0;  // and which one.
};

// Returns the characters of `word`. A byte that does not begin a valid UTF-8
// character counts as a character by itself, and not as a letter. That is
// the case where the character is incomplete, uses more bytes than it needs,
// is half of a surrogate pair, or lies past the last code point.
std::vector<Character> CharactersOf(std::string_view word, std::span<const std::uint8_t> listed) {
  std::vector<Character> characters;
  characters.reserve(word.size());
  for (std::size_t at = 0; at < word.size();) {
    const auto first = static_cast<std::uint8_t>(word[at]);
    std::size_t length = 1;
    std::uint32_t codePoint = first;
    if (first >= 0xF0) {
      length = 4;
      codePoint = first & 0x07U;
    } else if (first >= 0xE0) {
      length = 3;
      codePoint = first & 0x0FU;
    } else if (first >= 0xC0) {
      length = 2;
      codePoint = first & 0x1FU;
    }
    bool good = (first < 0x80 || first >= 0xC0) && first < 0xF8 && word.size() - at >= length;
    for (std::size_t i = 1; good && i < length; ++i) {
      const auto next = static_cast<std::uint8_t>(word[at + i]);
      good = (next & 0xC0U) == 0x80U;
      codePoint = (codePoint << 6U) | (next & 0x3FU);
    }
    good = good && BytesFor(codePoint) == length && codePoint <= 0x10FFFF && (codePoint < 0xD800 || codePoint > 0xDFFF);
    const std::uint8_t symbol = good ? LetterListed(listed, codePoint) : std::uint8_t{0};
    characters.push_back({.at = at, .letter = symbol != 0, .symbol = symbol});
    at += good ? length : 1;
  }
  return characters;
}

// A table that comes from no input: its first state has an edge for each of
// twelve letters and for a word's end, and further states follow those
// edges.
const std::vector<std::uint8_t>& TableOpenedBefore() {
  static const std::vector<std::uint8_t> kTable = bn::test::PlainHyphenTable(
      {"1a", "b1", "1c2", "d3d", "e1e1", ".f1", "g1.", "hy3ph", "1in", "j2k", "k1l1m", "2l1", ".m2n."}, 1, 1);
  return kTable;
}

// A language as the target holds it: the table in memory of exactly its
// size, a copy of the same bytes at another address, and a hyphenator on
// each. The second hyphenator had another table open before, and must keep
// nothing from that table.
struct Language {
  explicit Language(std::span<const std::uint8_t> bytes)
      : table(bytes.begin(), bytes.end()), copy(bytes.begin(), bytes.end()) {
    BN_FUZZ_CHECK(elsewhere.Open(TableOpenedBefore()) == HyphenStatus::kOk, "the target's own table was refused");
  }

  std::vector<std::uint8_t> table;
  std::vector<std::uint8_t> copy;
  Hyphenator hyphenator;
  Hyphenator elsewhere;
  std::span<const std::uint8_t> listed;  // The table's letter list, once the table opens.
};

// Finds where `word` may be broken, and checks the answer against everything
// that does not depend on the patterns. Returns the hyphenation points, and
// adds what the word cost to `spent`.
std::vector<std::uint8_t> PlacesOf(Language& language, std::string_view word, std::size_t room, std::uint32_t& spent) {
  Hyphenator& hyphenator = language.hyphenator;
  std::vector<std::uint8_t> places(Hyphenator::kMaxLetters);
  const std::size_t count = hyphenator.Find(word, places);
  const std::uint32_t work = hyphenator.LastWork();
  spent += work;
  BN_FUZZ_CHECK(count <= places.size(), "a word was given more places than there was room for");
  places.resize(count);

  const std::vector<Character> characters = CharactersOf(word, language.listed);
  BN_FUZZ_CHECK(work <= hyphenator.MostWorkFor(characters.size()),
                "a word took more work than a word of as many characters may");
  BN_FUZZ_CHECK(characters.size() <= Hyphenator::kMaxLetters || count == 0,
                "a word too long to be looked at was given places");

  std::size_t next = 0;  // The character that the current point comes before.
  for (std::size_t i = 0; i < count; ++i) {
    BN_FUZZ_CHECK(i == 0 || places[i] > places[i - 1], "a word's places are not in order");
    while (next < characters.size() && characters[next].at < places[i]) {
      ++next;
    }
    BN_FUZZ_CHECK(next < characters.size() && characters[next].at == places[i],
                  "a place is not at the start of a character of the word");
    std::size_t before = 0;
    while (before < next && characters[next - 1 - before].letter) {
      ++before;
    }
    std::size_t after = 0;
    while (next + after < characters.size() && characters[next + after].letter) {
      ++after;
    }
    BN_FUZZ_CHECK(before >= hyphenator.LeftMin(),
                  "a place has fewer letters directly before it than the language leaves");
    BN_FUZZ_CHECK(after >= hyphenator.RightMin(),
                  "a place has fewer letters directly after it than the language leaves");
  }

  // Again with less room, in memory of exactly that size.
  std::vector<std::uint8_t> fewer(room);
  const std::size_t given = hyphenator.Find(word, fewer);
  BN_FUZZ_CHECK(
      given == std::min(count, room) && std::ranges::equal(std::span<const std::uint8_t>(fewer).first(given),
                                                           std::span<const std::uint8_t>(places).first(given)),
      "with room for fewer places, the first ones were not given");
  // And with the same table at another address.
  std::vector<std::uint8_t> again(Hyphenator::kMaxLetters);
  const std::size_t same = language.elsewhere.Find(word, again);
  BN_FUZZ_CHECK(same == count && std::ranges::equal(std::span<const std::uint8_t>(again).first(same), places),
                "the same table somewhere else in memory gave a word other places");
  return places;
}

// A language that the input supplies as a table, in the table's own bytes.
void ReadTable(bn::fuzz::Input& input, std::size_t room) {
  // How long the table's header states the table is.
  bn::fuzz::Input ahead = input;
  const std::span<const std::uint8_t> header = ahead.Take(kHeaderBytes);
  std::size_t stated = kHeaderBytes;
  if (header.size() == kHeaderBytes) {
    stated +=
        header[15] + (Number16(header, 8) * kListedBytes) + (Number16(header, 10) * kEdgeBytes) + Number16(header, 12);
  }
  Language language(input.Take(stated));

  const HyphenStatus status = language.hyphenator.Open(language.table);
  BN_FUZZ_CHECK(
      status == language.hyphenator.Status() &&
          (status == HyphenStatus::kOk || status == HyphenStatus::kBadTable || status == HyphenStatus::kOtherVersion),
      "opening a table ended with a status it cannot give");
  const bool begunAsATable = language.table.size() >= kHeaderBytes && language.table[0] == 'B' &&
                             language.table[1] == 'N' && language.table[2] == 'H' && language.table[3] == 'Y';
  BN_FUZZ_CHECK((status == HyphenStatus::kOtherVersion) == (begunAsATable && language.table[4] != 2),
                "a table of another version was not said to be one, or one of this version was");
  BN_FUZZ_CHECK(language.elsewhere.Open(language.copy) == status,
                "the same table somewhere else in memory was not taken the same way");
  const bool opened = status == HyphenStatus::kOk;
  if (opened) {
    BN_FUZZ_CHECK(language.table.size() == stated && language.table[15] <= Hyphenator::kMaxLanguageBytes,
                  "a table was opened that is not a header, its language and its three pieces");
    const std::string_view tag = language.hyphenator.Language();
    BN_FUZZ_CHECK(
        static_cast<const void*>(tag.data()) == static_cast<const void*>(language.table.data() + kHeaderBytes) &&
            tag.size() == language.table[15],
        "a table's language is not the tag where it lies in the table");
    BN_FUZZ_CHECK(language.hyphenator.LeftMin() != 0 && language.hyphenator.LeftMin() == language.table[5] &&
                      language.hyphenator.RightMin() != 0 && language.hyphenator.RightMin() == language.table[6],
                  "the fewest letters on each side of a break are not the ones the table gives");
    language.listed = LetterListOf(language.table);
  } else {
    BN_FUZZ_CHECK(
        language.hyphenator.MostWorkFor(Hyphenator::kMaxLetters) == 0 && language.hyphenator.Language().empty(),
        "a table that was refused says how much work a word takes, or has a language");
  }

  std::span<const std::uint8_t> rest = input.Rest();
  std::uint32_t spent = 0;
  for (std::size_t words = 0; words < kMostWords && spent < kMostWork && !rest.empty(); ++words) {
    const std::span<const std::uint8_t> line = TakeLine(rest);
    const std::vector<char> word(line.begin(), line.end());
    const std::vector<std::uint8_t> places = PlacesOf(language, {word.data(), word.size()}, room, spent);
    BN_FUZZ_CHECK(opened || places.empty(), "a table that was refused gave a word a place");
    if (!opened) {
      continue;
    }
    // The target reads the table one edge at a time, for each stretch of
    // letters by itself, in a word that is not too long to examine.
    const std::vector<Character> characters = CharactersOf({word.data(), word.size()}, language.listed);
    std::vector<std::uint8_t> byReading;
    for (std::size_t first = 0; first < characters.size() && characters.size() <= Hyphenator::kMaxLetters;) {
      if (!characters[first].letter) {
        ++first;
        continue;
      }
      std::vector<std::uint8_t> stretch;
      std::size_t end = first;
      for (; end < characters.size() && characters[end].letter; ++end) {
        stretch.push_back(characters[end].symbol);
      }
      for (const std::size_t before : bn::test::PlacesByReadingTable(language.table, stretch)) {
        byReading.push_back(static_cast<std::uint8_t>(characters[first + before].at));
      }
      first = end;
    }
    BN_FUZZ_CHECK(places == byReading, "a word's places are not the ones reading the table an edge at a time gives");
  }
}

// Returns the patterns in a line of an input, and makes a pattern of
// whatever is not one: a byte that cannot be in a pattern becomes a
// lowercase letter, a pattern that already has the most letters allowed ends
// before its next letter, and a pattern with no letter is dropped.
std::vector<std::string> PatternsIn(std::span<const std::uint8_t> line) {
  std::vector<std::string> patterns;
  std::string pattern;
  std::size_t letters = 0;
  const auto end = [&] {
    if (letters != 0) {
      patterns.push_back(pattern);
    }
    pattern.clear();
    letters = 0;
  };
  for (const std::uint8_t byte : line.first(std::min(line.size(), kMostPatternBytes))) {
    if (byte == ' ') {
      end();
      continue;
    }
    const bool digit = byte >= '0' && byte <= '9';
    const bool asItIs = digit || byte == '.' || (byte >= 'a' && byte <= 'z');
    if (!digit && letters == kMostPatternLetters) {
      end();
    }
    pattern += asItIs ? static_cast<char>(byte) : static_cast<char>('a' + (byte % 26));
    letters += digit ? 0 : 1;
  }
  end();
  return patterns;
}

// A language that the input supplies as patterns, which by themselves determine
// where a word may be broken.
void ReadPatterns(bn::fuzz::Input& input, std::size_t room) {
  const unsigned fewest = input.Byte();
  const auto leftMin = static_cast<std::uint8_t>((fewest & 7U) + 1U);
  const auto rightMin = static_cast<std::uint8_t>(((fewest >> 3U) & 7U) + 1U);
  std::span<const std::uint8_t> rest = input.Rest();
  const std::vector<std::string> patterns = PatternsIn(TakeLine(rest));

  Language language(bn::test::PlainHyphenTable(patterns, leftMin, rightMin));
  BN_FUZZ_CHECK(language.hyphenator.Open(language.table) == HyphenStatus::kOk &&
                    language.elsewhere.Open(language.copy) == HyphenStatus::kOk,
                "a table the target made of patterns was refused");
  language.listed = LetterListOf(language.table);

  std::uint32_t spent = 0;
  for (std::size_t words = 0; words < kMostWords && spent < kMostWork && !rest.empty(); ++words) {
    // The word as the target queries it, and in lowercase.
    std::string written;
    std::string small;
    for (const std::uint8_t byte : TakeLine(rest)) {
      const bool capital = byte >= 'A' && byte <= 'Z';
      const bool asItIs = capital || (byte >= 'a' && byte <= 'z');
      const char letter = asItIs ? static_cast<char>(byte) : static_cast<char>('a' + (byte % 26));
      written += letter;
      small += capital ? static_cast<char>(letter - 'A' + 'a') : letter;
    }
    const std::vector<char> word(written.begin(), written.end());
    const std::vector<std::uint8_t> places = PlacesOf(language, {word.data(), word.size()}, room, spent);
    std::vector<std::size_t> byHand;
    if (small.size() <= Hyphenator::kMaxLetters) {
      byHand = bn::test::PlacesByHand(patterns, small, leftMin, rightMin);
    }
    BN_FUZZ_CHECK(std::ranges::equal(places, byHand), "a word's places are not the ones its patterns give it");
  }
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  const std::size_t room = kRoom[(choices >> 1U) & 7U];
  if ((choices & 1U) != 0) {
    ReadPatterns(input, room);
  } else {
    ReadTable(input, room);
  }
  return 0;
}
