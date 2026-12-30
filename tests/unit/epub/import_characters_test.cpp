#include "epub/import_characters.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string_view>

namespace {

using bn::epub::CharacterOf;
using bn::epub::IsCloser;
using bn::epub::IsLetter;
using bn::epub::IsMark;
using bn::epub::IsOneLetter;
using bn::epub::IsOrnament;
using bn::epub::IsStop;
using bn::epub::IsWideStop;
using bn::epub::OrnamentBytes;

TEST(ImportCharacters, ReadsTheFirstCharacterAndReplacesBytesThatAreNone) {
  EXPECT_EQ(CharacterOf("A word"), 0x41U);
  EXPECT_EQ(CharacterOf("\xC3\xA9t\xC3\xA9"), 0xE9U);   // été
  EXPECT_EQ(CharacterOf("\xE2\x80\x94 and"), 0x2014U);  // An em dash.
  EXPECT_EQ(CharacterOf("\xFF"), 0xFFFDU);              // No character begins with 0xFF.
  EXPECT_EQ(CharacterOf("\xE2\x80"), 0xFFFDU);          // A character cut short.
  EXPECT_FALSE(IsLetter(CharacterOf("\xFF")) || IsMark(CharacterOf("\xFF")) || IsOrnament(CharacterOf("\xFF")));
}

TEST(ImportCharacters, TakesQuotationMarksAndTheMarksThatOpenASpanishSentenceAsMarks) {
  for (const std::uint32_t mark : {0x22U, 0x27U, 0xA1U, 0xABU, 0xBBU, 0xBFU, 0x2018U, 0x2019U, 0x201AU, 0x201CU,
                                   0x201DU, 0x201EU, 0x2039U, 0x203AU}) {
    EXPECT_TRUE(IsMark(mark)) << mark;
  }
  for (const std::uint32_t other : {0x41U, 0x28U, 0x5BU, 0x2DU, 0x2014U, 0x300CU}) {
    EXPECT_FALSE(IsMark(other)) << other;
  }
}

TEST(ImportCharacters, TakesBlanksAndTheSignsOfARowBetweenScenesAsOrnaments) {
  for (const std::uint32_t ornament : {
           0x20U,   0x09U,   0x2AU,   0x2BU,   0x2DU,   0x3DU,   0x5FU,   0x7EU,   0xA0U,
           0xADU,   0xB7U,   0x2003U, 0x200DU, 0x2014U, 0x2020U, 0x2022U, 0x2026U, 0x2042U,
           0x204EU, 0x2055U, 0x2190U, 0x2605U, 0x2766U, 0x2BFFU, 0x3000U, 0xFE0FU, 0xFEFFU,
       }) {
    EXPECT_TRUE(IsOrnament(ornament)) << ornament;
  }
  // A number sign and a full stop may begin a title, and quotation marks,
  // brackets, letters, and digits are text.
  for (const std::uint32_t text :
       {0x23U, 0x2EU, 0x22U, 0x28U, 0x41U, 0x31U, 0x2016U, 0x2030U, 0x2054U, 0x2C00U, 0xFFFDU}) {
    EXPECT_FALSE(IsOrnament(text)) << text;
  }
}

TEST(ImportCharacters, CountsTheBytesBeforeTheFirstCharacterThatIsNeitherABlankNorAnOrnament) {
  EXPECT_EQ(OrnamentBytes("* * *"), 5U);
  EXPECT_EQ(OrnamentBytes("*** One"), 4U);
  EXPECT_EQ(OrnamentBytes("\xE2\x80\x94 Who?"), 4U);  // An em dash and a space.
  EXPECT_EQ(OrnamentBytes("#1 The Beginning"), 0U);
  EXPECT_EQ(OrnamentBytes("\xFF* *"), 0U);
  EXPECT_EQ(OrnamentBytes(""), 0U);
}

TEST(ImportCharacters, TakesTheMarksThatCloseAfterASentenceAsClosers) {
  for (const std::uint32_t closer : {0x22U, 0x27U, 0x29U, 0x5DU, 0xBBU, 0x2019U, 0x201DU, 0x203AU, 0x3009U, 0x300BU,
                                     0x300DU, 0x300FU, 0xFF09U, 0xFF63U}) {
    EXPECT_TRUE(IsCloser(closer)) << closer;
  }
  for (const std::uint32_t opener : {0x28U, 0x5BU, 0xABU, 0x2018U, 0x201CU, 0x300CU}) {
    EXPECT_FALSE(IsCloser(opener)) << opener;
  }
}

TEST(ImportCharacters, TellsAStopFromAChineseOrJapaneseStop) {
  for (const std::uint32_t stop : {0x2EU, 0x21U, 0x3FU, 0x2026U}) {
    EXPECT_TRUE(IsStop(stop)) << stop;
    EXPECT_FALSE(IsWideStop(stop)) << stop;
  }
  for (const std::uint32_t wide : {0x3002U, 0xFF01U, 0xFF1FU, 0xFF61U}) {
    EXPECT_TRUE(IsWideStop(wide)) << wide;
    EXPECT_FALSE(IsStop(wide)) << wide;
  }
  for (const std::uint32_t other : {0x2CU, 0x3BU, 0x3AU, 0x3001U}) {
    EXPECT_FALSE(IsStop(other) || IsWideStop(other)) << other;
  }
}

TEST(ImportCharacters, TakesTheLettersOfTheLatinGreekAndCyrillicAlphabetsWithoutTheirSigns) {
  for (const std::uint32_t letter :
       {0x41U, 0x7AU, 0xC0U, 0xDFU, 0xE9U, 0x24FU, 0x3A9U, 0x3C9U, 0x416U, 0x48AU, 0x52FU, 0x1E9EU, 0x1F00U}) {
    EXPECT_TRUE(IsLetter(letter)) << letter;
  }
  // Digits, the multiplication and division signs, the Greek question mark
  // and ano teleia, the Cyrillic thousands sign and combining marks, and other
  // alphabets.
  for (const std::uint32_t sign :
       {0x31U, 0x20U, 0xD7U, 0xF7U, 0x37EU, 0x387U, 0x482U, 0x489U, 0x531U, 0x5D0U, 0x2000U, 0x4E00U}) {
    EXPECT_FALSE(IsLetter(sign)) << sign;
  }
}

TEST(ImportCharacters, TakesOneLetterWithItsMarksAsOneLetter) {
  EXPECT_TRUE(IsOneLetter("A"));
  EXPECT_TRUE(IsOneLetter("\xC3\x89"));                                   // É
  EXPECT_TRUE(IsOneLetter("\xE2\x80\x9C\x41"));                           // “A
  EXPECT_TRUE(IsOneLetter("\xC2\xBF\xC3\x89"));                           // ¿É
  EXPECT_TRUE(IsOneLetter("\xE2\x80\x98\xE2\x80\x9C\x41"));               // ‘“A
  EXPECT_FALSE(IsOneLetter("\xE2\x80\x98\xE2\x80\x98\xE2\x80\x9C\x41"));  // Three marks.
  // Combining marks may follow the letter.
  EXPECT_TRUE(IsOneLetter("\xD0\x90\xCC\x81"));
  EXPECT_TRUE(IsOneLetter("\xE2\x80\x9CQ\xCC\xA3\xCC\x81"));
  EXPECT_FALSE(IsOneLetter("\xCC\x81"));
  EXPECT_FALSE(IsOneLetter("\xCC\x81\x41"));
  EXPECT_FALSE(IsOneLetter("A\xCC\x81."));
  EXPECT_FALSE(IsOneLetter("A\xCC\x81\x42"));
  EXPECT_FALSE(IsOneLetter("A\xE2\x80\x9D"));
  EXPECT_FALSE(IsOneLetter("AB"));
  EXPECT_FALSE(IsOneLetter("A."));
  EXPECT_FALSE(IsOneLetter("\xE2\x80\x9C"));
  EXPECT_FALSE(IsOneLetter("1"));
  EXPECT_FALSE(IsOneLetter(""));
}

}  // namespace
