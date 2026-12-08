#include "epub/mark_composer.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "core/utf8.h"

namespace {

using bn::epub::MarkComposer;

// Text as UTF-8, from code points.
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

// Returns what the composer makes of some text, given whole or in pieces of
// `characters` characters each, and flushed at the end.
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
  // The composer first puts the marks in order of their classes, whichever
  // order they came in.
  EXPECT_EQ(Composed(Utf8({'e', 0x0323, 0x0302})), Utf8({0x1EC7}));
  EXPECT_EQ(Composed(Utf8({'e', 0x0302, 0x0323})), Utf8({0x1EC7}));
  // A mark that composes with nothing stays after the letter it came with.
  EXPECT_EQ(Composed(Utf8({'q', 0x0301, 'x'})), Utf8({'q', 0x0301, 'x'}));
  EXPECT_EQ(Composed(Utf8({'e', 0x0323, 0x0301})), Utf8({0x1EB9, 0x0301}));
}

TEST(MarkComposer, ChangesNoCharacterThatIsOneAlready) {
  // NFC would change each of these: the angle brackets to CJK's, Greek with
  // oxia to Greek with tonos, the em quad to an em space, the angstrom sign to
  // A with a ring, a Devanagari letter with nukta and a compatibility ideograph
  // each to another character or two.
  for (const std::uint32_t c : {0x2329U, 0x232AU, 0x1F77U, 0x2001U, 0x212BU, 0x0958U, 0xF900U}) {
    EXPECT_EQ(Composed(Utf8({'x', c, 'y'})), Utf8({'x', c, 'y'})) << c;
  }
  // A composed letter and a mark that would go before its own mark: NFC turns
  // them into U+1EC7.
  EXPECT_EQ(Composed(Utf8({0x00EA, 0x0323})), Utf8({0x00EA, 0x0323}));
}

TEST(MarkComposer, PutsMarksInTheOrderOfTheirClassesWhereNoneComposes) {
  // Arabic: a shadda before a fathatan goes after it.
  EXPECT_EQ(Composed(Utf8({0x064A, 0x0651, 0x064B, 0x0627})), Utf8({0x064A, 0x064B, 0x0651, 0x0627}));
}

TEST(MarkComposer, ComposesHangulSyllablesByUnicodesRule) {
  EXPECT_EQ(Composed(Utf8({0x1100, 0x1161})), Utf8({0xAC00}));
  EXPECT_EQ(Composed(Utf8({0x1100, 0x1161, 0x11A8})), Utf8({0xAC01}));
  EXPECT_EQ(Composed(Utf8({0xAC00, 0x11A8})), Utf8({0xAC01}));
  // A syllable that has its trailing consonant takes no other.
  EXPECT_EQ(Composed(Utf8({0xAC01, 0x11A8})), Utf8({0xAC01, 0x11A8}));
}

TEST(MarkComposer, GivesTextThatChangesNothingAsItIsHoldingBackOnlyALastCharacterThatMightCompose) {
  MarkComposer composer;
  // Text that ends in a full stop, which composes with nothing, comes out whole
  // as it is.
  const std::string ended = "Nothing here changes: caf\xC3\xA9 \xE4\xB8\xAD\xE6\x96\x87.";
  composer.Give(ended);
  const std::string_view all = composer.Next();
  EXPECT_EQ(all.data(), ended.data()) << "the text given, not a copy";
  EXPECT_EQ(all.size(), ended.size());
  EXPECT_TRUE(composer.Next().empty());
  EXPECT_FALSE(composer.Holding());
  // Text that ends in a letter, which a mark in the next piece might compose
  // with, comes out except for the letter, which the composer holds back.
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

TEST(MarkComposer, ComposesAcrossThePiecesTextComesInButNotAcrossWhatItLetGoOf) {
  const std::string text = Utf8({'c',    'a',    'f', 'e',    0x0301, ' ',    'e', 0x0302, 0x0323, ' ', 0x1100,
                                 0x1161, 0x11A8, ' ', 0x064A, 0x0651, 0x064B, ' ', 'o',    0x0308, '.'});
  const std::string whole = Composed(text);
  EXPECT_EQ(whole,
            Utf8({'c', 'a', 'f', 0x00E9, ' ', 0x1EC7, ' ', 0xAC01, ' ', 0x064A, 0x064B, 0x0651, ' ', 0x00F6, '.'}));
  for (std::size_t characters = 1; characters <= 5; ++characters) {
    EXPECT_EQ(Composed(text, characters), whole) << characters;
  }
  // Flushed between the letter and the mark, they stay two characters.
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

TEST(MarkComposer, CutsARunOfMoreMarksThanItComposesAndKeepsBytesThatAreNotUtf8) {
  // After as many marks as the composer accepts, the next mark begins a new
  // run: the dot below does not move before the umlauts, and does not compose
  // with the a.
  std::vector<std::uint32_t> run = {'a'};
  run.insert(run.end(), MarkComposer::kMostMarks, 0x0308);
  run.push_back(0x0323);
  std::vector<std::uint32_t> expected = {0x00E4};
  expected.insert(expected.end(), MarkComposer::kMostMarks - 1, 0x0308);
  expected.push_back(0x0323);
  EXPECT_EQ(Composed(Utf8(run)), Utf8(expected));
  // A byte that is not UTF-8 comes out as it went in, and a mark after it has
  // no letter to compose with.
  EXPECT_EQ(Composed("a\xFF\xCC\x81"), "a\xFF\xCC\x81");
  EXPECT_EQ(Composed("\xCC\x81\xCC"), "\xCC\x81\xCC");
  EXPECT_EQ(Composed(""), "");
}

// Unicode's own normalization tests: each line gives a text in its five forms,
// and the decomposed forms compose to the composed forms.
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
    // The NFC and NFD forms, and the NFKC and NFKD.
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
