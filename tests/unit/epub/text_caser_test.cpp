#include "epub/text_caser.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "core/utf8.h"
#include "epub/style_stack.h"
#include "unicode/case.h"

namespace {

using bn::epub::StyleTransform;
using bn::epub::TextCaser;
using bn::unicode::Case;

// The characters of a field of Unicode's files: numbers in hexadecimal,
// separated by spaces.
std::vector<std::uint32_t> Characters(const std::string& field) {
  std::vector<std::uint32_t> out;
  std::istringstream in(field);
  std::string number;
  while (in >> number) {
    out.push_back(static_cast<std::uint32_t>(std::stoul(number, nullptr, 16)));
  }
  return out;
}

// A line of one of Unicode's files, as its fields separated by semicolons,
// without its comment.
std::vector<std::string> Fields(const std::string& line) {
  std::vector<std::string> fields;
  std::istringstream in(line.substr(0, line.find('#')));
  std::string field;
  while (std::getline(in, field, ';')) {
    fields.push_back(field);
  }
  return fields;
}

// Each character's mapping to each case, as UnicodeData.txt and the
// mappings of SpecialCasing.txt that hold everywhere give it: a character
// with none maps to itself.
struct Mappings {
  std::array<std::map<std::uint32_t, std::vector<std::uint32_t>>, 3> to;
};

Mappings ReadMappings() {
  Mappings mappings;
  std::ifstream data(BN_TEST_UNICODE_DATA_FILE);
  EXPECT_TRUE(data.good()) << BN_TEST_UNICODE_DATA_FILE;
  std::string line;
  while (std::getline(data, line)) {
    const std::vector<std::string> fields = Fields(line);
    if (fields.size() < 13) {
      continue;
    }
    const std::uint32_t character = Characters(fields[0]).at(0);
    // The titlecase field is empty where the titlecase mapping is the
    // uppercase mapping.
    const std::string& upper = fields.at(12);
    const std::string lower = fields.size() > 13 ? fields.at(13) : "";
    const std::string title = fields.size() > 14 && !fields.at(14).empty() ? fields.at(14) : upper;
    for (const auto& [kind, field] :
         {std::pair{Case::kUpper, upper}, std::pair{Case::kLower, lower}, std::pair{Case::kTitle, title}}) {
      if (!field.empty()) {
        mappings.to.at(static_cast<std::size_t>(kind))[character] = Characters(field);
      }
    }
  }
  std::ifstream special(BN_TEST_SPECIAL_CASING_FILE);
  EXPECT_TRUE(special.good()) << BN_TEST_SPECIAL_CASING_FILE;
  std::size_t unconditional = 0;
  while (std::getline(special, line)) {
    std::vector<std::string> fields = Fields(line);
    // The character and its lowercase, titlecase and uppercase mappings,
    // then any condition, and an empty field before the comment.
    if (fields.size() < 4 || (fields.size() > 4 && fields[4].find_first_not_of(' ') != std::string::npos)) {
      continue;
    }
    const std::uint32_t character = Characters(fields[0]).at(0);
    mappings.to.at(static_cast<std::size_t>(Case::kLower))[character] = Characters(fields[1]);
    mappings.to.at(static_cast<std::size_t>(Case::kTitle))[character] = Characters(fields[2]);
    mappings.to.at(static_cast<std::size_t>(Case::kUpper))[character] = Characters(fields[3]);
    ++unconditional;
  }
  EXPECT_GT(unconditional, 100U);
  return mappings;
}

TEST(UnicodeCase, MapsEachCharacterAsUnicodesFilesSay) {
  const Mappings mappings = ReadMappings();
  // Every character of the first two planes, where all the mappings are, and
  // a sample of those above, which map to themselves.
  constexpr std::uint32_t kMapped = 0x20000;
  std::size_t listed = 0;
  for (const Case c : {Case::kUpper, Case::kLower, Case::kTitle}) {
    const auto& expected = mappings.to.at(static_cast<std::size_t>(c));
    listed += expected.size();
    ASSERT_LT(expected.rbegin()->first, kMapped);
    auto next = expected.begin();
    for (std::uint32_t character = 0; character <= bn::core::kLargestCodePoint;
         character += character < kMapped ? 1 : 97) {
      const bn::unicode::CaseMapping mapping = bn::unicode::MapCase(character, c);
      const bool isListed = next != expected.end() && next->first == character;
      const std::size_t count = isListed ? next->second.size() : 1;
      bool same = mapping.count == count;
      for (std::size_t i = 0; same && i < count; ++i) {
        same = mapping.characters.at(i) == (isListed ? next->second.at(i) : character);
      }
      if (!same) {
        ADD_FAILURE() << std::hex << "U+" << character << " to case " << static_cast<int>(c);
        return;
      }
      next = isListed ? std::next(next) : next;
    }
  }
  // About 1,500 characters to each case.
  EXPECT_GT(listed, 4000U);
}

// What a caser makes of some text, in one call with room for all of it.
std::string Cased(TextCaser& caser, std::string_view text, StyleTransform transform) {
  std::string out(text.size() * 3, '\0');
  const TextCaser::Cased done = caser.Case(text, transform, out);
  EXPECT_EQ(done.read, text.size());
  out.resize(done.written);
  return out;
}

std::string Cased(std::string_view text, StyleTransform transform) {
  TextCaser caser;
  return Cased(caser, text, transform);
}

TEST(TextCaser, PutsTextInEachCase) {
  // A sharp s, a dz with a caron, a Greek iota with a diaeresis and an acute,
  // and a capital I with a dot above.
  const std::string_view text =
      "stra\xC3\x9F"
      "e \xC7\x86ungla \xCE\x90 \xC4\xB0stanbul";
  EXPECT_EQ(Cased(text, StyleTransform::kNone), text);
  EXPECT_EQ(Cased(text, StyleTransform::kUppercase), "STRASSE \xC7\x84UNGLA \xCE\x99\xCC\x88\xCC\x81 \xC4\xB0STANBUL");
  EXPECT_EQ(Cased(text, StyleTransform::kLowercase),
            "stra\xC3\x9F"
            "e \xC7\x86ungla \xCE\x90 i\xCC\x87stanbul");
  EXPECT_EQ(Cased(text, StyleTransform::kCapitalize),
            "Stra\xC3\x9F"
            "e \xC7\x85ungla \xCE\x99\xCC\x88\xCC\x81 \xC4\xB0stanbul");
}

TEST(TextCaser, CapitalizesTheFirstLetterOfEachWordOnly) {
  EXPECT_EQ(Cased("don't l\xC2\xB7lu jean-paul 3rd (hello) \xE2\x80\x9Cquoted\xE2\x80\x9D it\xE2\x80\x99s 'n' e.g.",
                  StyleTransform::kCapitalize),
            "Don't L\xC2\xB7lu Jean-Paul 3rd (Hello) \xE2\x80\x9CQuoted\xE2\x80\x9D It\xE2\x80\x99s 'N' E.g.");
  // A soft hyphen and a combining mark change nothing about words. A capital
  // stays as it is, even one whose titlecase differs from it (a DZ with a
  // caron), and a sharp s becomes its titlecase, Ss.
  EXPECT_EQ(Cased("hy\xC2\xADphen e\xCC\x81t\xC3\xA9 ABC \xC7\x84x \xC3\x9F", StyleTransform::kCapitalize),
            "Hy\xC2\xADphen E\xCC\x81t\xC3\xA9 ABC \xC7\x84x Ss");
}

TEST(TextCaser, FollowsAWordThroughTextThatItPasses) {
  TextCaser caser;
  caser.Pass("the ");
  EXPECT_EQ(Cased(caser, "end", StyleTransform::kCapitalize), "End");
  caser.Pass("don");
  EXPECT_EQ(Cased(caser, "'t", StyleTransform::kCapitalize), "'t");
  caser.Pass("it'");
  EXPECT_EQ(Cased(caser, "s", StyleTransform::kCapitalize), "s");
  caser.Pass("'");
  EXPECT_EQ(Cased(caser, "a", StyleTransform::kCapitalize), "a");
  caser.Pass(" '");
  EXPECT_EQ(Cased(caser, "a", StyleTransform::kCapitalize), "A");
  caser.Pass("word");
  caser.Reset();
  EXPECT_EQ(Cased(caser, "next", StyleTransform::kCapitalize), "Next");
}

TEST(TextCaser, WritesWholeCharactersAsFarAsTheRoomGoes) {
  TextCaser caser;
  // Each sharp s becomes two letters in uppercase.
  std::array<char, 7> out{};
  const TextCaser::Cased done = caser.Case("\xC3\x9F\xC3\x9F\xC3\x9F\xC3\x9F", StyleTransform::kUppercase, out);
  EXPECT_EQ(done.read, 6U);
  EXPECT_EQ(done.written, 6U);
  EXPECT_EQ(std::string_view(out.data(), done.written), "SSSSSS");
  std::array<char, 1> tight{};
  EXPECT_EQ(caser.Case("\xC3\x9F", StyleTransform::kUppercase, tight).read, 0U);
}

TEST(TextCaser, PassesBytesThatAreNotUtf8Unchanged) {
  // A byte that begins no character, a character cut short, and a
  // surrogate.
  const std::string_view text =
      "a\xFF"
      "b \xC3 c \xED\xA0\x80"
      "d";
  EXPECT_EQ(Cased(text, StyleTransform::kUppercase),
            "A\xFF"
            "B \xC3 C \xED\xA0\x80"
            "D");
  // Such bytes change nothing about words.
  EXPECT_EQ(Cased(text, StyleTransform::kCapitalize),
            "A\xFF"
            "b \xC3 C \xED\xA0\x80"
            "D");
}

std::size_t Draw(std::mt19937& random, std::size_t below) { return static_cast<std::size_t>(random()) % below; }

TEST(TextCaser, FollowsWordsThroughPassedTextAsThroughCasedText) {
  // Pieces of text that matter to words: letters, separators, joiners, a
  // soft hyphen, a combining mark, and bytes that are not UTF-8.
  const std::array<std::string_view, 12> pieces = {
      "a", "Z", "7", " ", "-", "'", ".", "\xC2\xAD", "\xCC\x81", "\xE2\x80\x99", "\xFF", "\xC3"};
  std::mt19937 random(20261214);  // NOLINT(bugprone-random-generator-seed): the same run every time.
  for (int run = 0; run < 2000; ++run) {
    std::string before;
    const std::size_t count = Draw(random, 6);
    for (std::size_t i = 0; i < count; ++i) {
      const std::size_t piece = Draw(random, pieces.size());
      before += pieces.at(piece);
    }
    const std::string after = "ab cd";
    TextCaser cased;
    TextCaser passed;
    const std::size_t start = Draw(random, 3);
    for (TextCaser* caser : {&cased, &passed}) {
      if (start == 1) {
        caser->Pass("x");
      } else if (start == 2) {
        caser->Pass("x'");
      }
    }
    EXPECT_EQ(Cased(cased, before, StyleTransform::kNone), before);
    passed.Pass(before);
    EXPECT_EQ(Cased(passed, after, StyleTransform::kCapitalize), Cased(cased, after, StyleTransform::kCapitalize))
        << start << " " << before;
  }
}

}  // namespace
