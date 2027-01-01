#include "layout/capital_gatherer.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

#include "epub/segment.h"

namespace {

using bn::epub::RunStyle;
using bn::epub::SegmentBlock;
using bn::layout::CapitalGatherer;

// Returns the head of a block whose record has a drop cap of `characters`
// characters.
SegmentBlock HeadDropping(unsigned characters) {
  SegmentBlock head;
  head.style.has = bn::epub::kBlockBreaking;
  head.style.breaking = static_cast<std::uint16_t>(characters << bn::epub::kBreakDroppedShift);
  return head;
}

TEST(CapitalGatherer, GathersNothingOfABlockWhoseRecordDeclaresNoCapital) {
  CapitalGatherer gatherer;
  gatherer.Begin(HeadDropping(0));
  EXPECT_FALSE(gatherer.Gathering());
  std::string_view text = "Then";
  gatherer.Take(text);
  EXPECT_EQ(text, "Then");
  EXPECT_TRUE(gatherer.Letters().letters.empty());
}

TEST(CapitalGatherer, GathersAsManyCharactersAsTheRecordDeclaresWithTheirContinuationBytes) {
  CapitalGatherer gatherer;
  gatherer.Begin(HeadDropping(2));
  EXPECT_TRUE(gatherer.Gathering());
  EXPECT_FALSE(gatherer.Started());
  // An opening quotation mark, in a separate text item, and a T.
  std::string_view text = "\xE2\x80\x9C";
  gatherer.Take(text);
  EXPECT_TRUE(text.empty());
  EXPECT_TRUE(gatherer.Gathering());
  EXPECT_TRUE(gatherer.Started());
  text = "Tom";
  gatherer.Take(text);
  EXPECT_EQ(text, "om");
  EXPECT_FALSE(gatherer.Gathering());
  EXPECT_EQ(gatherer.Letters().letters, "\xE2\x80\x9CT");
  // Begin() removes the letters of the previous block.
  gatherer.Begin(HeadDropping(1));
  EXPECT_TRUE(gatherer.Letters().letters.empty());
}

TEST(CapitalGatherer, FinishesACharacterSplitBetweenTextItems) {
  // A mathematical bold capital T, split at each of its three byte boundaries.
  constexpr std::string_view kWord = "\xF0\x9D\x90\x93om";
  for (std::size_t split = 1; split < 4; ++split) {
    CapitalGatherer gatherer;
    gatherer.Begin(HeadDropping(1));
    std::string_view text = kWord.substr(0, split);
    gatherer.Take(text);
    EXPECT_TRUE(text.empty());
    EXPECT_TRUE(gatherer.Gathering());
    EXPECT_FALSE(gatherer.TakesPicture());
    text = kWord.substr(split);
    gatherer.Take(text);
    EXPECT_FALSE(gatherer.Gathering());
    EXPECT_EQ(gatherer.Letters().letters, kWord.substr(0, 4));
    EXPECT_EQ(text, "om");
  }
}

TEST(CapitalGatherer, EndsWhereACharacterHasFewerBytesThanItsFirstByteDeclares) {
  CapitalGatherer gatherer;
  gatherer.Begin(HeadDropping(1));
  std::string_view text = "\xE2\x80T";
  gatherer.Take(text);
  EXPECT_FALSE(gatherer.Gathering());
  EXPECT_EQ(gatherer.Letters().letters, "\xE2\x80");
  EXPECT_EQ(text, "T");
}

TEST(CapitalGatherer, RecordsTheStyleTheCapitalStandsUnderAndEndsOnRequest) {
  CapitalGatherer gatherer;
  gatherer.Begin(HeadDropping(3));
  RunStyle run;
  run.size = 3000;
  gatherer.Under(run);
  std::string_view text = "A";
  gatherer.Take(text);
  EXPECT_TRUE(gatherer.Gathering());
  gatherer.End();
  EXPECT_FALSE(gatherer.Gathering());
  EXPECT_EQ(gatherer.Letters().letters, "A");
  EXPECT_EQ(gatherer.Letters().run, run);
  text = "nd";
  gatherer.Take(text);
  EXPECT_EQ(text, "nd");
}

TEST(CapitalGatherer, TakesAPictureOnlyBeforeTheCapitalsFirstCharacter) {
  CapitalGatherer gatherer;
  // In a block without a drop cap, a picture is never the capital.
  gatherer.Begin(HeadDropping(0));
  EXPECT_FALSE(gatherer.TakesPicture());
  // A picture after a style item can be the capital.
  gatherer.Begin(HeadDropping(2));
  gatherer.Under(RunStyle{});
  EXPECT_TRUE(gatherer.TakesPicture());
  // A picture after the first character is not the capital.
  std::string_view text = "A";
  gatherer.Take(text);
  EXPECT_TRUE(gatherer.Gathering());
  EXPECT_FALSE(gatherer.TakesPicture());
  // A picture after the end of the capital is not part of it.
  gatherer.Begin(HeadDropping(1));
  gatherer.End();
  EXPECT_FALSE(gatherer.TakesPicture());
}

}  // namespace
