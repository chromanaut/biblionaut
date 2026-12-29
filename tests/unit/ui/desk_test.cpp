#include "ui/desk.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "core/byte_map.h"
#include "desk_fixture.h"
#include "draw/font.h"
#include "font_image.h"
#include "stream_fakes.h"
#include "ui/glyph_panel.h"

namespace {

using bn::test::DeskFixture;
using bn::ui::Desk;
using bn::ui::GlyphPanel;

// The lines of text that the fixture's stream carried.
std::vector<std::string> Lines(const DeskFixture& fixture) {
  std::vector<std::string> lines;
  for (const bn::test::StreamItem& item : bn::test::ParseStream(fixture.sink.received)) {
    if (item.isFrame && item.type == bn::core::FrameType::kText) {
      lines.push_back(item.Text());
    }
  }
  return lines;
}

TEST(Desk, OpensTheFontsAndStartsThePanelSoThatAScreenCanDraw) {
  DeskFixture fixture;
  bn::core::MemoryByteMap map(fixture.image);
  Desk desk(fixture.planes, fixture.clock, map);
  ASSERT_TRUE(desk.Start(fixture.stream, "shelf"));
  EXPECT_TRUE(Lines(fixture).empty());
  EXPECT_GT(desk.fonts.Faces(), 0u);

  ASSERT_TRUE(desk.ChooseFaces(8));
  desk.drawer.DrawNote("a note", "some text", desk.panel, 8);
  EXPECT_FALSE(desk.panel.Glyphs().empty());
  desk.panel.Show(GlyphPanel::Change::kAnew);
  bool shown = false;
  for (int turn = 0; turn < 1000 && !shown; ++turn) {
    fixture.display.busy = false;
    shown = desk.panel.Tick(fixture.clock.NowUs() + 20'000, false) == GlyphPanel::Turn::kShown;
  }
  EXPECT_TRUE(shown);
}

TEST(Desk, ChoosesTheSansForAScreenWhereTheImageHasNoSerif) {
  for (const std::uint8_t only : {bn::test::kSerif, bn::test::kSans, bn::test::kMono}) {
    DeskFixture fixture;
    std::vector<bn::test::ImageFace> faces = bn::test::TestFaces();
    std::erase_if(faces, [only](const bn::test::ImageFace& face) {
      return face.role != only && face.role != bn::test::kFallback;
    });
    fixture.image = bn::test::FontImageBytes(faces);
    bn::core::MemoryByteMap map(fixture.image);
    Desk desk(fixture.planes, fixture.clock, map);
    ASSERT_TRUE(desk.Start(fixture.stream, "shelf"));
    EXPECT_EQ(desk.ChooseFaces(8), only != bn::test::kMono);
    if (only != bn::test::kMono) {
      EXPECT_EQ(desk.setting.Family().kind,
                only == bn::test::kSerif ? bn::draw::FaceRole::kSerif : bn::draw::FaceRole::kSans);
    }
  }
}

TEST(Desk, LogsWhyItDidNotStartInTheNameOfTheScreenThatStartedIt) {
  DeskFixture bad;
  const std::vector<std::uint8_t> none(64, 0);
  bn::core::MemoryByteMap noFonts(none);
  Desk fontless(bad.planes, bad.clock, noFonts);
  EXPECT_FALSE(fontless.Start(bad.stream, "shelf"));
  ASSERT_EQ(Lines(bad).size(), 1u);
  EXPECT_TRUE(Lines(bad)[0].starts_with("shelf: the fonts image is not valid (")) << Lines(bad)[0];
  EXPECT_TRUE(bad.display.calls.empty()) << "the desk starts the panel only with fonts to draw in";

  DeskFixture absent;
  absent.display.present = false;
  bn::core::MemoryByteMap map(absent.image);
  Desk panelless(absent.planes, absent.clock, map);
  EXPECT_FALSE(panelless.Start(absent.stream, "shelf"));
  EXPECT_EQ(Lines(absent), std::vector<std::string>{"shelf: the panel did not start, or the viewer cannot allocate the "
                                                    "memory for a page"});
}

}  // namespace
