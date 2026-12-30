#include "ui/prose_lines.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "draw/font.h"
#include "font_image.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/reading_choices.h"
#include "ui/screen_text.h"

namespace {

using bn::ui::ProseLines;
using bn::ui::ScreenText;

// A fonts image with one face at size 20. Each printable character is a block
// of ink 8 pixels wide that advances the pen 10, but "i" is 3 wide and advances
// 5, and "m" is 13 wide and advances 15. An "é" is as wide as most, and a space
// advances the pen 5. So a word of n ordinary characters is 10n - 2 pixels
// wide.
struct Fixture {
  Fixture() {
    bn::test::ImageFace face = bn::test::EmptyFace(0, 0, 20);
    for (std::uint32_t letter = '!'; letter <= '~'; ++letter) {
      face.glyphs[letter] = bn::test::Block(40, 8, 12, 3);
    }
    face.glyphs['i'] = bn::test::Block(20, 3, 12, 3);
    face.glyphs['m'] = bn::test::Block(60, 13, 12, 3);
    face.glyphs[0xE9] = bn::test::Block(40, 8, 12, 3);
    face.glyphs[' '] = bn::test::Blank(20);
    image = bn::test::FontImageBytes({face});
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
    bn::layout::ReadingChoices choices;
    choices.size = 20;
    choices.pageWidth = 400;
    choices.pageHeight = 600;
    EXPECT_TRUE(setting.Choose(choices));
    style = text.StyleAt(20, ScreenText::Weight::kRegular);
  }

  // Adds `paragraph` to `lines`, broken for `width` pixels.
  void Add(ProseLines& lines, std::string_view paragraph, std::int32_t width) {
    lines.Add(paragraph, text, style, width);
  }
  // The lines of `paragraph` alone, as text.
  std::vector<std::string> LinesOf(std::string_view paragraph, std::int32_t width) {
    ProseLines lines;
    Add(lines, paragraph, width);
    std::vector<std::string> found;
    found.reserve(lines.Count());
    for (std::size_t index = 0; index < lines.Count(); ++index) {
      found.emplace_back(ProseLines::In(paragraph, lines.At(index)));
    }
    return found;
  }

