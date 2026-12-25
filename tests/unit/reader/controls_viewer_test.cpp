#include "reader/controls_viewer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/byte_map.h"
#include "display_fakes.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::core::Button;
using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::reader::ControlsViewer;
using bn::test::FakeDisplay;
using State = ControlsViewer::State;

// A clock that advances a little each time code reads it.
class SteppingClock final : public bn::core::Clock {
 public:
  std::uint64_t NowUs() noexcept override {
    now += 10;
    return now;
  }
  std::uint64_t now = 0;
};

// A face of `role` at one size, plain and bold: each printable character a
// block of ink, and a space.
constexpr std::uint16_t kFaceSize = 30;
std::vector<bn::test::ImageFace> Faces(std::uint8_t role) {
  std::vector<bn::test::ImageFace> faces;
  for (const std::uint8_t style : {std::uint8_t{0}, bn::draw::kBold}) {
    bn::test::ImageFace face = bn::test::EmptyFace(role, style, kFaceSize);
    for (std::uint32_t letter = '!'; letter <= '~'; ++letter) {
      face.glyphs[letter] = bn::test::Block(60, 12, 18, 3);
    }
    face.glyphs[' '] = bn::test::Blank(kFaceSize);
    faces.push_back(face);
  }
  return faces;
}

// The viewer on a square panel, 600 pixels a side, so that the page is 600 by
// 600 whichever way the panel is turned.
struct Fixture {
  static constexpr std::int32_t kSide = 600;

  explicit Fixture(std::uint8_t role = 0, bool buttonRow = false)
      : image(bn::test::FontImageBytes(Faces(role))), map(image) {
    display.present = true;
    display.levels = 4;
    display.Resize({.width = kSide, .height = kSide});
    viewer = std::make_unique<ControlsViewer>(planes, clock, stream, map);
    viewer->UseButtonRow(buttonRow);
    viewer->Start();
  }

  // Runs turns of the loop until the viewer requests nothing more of the panel
  // and no work is waiting; the panel finishes each request at once.
  void Settle() {
    int quiet = 0;
    for (int turn = 0; turn < 200000; ++turn) {
      display.busy = false;
      const std::size_t calls = display.calls.size();
      viewer->Tick();
      if (viewer->CurrentState() != State::kReady) {
        return;
      }
      quiet = display.calls.size() == calls && !display.busy && !viewer->WorkWaiting() ? quiet + 1 : 0;
      if (quiet > 5) {
        return;
      }
    }
    ADD_FAILURE() << "never settled";
  }
  void Press(Button button) {
    viewer->OnInput(InputEvent{.timeUs = clock.now, .button = button, .kind = InputEventKind::kPress});
    viewer->OnInput(InputEvent{.timeUs = clock.now, .button = button, .kind = InputEventKind::kRelease});
  }
  // A finger's event at `x` across and `y` down, in the page's pixels.
  void Finger(InputEventKind kind, std::int32_t x, std::int32_t y) {
    viewer->OnInput(InputEvent{.timeUs = clock.now,
                               .button = Button::kConfirm,
                               .kind = kind,
                               .across = static_cast<std::uint16_t>((x * 1000) / kSide),
                               .down = static_cast<std::uint16_t>((y * 1000) / kSide)});
  }
  // The middle of slider `index`'s row, down the page.
  std::int32_t RowMiddle(std::size_t index) const {
    const bn::reader::PartSpots::Row& row = viewer->Spots().rows[index];
    return (row.top + row.bottom) / 2;
  }

  std::vector<std::string> LinesThatBegin(const std::string& with) const {
    std::vector<std::string> lines;
    for (const bn::test::StreamItem& item : bn::test::ParseStream(sink.received)) {
      if (item.isFrame && item.type == bn::core::FrameType::kText && item.Text().rfind(with, 0) == 0) {
        lines.push_back(item.Text());
      }
    }
    return lines;
  }
  // The pages shown, each as far as its values: "Light 50, Warmth 5".
  std::vector<std::string> PagesShown() const {
    std::vector<std::string> pages;
    for (const std::string& line : LinesThatBegin("controls: page shown, ")) {
      const std::string values = line.substr(std::string("controls: page shown, ").size());
      pages.push_back(values.substr(0, values.find(':')));
    }
    return pages;
  }
  std::size_t Refreshes() const {
    std::size_t count = 0;
    for (const FakeDisplay::Call& call : display.calls) {
      count += call.op == FakeDisplay::Op::kRefresh ? 1 : 0;
    }
    return count;
  }

  std::vector<std::uint8_t> image;
  bn::core::MemoryByteMap map;
  SteppingClock clock;
  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  FakeDisplay display;
  bn::hw::PlanePanel planes{display, clock};
  std::unique_ptr<ControlsViewer> viewer;
};

