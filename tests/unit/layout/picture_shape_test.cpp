#include "layout/picture_shape.h"

#include <gtest/gtest.h>

#include <array>

#include "epub/segment.h"

namespace {

using bn::epub::SegmentPicture;
using bn::layout::PictureShape;

TEST(PictureShape, IsKnownOnlyForAPictureWhoseSizeTheChapterRecords) {
  const SegmentPicture read{.number = 3, .width = 100, .height = 200, .sized = true};
  const PictureShape shape = PictureShape::Of(&read);
  EXPECT_TRUE(shape.Known());
  EXPECT_EQ(shape.across, 100U);
  EXPECT_EQ(shape.down, 200U);
  EXPECT_FALSE(PictureShape::Of(nullptr).Known());
  const std::array<SegmentPicture, 3> unknown = {{{.number = 0, .width = 100, .height = 200, .sized = false},
                                                  {.number = 0, .width = 0, .height = 200, .sized = true},
                                                  {.number = 0, .width = 100, .height = 0, .sized = true}}};
  for (const SegmentPicture& picture : unknown) {
    EXPECT_FALSE(PictureShape::Of(&picture).Known());
  }
}

TEST(PictureShape, KeepsThePicturesShapeToTheNearestPixelAndNeverMakesASideNothing) {
  const PictureShape shape{.across = 300, .down = 200};
  EXPECT_EQ(shape.WidthAt(200), 300);
  EXPECT_EQ(shape.HeightAt(300), 200);
  EXPECT_EQ(shape.WidthAt(100), 150);
  EXPECT_EQ(shape.HeightAt(100), 67);  // 66.67
  EXPECT_EQ(shape.WidthAt(1), 2);      // 1.5 rounds up.
  EXPECT_EQ(shape.HeightAt(2), 1);     // 1.33
  EXPECT_EQ(shape.HeightAt(1), 1);     // 0.67
  EXPECT_EQ(shape.WidthAt(0), 1);
  EXPECT_EQ(shape.HeightAt(0), 1);
  // The largest picture a chapter records, at the largest size a line has.
  const PictureShape large{.across = 65535, .down = 1};
  EXPECT_EQ(large.WidthAt(65535), 4294836225);
  EXPECT_EQ(large.HeightAt(65535), 1);
}

TEST(PictureShape, IsAsHighAsItsDocumentDeclaresWithinBothSidesWhereItDeclaresBoth) {
  const PictureShape shape{.across = 100, .down = 200};
  EXPECT_EQ(shape.HeightAsDeclared(0, 0), 200);
  EXPECT_EQ(shape.HeightAsDeclared(-5, -5), 200);
  EXPECT_EQ(shape.HeightAsDeclared(50, 0), 100);
  EXPECT_EQ(shape.HeightAsDeclared(0, 48), 48);
  // Both: the lower of its declared height and the height its width makes it.
  EXPECT_EQ(shape.HeightAsDeclared(50, 60), 60);
  EXPECT_EQ(shape.HeightAsDeclared(20, 60), 40);
  EXPECT_EQ(shape.HeightAsDeclared(50, 100), 100);
  // A width that would make it no pixel high makes it one.
  const PictureShape wide{.across = 1000, .down = 2};
  EXPECT_EQ(wide.HeightAsDeclared(10, 0), 1);
  EXPECT_EQ(wide.HeightAsDeclared(10, 30), 1);
}

}  // namespace