  std::vector<std::uint8_t> image;
  bn::draw::FontImage fonts;
  bn::layout::FaceMeasure measure;
  bn::layout::FaceSetting setting{fonts, measure};
  ScreenText text{setting, measure};
  ScreenText::Style style;
};

std::size_t Draw(std::mt19937& random, std::size_t below) { return std::size_t{random()} % below; }

TEST(ProseLines, BreaksAParagraphAtItsSpacesWithAsManyWordsAsFit) {
  Fixture fixture;
  // Three words of four characters are 38 + 45 + 45 = 128 pixels wide.
  const std::vector<std::string> three = {"abcd efgh jkln", "opqr stuv wxyz", "abcd"};
  EXPECT_EQ(fixture.LinesOf("abcd efgh jkln opqr stuv wxyz abcd", 128), three);
  const std::vector<std::string> two = {"abcd efgh", "jkln opqr", "stuv wxyz", "abcd"};
  EXPECT_EQ(fixture.LinesOf("abcd efgh jkln opqr stuv wxyz abcd", 127), two);
  const std::vector<std::string> one = {"abcd efgh jkln opqr stuv wxyz abcd"};
  EXPECT_EQ(fixture.LinesOf("abcd efgh jkln opqr stuv wxyz abcd", 400), one);
}

TEST(ProseLines, BreaksEveryLineWhereTheScreenTextBreaksIt) {
  Fixture fixture;
  std::mt19937 random(20261229);  // NOLINT(bugprone-random-generator-seed): the same paragraphs in every run.
  for (int trial = 0; trial < 300; ++trial) {
    // Words of narrow, ordinary and wide characters, some longer than a line,
    // with one space between two of them and now and then two.
    std::string paragraph;
    const std::size_t words = 1 + Draw(random, 40);
    for (std::size_t word = 0; word < words; ++word) {
      const std::size_t spaces = Draw(random, 12) == 0 ? 2 : 1;
      paragraph.append(word == 0 ? 0 : spaces, ' ');
      const std::size_t letters = 1 + Draw(random, Draw(random, 8) == 0 ? 30 : 9);
      for (std::size_t letter = 0; letter < letters; ++letter) {
        paragraph += "immabcde"[Draw(random, 8)];
      }
    }
    const auto width = static_cast<std::int32_t>(40 + Draw(random, 300));
    ProseLines lines;
    fixture.Add(lines, paragraph, width);
    ASSERT_GT(lines.Count(), 0U);
    std::size_t at = 0;
    for (std::size_t index = 0; index < lines.Count(); ++index) {
      const ProseLines::Line line = lines.At(index);
      ASSERT_EQ(line.begin, at) << paragraph << " at " << width;
      // Without the spaces that it may end with, where the text has two in a row.
      std::size_t end = fixture.text.LineEnd(paragraph, at, fixture.style, width);
      end = paragraph.find_last_not_of(' ', end - 1) + 1;
      const std::string_view whole = std::string_view(paragraph).substr(at, end - at);
      if (whole.find(' ') == std::string_view::npos && fixture.text.Width(whole, fixture.style) > width) {
        // A word too wide for a line: as many of its characters as fit.
        ASSERT_GT(line.end, line.begin);
        ASSERT_LT(line.end, end);
        const std::string_view kept = ProseLines::In(paragraph, line);
        EXPECT_TRUE(kept.size() == 1 || fixture.text.Width(kept, fixture.style) <= width) << paragraph;
        EXPECT_GT(fixture.text.Width(std::string_view(paragraph).substr(at, kept.size() + 1), fixture.style), width);
      } else {
        ASSERT_EQ(line.end, end) << paragraph << " at " << width;
      }
      at = paragraph.find_first_not_of(' ', line.end);
      at = at == std::string::npos ? paragraph.size() : at;
    }
    EXPECT_EQ(at, paragraph.size());
  }
}

TEST(ProseLines, CutsAWordTooWideForALineBetweenTwoCharacters) {
  Fixture fixture;
  // Ten characters are 98 pixels wide.
  // What is left of the word shares a line with the words after it.
  const std::vector<std::string> cut = {"ab", "0123456789", "0123456789", "01234 cd"};
  EXPECT_EQ(fixture.LinesOf("ab 0123456789012345678901234 cd", 100), cut);
  // Each "é" is two bytes.
  std::string accents;
  for (int letter = 0; letter < 25; ++letter) {
    accents += "\xC3\xA9";
  }
  const std::vector<std::string> lines = fixture.LinesOf(accents, 100);
  ASSERT_EQ(lines.size(), 3U);
  EXPECT_EQ(lines[0].size(), 20U);
  EXPECT_EQ(lines[1].size(), 20U);
  EXPECT_EQ(lines[2].size(), 10U);
  // In a room narrower than a character, a line still has one.
  const std::vector<std::string> each = {"a", "b", "c"};
  EXPECT_EQ(fixture.LinesOf("abc", 4), each);
  const std::vector<std::string> eachAccent = {"\xC3\xA9", "\xC3\xA9"};
  EXPECT_EQ(fixture.LinesOf("\xC3\xA9\xC3\xA9", 4), eachAccent);
}

TEST(ProseLines, CutsAWordLongerThanItMeasuresIntoLinesThatFit) {
  Fixture fixture;
  // 5,000 characters with no space, and a word after them.
  const std::string paragraph = std::string(5000, 'a') + " b";
  const std::vector<std::string> lines = fixture.LinesOf(paragraph, 100);
  // Ten characters are 98 pixels wide.
  ASSERT_EQ(lines.size(), 501U);
  for (std::size_t index = 0; index < 500; ++index) {
    ASSERT_EQ(lines[index], std::string(10, 'a')) << index;
  }
  EXPECT_EQ(lines[500], "b");
}

TEST(ProseLines, KeepsAnEmptyParagraphAsAnEmptyLine) {
  Fixture fixture;
  ProseLines lines;
  const std::vector<std::string_view> paragraphs = {"abcd efgh", "", "   ", "jkln"};
  for (const std::string_view paragraph : paragraphs) {
    fixture.Add(lines, paragraph, 60);
  }
  EXPECT_EQ(lines.Paragraphs(), 4U);
  ASSERT_EQ(lines.Count(), 5U);
  const std::vector<std::string_view> expected = {"abcd", "efgh", "", "", "jkln"};
  const std::vector<std::uint16_t> from = {0, 0, 1, 2, 3};
  for (std::size_t index = 0; index < lines.Count(); ++index) {
    const ProseLines::Line line = lines.At(index);
    EXPECT_EQ(line.paragraph, from[index]) << index;
    EXPECT_EQ(ProseLines::In(paragraphs[line.paragraph], line), expected[index]) << index;
  }
  // Past the last line, and for a line that its paragraph does not hold.
  EXPECT_EQ(lines.At(5).end, 0U);
  EXPECT_EQ(ProseLines::In("ab", {.paragraph = 0, .begin = 1, .end = 3}), "");
}

TEST(ProseLines, LeavesOutTheSpacesAroundALine) {
  Fixture fixture;
  const std::vector<std::string> lines = {"abcd", "efgh"};
  EXPECT_EQ(fixture.LinesOf("  abcd   efgh  ", 60), lines);
}

TEST(ProseLines, KeepsHundredsOfLinesAndForgetsThemAll) {
  Fixture fixture;
  ProseLines lines;
  for (int paragraph = 0; paragraph < 500; ++paragraph) {
    fixture.Add(lines, "abcd efgh jkln", 60);
  }
  EXPECT_FALSE(lines.Cut());
  ASSERT_EQ(lines.Count(), 1500U);
  EXPECT_EQ(lines.At(1499).paragraph, 499U);
  EXPECT_EQ(lines.At(1499).begin, 10U);
  EXPECT_EQ(lines.At(1499).end, 14U);
  lines.Clear();
  EXPECT_EQ(lines.Count(), 0U);
  EXPECT_EQ(lines.Paragraphs(), 0U);
  fixture.Add(lines, "abcd", 60);
  EXPECT_EQ(lines.At(0).paragraph, 0U);
}

TEST(ProseLines, StopsAtTheMostParagraphsThatALineCanName) {
  Fixture fixture;
  ProseLines lines;
  for (int paragraph = 0; paragraph < 65536; ++paragraph) {
    fixture.Add(lines, "", 60);
  }
  EXPECT_FALSE(lines.Cut());
  EXPECT_EQ(lines.Count(), 65536U);
  fixture.Add(lines, "abcd", 60);
  EXPECT_TRUE(lines.Cut());
  EXPECT_EQ(lines.Count(), 65536U);
}

}  // namespace
