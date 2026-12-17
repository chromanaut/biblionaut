#include "reader/desk.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "core/byte_map.h"
#include "draw/font.h"
#include "layout/reading_choices.h"
#include "reader/glyph_panel.h"
#include "stream_fakes.h"
#include "viewer_fixture.h"

namespace {

using bn::reader::Desk;
using bn::reader::GlyphPanel;
using bn::test::viewer::Fixture;

// The lines of text that the fixture's stream carried.
std::vector<std::string> Lines(const Fixture& fixture) {
  std::vector<std::string> lines;
  for (const bn::test::StreamItem& item : bn::test::ParseStream(fixture.sink.received)) {
    if (item.isFrame && item.type == bn::core::FrameType::kText) {
      lines.push_back(item.Text());
    }
  }
  return lines;
}

TEST(Desk, OpensTheFontsAndStartsThePanelSoThatAScreenCanDraw) {
  Fixture fixture;
  bn::core::MemoryByteMap map(fixture.image);
  Desk desk(fixture.planes, fixture.clock, map);
  ASSERT_TRUE(desk.Start(fixture.stream, "shelf"));
  EXPECT_TRUE(Lines(fixture).empty());
  EXPECT_GT(desk.fonts.Faces(), 0u);

  bn::layout::ReadingChoices choices;
  choices.kind = bn::draw::FaceRole::kSerif;
  choices.pageWidth = static_cast<std::uint16_t>(desk.panel.PageWidth());
  choices.pageHeight = static_cast<std::uint16_t>(desk.panel.PageHeight());
  ASSERT_TRUE(desk.setting.Choose(choices));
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

TEST(Desk, LogsWhyItDidNotStartInTheNameOfTheScreenThatStartedIt) {
  Fixture bad;
  const std::vector<std::uint8_t> none(64, 0);
  bn::core::MemoryByteMap noFonts(none);
  Desk fontless(bad.planes, bad.clock, noFonts);
  EXPECT_FALSE(fontless.Start(bad.stream, "shelf"));
  ASSERT_EQ(Lines(bad).size(), 1u);
  EXPECT_TRUE(Lines(bad)[0].starts_with("shelf: the fonts image is not valid (")) << Lines(bad)[0];
  EXPECT_TRUE(bad.display.calls.empty()) << "the desk starts the panel only with fonts to draw in";

  Fixture absent;
  absent.display.present = false;
  bn::core::MemoryByteMap map(absent.image);
  Desk panelless(absent.planes, absent.clock, map);
  EXPECT_FALSE(panelless.Start(absent.stream, "shelf"));
  EXPECT_EQ(Lines(absent), std::vector<std::string>{"shelf: the panel did not start, or the viewer cannot allocate the "
                                                    "memory for a page"});
}

}  // namespace
