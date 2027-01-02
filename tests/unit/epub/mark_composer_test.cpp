#include "epub/mark_composer.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "core/utf8.h"
#include "unicode/composition.h"

namespace {

using bn::epub::MarkComposer;

// Encodes code points as UTF-8.
std::string Utf8(const std::vector<std::uint32_t>& characters) {
  std::string out;
  for (const std::uint32_t c : characters) {
    if (c < 0x80) {
      out += static_cast<char>(c);
    } else if (c < 0x800) {
      out += static_cast<char>(0xC0U | (c >> 6U));
      out += static_cast<char>(0x80U | (c & 0x3FU));
    } else if (c < 0x10000) {
      out += static_cast<char>(0xE0U | (c >> 12U));
      out += static_cast<char>(0x80U | ((c >> 6U) & 0x3FU));
      out += static_cast<char>(0x80U | (c & 0x3FU));
    } else {
      out += static_cast<char>(0xF0U | (c >> 18U));
      out += static_cast<char>(0x80U | ((c >> 12U) & 0x3FU));
      out += static_cast<char>(0x80U | ((c >> 6U) & 0x3FU));
      out += static_cast<char>(0x80U | (c & 0x3FU));
    }
  }
  return out;
}

// Returns the composed text. Passes `text` whole, or in pieces of `characters`
// characters each, and flushes the composer at the end.
std::string Composed(std::string_view text, std::size_t characters = 0) {
  MarkComposer composer;
  std::string out;
  const auto give = [&](std::string_view piece) {
    composer.Give(piece);
    for (std::string_view next = composer.Next(); !next.empty(); next = composer.Next()) {
      out += next;
    }
  };
  if (characters == 0) {
    give(text);
  } else {
    std::size_t from = 0;
    while (from < text.size()) {
      std::size_t to = from;
      for (std::size_t n = 0; n < characters && to < text.size(); ++n) {
        to += bn::core::CharacterAt(text, to).bytes;
      }
      give(text.substr(from, to - from));
      from = to;
    }
  }
  out += composer.Flush();
  return out;
}

TEST(MarkComposer, ComposesALetterAndTheMarksAfterItThatUnicodeComposesItWith) {
  EXPECT_EQ(Composed(Utf8({'a', 0x0301})), Utf8({0x00E1}));
  EXPECT_EQ(Composed(Utf8({'A', 0x030A, 'n', 0x0303, 'o'})), Utf8({0x00C5, 0x00F1, 'o'}));
  // The order of the two marks does not matter: U+0323 has the lower class.
  EXPECT_EQ(Composed(Utf8({'e', 0x0323, 0x0302})), Utf8({0x1EC7}));
  EXPECT_EQ(Composed(Utf8({'e', 0x0302, 0x0323})), Utf8({0x1EC7}));
  // A mark that does not compose stays after its letter.
  EXPECT_EQ(Composed(Utf8({'q', 0x0301, 'x'})), Utf8({'q', 0x0301, 'x'}));
  EXPECT_EQ(Composed(Utf8({'e', 0x0323, 0x0301})), Utf8({0x1EB9, 0x0301}));
}

TEST(MarkComposer, LeavesEachPrecomposedCharacterAsItIs) {
  // NFC would replace each of these: two angle brackets, a Greek letter with
  // oxia, the em quad, the angstrom sign, a Devanagari letter with nukta, and a
  // compatibility ideograph.
  for (const std::uint32_t c : {0x2329U, 0x232AU, 0x1F77U, 0x2001U, 0x212BU, 0x0958U, 0xF900U}) {
    EXPECT_EQ(Composed(Utf8({'x', c, 'y'})), Utf8({'x', c, 'y'})) << c;
  }
  // Canonical order puts U+0323 before the circumflex of U+00EA, so NFC turns
  // these two characters into U+1EC7.
  EXPECT_EQ(Composed(Utf8({0x00EA, 0x0323})), Utf8({0x00EA, 0x0323}));
}

TEST(MarkComposer, SortsMarksByCombiningClassWhereNoneComposes) {
  // An Arabic shadda (class 33) moves after a fathatan (class 27).
  EXPECT_EQ(Composed(Utf8({0x064A, 0x0651, 0x064B, 0x0627})), Utf8({0x064A, 0x064B, 0x0651, 0x0627}));
}

TEST(MarkComposer, KnowsWhichCharactersAreCombiningMarks) {
  // The third field of a line in UnicodeData.txt is the general category.
  std::ifstream file(BN_TEST_UNICODE_DATA_FILE);
  ASSERT_TRUE(file.good()) << BN_TEST_UNICODE_DATA_FILE;
  std::set<std::uint32_t> marks;
  std::string line;
  while (std::getline(file, line)) {
    const std::size_t category = line.find(';', line.find(';') + 1) + 1;
    if (line.at(category) == 'M') {
      marks.insert(static_cast<std::uint32_t>(std::stoul(line, nullptr, 16)));
    }
  }
  EXPECT_GT(marks.size(), 2000U);
  std::size_t wrong = 0;
  for (std::uint32_t c = 0; c <= 0x10FFFF; ++c) {
    wrong += bn::unicode::IsCombiningMark(c) == marks.contains(c) ? 0 : 1;
    // Every character with a combining class other than 0 is a mark.
    wrong += bn::unicode::CombiningClass(c) != 0 && !marks.contains(c) ? 1 : 0;
  }
  EXPECT_EQ(wrong, 0U);
  EXPECT_FALSE(bn::unicode::IsCombiningMark(0xFFFFFFFF));
}

TEST(MarkComposer, ComposesHangulSyllablesByUnicodesRule) {
  EXPECT_EQ(Composed(Utf8({0x1100, 0x1161})), Utf8({0xAC00}));
  EXPECT_EQ(Composed(Utf8({0x1100, 0x1161, 0x11A8})), Utf8({0xAC01}));
  EXPECT_EQ(Composed(Utf8({0xAC00, 0x11A8})), Utf8({0xAC01}));
  // This syllable already has a trailing consonant.
  EXPECT_EQ(Composed(Utf8({0xAC01, 0x11A8})), Utf8({0xAC01, 0x11A8}));
}

TEST(MarkComposer, ReturnsUnchangedTextInPlaceAndHoldsBackOnlyALastCharacterThatMightCompose) {
  MarkComposer composer;
  // The composer holds nothing back here, because a full stop composes with
  // nothing.
  const std::string ended = "Nothing here changes: caf\xC3\xA9 \xE4\xB8\xAD\xE6\x96\x87.";
  composer.Give(ended);
  const std::string_view all = composer.Next();
  EXPECT_EQ(all.data(), ended.data()) << "the text given, not a copy";
  EXPECT_EQ(all.size(), ended.size());
  EXPECT_TRUE(composer.Next().empty());
  EXPECT_FALSE(composer.Holding());
  // The composer holds the last letter, because the next piece might begin with
  // a mark for it.
  const std::string open = "and then a";
  composer.Give(open);
  const std::string_view most = composer.Next();
  EXPECT_EQ(most.data(), open.data());
  EXPECT_EQ(most.size(), open.size() - 1);
  EXPECT_TRUE(composer.Next().empty());
  EXPECT_TRUE(composer.Holding());
  EXPECT_EQ(composer.Flush(), "a");
  EXPECT_FALSE(composer.Holding());
}

TEST(MarkComposer, ComposesAcrossPiecesButNotAcrossAFlush) {
  const std::string text = Utf8({'c',    'a',    'f', 'e',    0x0301, ' ',    'e', 0x0302, 0x0323, ' ', 0x1100,
                                 0x1161, 0x11A8, ' ', 0x064A, 0x0651, 0x064B, ' ', 'o',    0x0308, '.'});
  const std::string whole = Composed(text);
  EXPECT_EQ(whole,
            Utf8({'c', 'a', 'f', 0x00E9, ' ', 0x1EC7, ' ', 0xAC01, ' ', 0x064A, 0x064B, 0x0651, ' ', 0x00F6, '.'}));
  for (std::size_t characters = 1; characters <= 5; ++characters) {
    EXPECT_EQ(Composed(text, characters), whole) << characters;
  }
  MarkComposer composer;
  composer.Give("a");
  EXPECT_TRUE(composer.Next().empty());
  EXPECT_EQ(composer.Flush(), "a");
  const std::string rest = Utf8({0x0301, 'b'});
  composer.Give(rest);
  EXPECT_EQ(composer.Next(), Utf8({0x0301}));
  EXPECT_TRUE(composer.Next().empty());
  EXPECT_EQ(composer.Flush(), "b");
}

TEST(MarkComposer, CutsARunOfMoreMarksThanItComposesAndLeavesInvalidUtf8Unchanged) {
  // The dot below (U+0323) is one mark too many, so it begins a new run. The
  // composer does not sort it before the diaereses or compose it with the `a`.
  std::vector<std::uint32_t> run = {'a'};
  run.insert(run.end(), MarkComposer::kMostMarks, 0x0308);
  run.push_back(0x0323);
  std::vector<std::uint32_t> expected = {0x00E4};
  expected.insert(expected.end(), MarkComposer::kMostMarks - 1, 0x0308);
  expected.push_back(0x0323);
  EXPECT_EQ(Composed(Utf8(run)), Utf8(expected));
  // The mark after the invalid byte has no letter to compose with.
  EXPECT_EQ(Composed("a\xFF\xCC\x81"), "a\xFF\xCC\x81");
  EXPECT_EQ(Composed("\xCC\x81\xCC"), "\xCC\x81\xCC");
  EXPECT_EQ(Composed(""), "");
}

// Returns the code points in a field of NormalizationTest.txt, which writes
// them in hexadecimal, separated by spaces.
std::vector<std::uint32_t> Field(const std::string& field) {
  std::vector<std::uint32_t> characters;
  std::istringstream in(field);
  std::string hex;
  while (in >> hex) {
    characters.push_back(static_cast<std::uint32_t>(std::stoul(hex, nullptr, 16)));
  }
  return characters;
}

TEST(MarkComposer, ComposesWhatUnicodesOwnTestsDecomposeAndLeavesWhatTheyComposeAsItIs) {
  std::ifstream file(BN_TEST_NORMALIZATION_FILE);
  ASSERT_TRUE(file.good()) << BN_TEST_NORMALIZATION_FILE;
  std::size_t lines = 0;
  std::string line;
  while (std::getline(file, line)) {
    if (line.empty() || line[0] == '#' || line[0] == '@') {
      continue;
    }
    std::vector<std::string> fields;
    std::istringstream in(line);
    std::string field;
    while (fields.size() < 5 && std::getline(in, field, ';')) {
      fields.push_back(field);
    }
    ASSERT_EQ(fields.size(), 5U) << line;
    // Field 0 is the source text, which the test does not use.
    const std::string nfc = Utf8(Field(fields[1]));
    const std::string nfd = Utf8(Field(fields[2]));
    const std::string nfkc = Utf8(Field(fields[3]));
    const std::string nfkd = Utf8(Field(fields[4]));
    EXPECT_EQ(Composed(nfd), nfc) << line;
    EXPECT_EQ(Composed(nfc), nfc) << line;
    EXPECT_EQ(Composed(nfkd), nfkc) << line;
    EXPECT_EQ(Composed(nfkc), nfkc) << line;
    ++lines;
  }
  EXPECT_GT(lines, 15000U);
}

}  // namespace
