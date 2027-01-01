// The fuzz target for layout::Hyphenator (layout/hyphenator.h), which reads a
// language's table of patterns and the words of a book.
//
// The input:
//
//   byte 0   bit 0:        0 if the input describes the language with a table,
//                          1 if it does so with patterns
//            bits 1 to 3:  the room for hyphenation points when the target
//                          queries a word for the second time (kRoom)
//
//   then, for a table: the table. Its first 16 bytes are the header, which
//   states the lengths of the language tag and of the table's three pieces. The
//   target reads that many bytes after the header, or all that are left.
//
//   or, for patterns: one byte, with the fewest letters before a break, minus
//   one, in bits 0 to 2, and the fewest after a break, minus one, in bits 3 to
//   5. Then the patterns as TeX writes them (hy3ph .un1 4m1p), separated by
//   spaces, up to a line feed. The target replaces any byte that a pattern
//   cannot have with a lowercase letter. It builds a table in which identical
//   branches are not shared.
//
//   then the words, each up to a line feed. With patterns, the target replaces
//   any byte of a word that is not an ASCII letter with a lowercase letter.
//
// The target puts the table, the word, and the room for points each in memory of
// exactly its size, so that the sanitizer reports any access outside them. It
// checks, for any input:
//
//   - The hyphenator opens or rejects a table. A table that opens has only a
//     header, its language tag, and its three pieces. Language() points to the
//     tag in the table. Open() returns kOtherVersion if and only if the table
//     is of another version. After it rejects a table, the hyphenator has no
//     language, and finds no points.
//   - A word needs at most the work that MostWorkFor() allows for its number of
//     characters.
//   - The points of a word are in order, each at the start of a character. At
//     least LeftMin() letters are directly before a point, and at least
//     RightMin() directly after it.
//   - A word of more than kMaxLetters characters has no points.
//   - If a word has more points than there is room for, the hyphenator returns
//     the first points.
//   - A copy of the table at another address, in a hyphenator that had another
//     table open before, gives the same points.
//   - The points match a second implementation
//     (tests/support/hyphen_patterns.h). For a table, it reads the table one
//     edge at a time. For patterns, it compares every pattern with every
//     position in the word.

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

// The sizes, in bytes, of the header and of an entry in the letter list and in
// the list of edges (docs/hyphenation.md, The table's format).
constexpr std::size_t kHeaderBytes = 16;
constexpr std::size_t kListedBytes = 4;
constexpr std::size_t kEdgeBytes = 5;

constexpr std::uint8_t kLineEnd = '\n';
// The target queries at most kMostWords words of an input, and stops once they
// have cost kMostWork (Hyphenator::LastWork()). With some tables, a single word
// costs about a million, and the target must finish an input in a small
// fraction of a second.
constexpr std::size_t kMostWords = 16;
constexpr std::uint32_t kMostWork = 200000;
// The room for hyphenation points when the target queries a word for the second
// time.
constexpr std::array<std::size_t, 8> kRoom = {0, 1, 2, 3, 5, 8, 20, 62};
// The most bytes of patterns, so that the two-byte counts of the table do not
// overflow, and the most letters in a pattern, so that the header can state the
// length of the longest pattern.
constexpr std::size_t kMostPatternBytes = 4096;
constexpr std::size_t kMostPatternLetters = 12;

std::uint32_t Number16(std::span<const std::uint8_t> bytes, std::size_t at) {
  return std::uint32_t{bytes[at]} | (std::uint32_t{bytes[at + 1]} << 8U);
}

// Removes the next line from the front of `bytes`, and returns it without its
// line feed.
std::span<const std::uint8_t> TakeLine(std::span<const std::uint8_t>& bytes) {
  const auto end = std::ranges::find(bytes, kLineEnd);
  const auto length = static_cast<std::size_t>(end - bytes.begin());
  const std::span<const std::uint8_t> line = bytes.first(length);
  bytes = bytes.subspan(std::min(length + 1, bytes.size()));
  return line;
}

// Returns the letter list of a table that opened. The list follows the language
// tag.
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

// Returns the number of bytes that a code point has in UTF-8.
std::size_t BytesFor(std::uint32_t codePoint) {
  if (codePoint < 0x80) {
    return 1;
  }
  if (codePoint < 0x800) {
    return 2;
  }
  return codePoint < 0x10000 ? 3 : 4;
}

// A character of a word.
struct Character {
  std::size_t at = 0;       // Its position in the word, in bytes.
  bool letter = false;      // Whether the language's letter list has it.
  std::uint8_t symbol = 0;  // The letter that the list assigns to it.
};

// Returns the characters of `word`. A byte that does not begin a valid UTF-8
// character counts as a separate character that is not a letter. A UTF-8
// character is invalid if it is incomplete, has more bytes than it needs, is
// half of a surrogate pair, or is past the last code point.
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

// Returns a table that does not depend on the input. Its first state has edges
// for eleven letters and for the boundary of a word, and the table has other
// states after that one.
const std::vector<std::uint8_t>& TableOpenedBefore() {
  static const std::vector<std::uint8_t> kTable = bn::test::PlainHyphenTable(
      {"1a", "b1", "1c2", "d3d", "e1e1", ".f1", "g1.", "hy3ph", "1in", "j2k", "k1l1m", "2l1", ".m2n."}, 1, 1);
  return kTable;
}

// A table in memory of exactly its size, a copy at another address, and a
// hyphenator for each. The second hyphenator had another table open before, and
// must not keep any data from that table.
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

// Returns the hyphenation points of `word`, and adds the work for the word to
// `spent`. Makes all of the checks of the word except the comparison with the
// second implementation.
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

  std::size_t next = 0;  // The character after the current point.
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

  // Queries the word again with less room, in memory of exactly that size.
  std::vector<std::uint8_t> fewer(room);
  const std::size_t given = hyphenator.Find(word, fewer);
  BN_FUZZ_CHECK(
      given == std::min(count, room) && std::ranges::equal(std::span<const std::uint8_t>(fewer).first(given),
                                                           std::span<const std::uint8_t>(places).first(given)),
      "with room for fewer places, the first ones were not given");
  // Queries the word with the copy of the table.
  std::vector<std::uint8_t> again(Hyphenator::kMaxLetters);
  const std::size_t same = language.elsewhere.Find(word, again);
  BN_FUZZ_CHECK(same == count && std::ranges::equal(std::span<const std::uint8_t>(again).first(same), places),
                "the same table somewhere else in memory gave a word other places");
  return places;
}

// Tests an input that supplies a table.
void ReadTable(bn::fuzz::Input& input, std::size_t room) {
  // The length of the table that its header states.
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
    // Each run of letters in the word is a separate word for the patterns.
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

// Returns the patterns in a line of the input. Replaces a byte that cannot be in
// a pattern with a lowercase letter, splits a pattern that has more than
// kMostPatternLetters letters, and drops a pattern without letters.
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

// Tests an input that supplies patterns.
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
    // The word as the target queries it, and the same word in lowercase.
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
