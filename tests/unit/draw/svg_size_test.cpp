#include "draw/svg_size.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <string_view>

#include "draw/fixed.h"
#include "draw/svg_tags.h"
#include "draw/svg_values.h"

namespace {

using bn::draw::Fixed;
using bn::draw::SvgBox;
using bn::draw::SvgSizeReader;
using bn::draw::SvgTagReader;
using bn::draw::SvgTagToken;
using bn::draw::SvgUnit;

constexpr Fixed Pixels(int whole) { return whole * bn::draw::kFixedOne; }

// Reads the size of `file` in pieces of `piece` bytes.
SvgSizeReader Read(std::string_view file, std::size_t piece = 4096) {
  SvgTagReader tags;
  SvgSizeReader size;
  while (!file.empty()) {
    SvgTagToken token;
    const std::size_t taken = tags.Next(file.substr(0, piece), token);
    size.Take(token);
    file.remove_prefix(taken);
  }
  return size;
}

// Returns the size as "WIDTHxHEIGHT" in whole pixels, or the reason that the
// size is not known.
std::string Natural(const SvgSizeReader& reader) {
  if (!reader.Size().known) {
    return reader.NotSvg() ? "not a drawing" : "not known";
  }
  Fixed width = 0;
  Fixed height = 0;
  reader.Size().Natural(width, height);
  return std::to_string(width / bn::draw::kFixedOne) + "x" + std::to_string(height / bn::draw::kFixedOne);
}

TEST(SvgSize, ReadsTheFirstTagsWidthHeightAndViewBoxHoweverTheFileIsCut) {
  const std::string_view file =
      "<?xml version='1.0'?><!-- <svg width='1'> --><svg id='width' width=' 3&#48;px ' x='7' height=\"50%\" "
      "viewBox='1 2 30 20'>";
  for (const std::size_t piece : {1U, 2U, 7U, 4096U}) {
    SCOPED_TRACE(piece);
    const SvgSizeReader reader = Read(file, piece);
    EXPECT_TRUE(reader.Size().known);
    EXPECT_TRUE(reader.Size().hasWidth);
    EXPECT_EQ(reader.Size().width.value, 30 * bn::draw::kNumberOne);
    EXPECT_EQ(reader.Size().width.unit, SvgUnit::kPx);
    EXPECT_TRUE(reader.Size().hasHeight);
    EXPECT_EQ(reader.Size().height.unit, SvgUnit::kPercent);
    EXPECT_TRUE(reader.Size().hasBox);
    EXPECT_EQ(reader.Size().box, (SvgBox{.x = Pixels(1), .y = Pixels(2), .width = Pixels(30), .height = Pixels(20)}));
    EXPECT_FALSE(reader.BadValue());
    EXPECT_FALSE(reader.Clamped());
    EXPECT_EQ(Natural(reader), "30x20");
  }
  EXPECT_EQ(Natural(Read("<svg/>")), "300x150") << "a drawing that specifies no size";
}

TEST(SvgSize, KnowsNoSizeUntilTheFirstTagEnds) {
  EXPECT_EQ(Natural(Read("<svg width='5' height='6'")), "not known");
  EXPECT_EQ(Natural(Read("<svg width='5' height='6'<")), "not known");
  EXPECT_EQ(Natural(Read("<!-- a comment --> text")), "not known");
  EXPECT_EQ(Natural(Read("<svg width='5' height='6'>")), "5x6");
  EXPECT_EQ(Natural(Read("<svg:svg width='5' height='6'/>")), "5x6") << "with the prefix that some files use";
}

TEST(SvgSize, IgnoresWhatFollowsTheFirstTag) {
  EXPECT_EQ(Natural(Read("<svg width='5' height='6'><svg width='7' height='x' viewBox='0'/></svg>")), "5x6");
  EXPECT_EQ(Natural(Read("<svg width='5' height='6'/><svg width='7'/>")), "5x6");
  EXPECT_FALSE(Read("<svg width='5' height='6'><rect width='q'/>").BadValue());
  // The first element must be an `svg`, and XML distinguishes the cases.
  EXPECT_EQ(Natural(Read("<html width='5' height='6'><svg width='7' height='8'/></html>")), "not a drawing");
  EXPECT_EQ(Natural(Read("<SVG width='5' height='6'/>")), "not a drawing");
}

TEST(SvgSize, GivesADrawingBothSidesHoweverFlatOrNarrowItsViewBoxIs) {
  Fixed width = 0;
  Fixed height = 0;
  // 1/9999 of a pixel rounds to zero in a Fixed.
  Read("<svg width='1' viewBox='0 0 9999 1'/>").Size().Natural(width, height);
  EXPECT_EQ(width, Pixels(1));
  EXPECT_EQ(height, 1);
  Read("<svg height='1' viewBox='0 0 1 9999'/>").Size().Natural(width, height);
  EXPECT_EQ(width, 1);
  EXPECT_EQ(height, Pixels(1));
}

TEST(SvgSize, KeepsTheLastValidValueAndReportsTheOthers) {
  const auto size = [](std::string_view attributes) { return Read("<svg " + std::string(attributes) + "/>"); };
  EXPECT_EQ(Natural(size("width='5' height='6' width='7'")), "7x6");
  const SvgSizeReader worse = size("width='5' width='seven' viewBox='0 0 1 2' viewBox='0 0 9'");
  EXPECT_EQ(Natural(worse), "5x10");
  EXPECT_TRUE(worse.BadValue());
  // A value of the longest length, and a value that is one byte longer.
  const std::string spaces(SvgSizeReader::kLongestValue - 1, ' ');
  EXPECT_EQ(Natural(size("height='6' width='" + spaces + "5'")), "5x6");
  const SvgSizeReader tooLong = size("height='6' width='" + spaces + "50' viewBox='0 0 3 2'");
  EXPECT_EQ(Natural(tooLong), "9x6");
  EXPECT_TRUE(tooLong.BadValue());
  // A value that is too long does not affect the next value.
  EXPECT_EQ(Natural(size("width='" + spaces + "50' height='6' width='8'")), "8x6");
  const SvgSizeReader large = size("viewBox='0 0 9e99 1'");
  EXPECT_TRUE(large.Clamped());
  EXPECT_FALSE(large.BadValue());
}

}  // namespace
