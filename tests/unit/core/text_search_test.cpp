#include "core/text_search.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>

namespace {

// Whether `part` occurs in `text`, and that ContainsText() compared no more
// than it may.
bool Contains(std::string_view text, std::string_view part, bool anyCase = false) {
  std::uint64_t compared = 0;
  const bool found = bn::core::ContainsText(text, part, anyCase, compared);
  EXPECT_LE(compared, bn::core::kMostComparedPerByte * text.size()) << '"' << part << "\" in \"" << text << '"';
  return found;
}

// The text of `length` letters that `number` writes in the first `letters`
// letters of the alphabet.
std::string Written(std::size_t number, std::size_t length, std::size_t letters) {
  std::string text;
  for (std::size_t i = 0; i < length; ++i) {
    text += static_cast<char>('a' + (number % letters));
    number /= letters;
  }
  return text;
}

TEST(TextSearch, FindsAPartWhereverItIsInTheText) {
  EXPECT_TRUE(Contains("z3998:roman", "z3998"));
  EXPECT_TRUE(Contains("z3998:roman", "8:r"));
  EXPECT_TRUE(Contains("z3998:roman", "roman"));
  EXPECT_TRUE(Contains("roman", "roman"));
  EXPECT_FALSE(Contains("roman", "romans"));
  EXPECT_FALSE(Contains("romans roma romaN", "roman "));
  EXPECT_FALSE(Contains("", "a"));
  // An empty part is in any text.
  EXPECT_TRUE(Contains("", ""));
  EXPECT_TRUE(Contains("a", ""));
  // Bytes beyond ASCII, whose order is that of unsigned numbers.
  EXPECT_TRUE(Contains("caf\xC3\xA9 \xC3\xA0 la", "\xC3\xA9 \xC3\xA0"));
  EXPECT_FALSE(Contains("caf\xC3\xA9", "\xC3\xA0"));
}

TEST(TextSearch, IgnoresTheCaseOfAsciiLettersOnlyWhereItIsAskedTo) {
  EXPECT_FALSE(Contains("The Notes", "note"));
  EXPECT_TRUE(Contains("The Notes", "note", true));
  EXPECT_TRUE(Contains("the notes", "E NOTE", true));
  EXPECT_FALSE(Contains("the notes", "E NOTED", true));
  // A capital outside ASCII, and two characters 32 apart that are no letters.
  EXPECT_FALSE(Contains("\xC3\x89", "\xC3\xA9", true));
  EXPECT_FALSE(Contains("[", "{", true));
}

TEST(TextSearch, AgreesWithThePlainSearchForEveryShortTextAndPart) {
  const auto compareAll = [](std::size_t letters, std::size_t longestText, std::size_t longestPart) {
    std::size_t texts = letters;
    for (std::size_t length = 1; length <= longestText; ++length, texts *= letters) {
      for (std::size_t t = 0; t < texts; ++t) {
        const std::string text = Written(t, length, letters);
        std::size_t parts = letters;
        for (std::size_t part = 1; part <= longestPart; ++part, parts *= letters) {
          for (std::size_t p = 0; p < parts; ++p) {
            const std::string looked = Written(p, part, letters);
            ASSERT_EQ(Contains(text, looked), text.find(looked) != std::string::npos)
                << '"' << looked << "\" in \"" << text << '"';
          }
        }
      }
    }
  };
  compareAll(2, 10, 7);
  compareAll(3, 6, 4);
}

TEST(TextSearch, AgreesWithThePlainSearchForLongTextsThatRepeatThemselves) {
  std::mt19937 random(20261223);  // NOLINT(bugprone-random-generator-seed): the same run every time.
  const auto pick = [&random](std::size_t below) -> std::size_t { return random() % below; };
  std::size_t found = 0;
  for (int round = 0; round < 20000; ++round) {
    // A text that repeats a few letters, with a few of its letters changed.
    const std::size_t letters = 2 + pick(2);
    const std::size_t period = 1 + pick(9);
    const std::size_t seed = pick(100000);
    const std::string unit = Written(seed, period, letters);
    const std::size_t length = 1 + pick(300);
    std::string text;
    while (text.size() < length) {
      text += unit;
    }
    for (std::size_t changes = pick(4); changes > 0; --changes) {
      const std::size_t at = pick(text.size());
      const std::size_t letter = pick(letters);
      text[at] = static_cast<char>('a' + letter);
    }
    // A piece of it, perhaps with a letter changed.
    const std::size_t start = pick(text.size());
    const std::size_t size = 1 + pick(text.size() - start);
    std::string part = text.substr(start, size);
    if (pick(2) == 0) {
      const std::size_t at = pick(part.size());
      const std::size_t letter = pick(letters);
      part[at] = static_cast<char>('a' + letter);
    }
    const bool expected = text.find(part) != std::string::npos;
    ASSERT_EQ(Contains(text, part), expected) << '"' << part << "\" in \"" << text << '"';
    found += expected ? 1 : 0;
  }
  // Both answers were common.
  EXPECT_GT(found, 5000U);
  EXPECT_LT(found, 18000U);
}

TEST(TextSearch, ComparesATextOnceForAPartThatNearlyMatchesEverywhere) {
  // The plain search compares all of each part at every place in the text,
  // half a million pairs of bytes.
  const std::string text(2000, 'a');
  for (const std::string& part : {std::string(300, 'a') + "b", "b" + std::string(300, 'a'),
                                  std::string(150, 'a') + "b" + std::string(150, 'a')}) {
    EXPECT_FALSE(Contains(text, part));
    EXPECT_FALSE(Contains(text, part, true));
  }
}

}  // namespace