TEST(ControlsViewer, LogsAButtonAtOnceAndDrawsItsChangeOnlyOnceTheFingerHoldingASliderLifts) {
  Fixture fixture;
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->CurrentState(), State::kReady);
  ASSERT_EQ(fixture.PagesShown(), (std::vector<std::string>{"Light 50, Warmth 5"}));
  // A finger holds Light where its value already is, halfway along its track.
  const bn::reader::PartSpots::Row& light = fixture.viewer->Spots().rows[0];
  const std::int32_t middle = (light.from + light.to) / 2;
  fixture.Finger(InputEventKind::kTouch, middle, fixture.RowMiddle(0));
  ASSERT_EQ(fixture.viewer->Sliders()[0].value, 50);
  // Meanwhile, Down marks Warmth and Left lowers it: the viewer logs it at
  // once, and draws no page while the finger holds Light.
  fixture.Press(Button::kDown);
  fixture.Press(Button::kLeft);
  EXPECT_EQ(fixture.LinesThatBegin("controls: Warmth set to "),
            (std::vector<std::string>{"controls: Warmth set to 4 by a button"}));
  fixture.Finger(InputEventKind::kTouchMove, light.to, fixture.RowMiddle(0));
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Sliders()[0].value, 100);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // The lift draws one page, with both changes.
  fixture.Finger(InputEventKind::kTouchLift, light.to, fixture.RowMiddle(0));
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("controls: Light set to "),
            (std::vector<std::string>{"controls: Light set to 100 by a finger"}));
  EXPECT_EQ(fixture.PagesShown(), (std::vector<std::string>{"Light 50, Warmth 5", "Light 100, Warmth 4"}));
}

TEST(ControlsViewer, AbandonsAPageWhoseRefreshHasNotBegunForOneWithTheNewerValues) {
  Fixture fixture;
  fixture.Settle();
  const std::size_t refreshes = fixture.Refreshes();
  // Right raises Light, and the viewer begins drawing the page; before the
  // panel has begun its refresh, Right raises Light again.
  fixture.Press(Button::kRight);
  fixture.display.busy = false;
  fixture.viewer->Tick();
  ASSERT_EQ(fixture.Refreshes(), refreshes);
  fixture.Press(Button::kRight);
  fixture.Settle();
  // One page, with the newer value, and one refresh.
  EXPECT_EQ(fixture.PagesShown(), (std::vector<std::string>{"Light 50, Warmth 5", "Light 60, Warmth 5"}));
  EXPECT_EQ(fixture.Refreshes(), refreshes + 1);
  EXPECT_EQ(
      fixture.LinesThatBegin("controls: Light set to "),
      (std::vector<std::string>{"controls: Light set to 55 by a button", "controls: Light set to 60 by a button"}));
}

TEST(ControlsViewer, ChangesTheMarkedSliderWithConfirmOnADeviceWithoutARowOfButtons) {
  // A device such as the Metalio E-Ink 4 Plus has no Left or Right: Confirm
  // raises the marked slider, and from its most begins again at 0.
  Fixture without;
  without.Settle();
  without.Press(Button::kDown);
  for (int press = 0; press < 6; ++press) {
    without.Press(Button::kConfirm);
  }
  EXPECT_EQ(without.viewer->Sliders()[0].value, 50);
  EXPECT_EQ(without.viewer->Sliders()[1].value, 0);
  EXPECT_EQ(without.LinesThatBegin("controls: Warmth set to ").size(), 6U);
  // Where Left and Right are below the page, Confirm marks the next slider
  // and changes none.
  Fixture with(0, true);
  with.Settle();
  with.Press(Button::kConfirm);
  with.Press(Button::kRight);
  EXPECT_EQ(with.viewer->Sliders()[0].value, 50);
  EXPECT_EQ(with.viewer->Sliders()[1].value, 6);
}

TEST(ControlsViewer, PutsThePanelToSleepAndThenIgnoresPressesAndFingers) {
  Fixture fixture;
  fixture.Settle();
  fixture.viewer->Sleep();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_TRUE(fixture.viewer->Resting());
  EXPECT_EQ(fixture.display.calls.back().op, FakeDisplay::Op::kSleep);
  fixture.Press(Button::kRight);
  fixture.Finger(InputEventKind::kTouch, 0, fixture.RowMiddle(1));
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Sliders()[0].value, 50);
  EXPECT_EQ(fixture.viewer->Sliders()[1].value, 5);
  EXPECT_TRUE(fixture.LinesThatBegin("controls: Light set to ").empty());
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
}

TEST(ControlsViewer, SaysWhatTheButtonsDoOnADeviceWithARowOfThemBelowThePage) {
  // How far down the page its text goes.
  const auto lowest = [](const Fixture& fixture) {
    std::int32_t low = 0;
    for (const bn::reader::GlyphPanel::Placed& glyph : fixture.viewer->Glyphs()) {
      if (glyph.kind == bn::reader::GlyphPanel::Placed::Kind::kGlyph) {
        low = std::max<std::int32_t>(low, glyph.y);
      }
    }
    return low;
  };
  Fixture without;
  without.Settle();
  EXPECT_LT(lowest(without), without.viewer->Spots().rows[1].bottom);
  Fixture with(0, true);
  with.Settle();
  EXPECT_GT(lowest(with), Fixture::kSide - 60);
}

TEST(ControlsViewer, DrawsWithAnImageThatHasNoSerif) {
  Fixture fixture(1);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_EQ(fixture.PagesShown(), (std::vector<std::string>{"Light 50, Warmth 5"}));
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
}

}  // namespace
