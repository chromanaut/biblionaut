#pragma once

#include <cstdint>
#include <vector>

#include "core/clock.h"
#include "core/trace_stream.h"
#include "display_fakes.h"
#include "draw/font.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

// What the tests of the interface (tests/unit/ui) and of the book viewer
// (viewer_fixture.h) draw with: the faces of a fonts image written for the
// tests, a clock, and what a desk (ui/desk.h) needs of a device.

namespace bn::test {

// A clock that advances a little each time it is read, so that whatever a
// screen times takes some time.
class SteppingClock final : public core::Clock {
 public:
  std::uint64_t NowUs() noexcept override {
    now += step;
    return now;
  }
  std::uint64_t now = 0;
  std::uint64_t step = 10;
};

// The kinds and the style of the faces, as a fonts image numbers them.
inline constexpr std::uint8_t kSerif = 0;
inline constexpr std::uint8_t kSans = 1;
inline constexpr std::uint8_t kMono = 2;
inline constexpr std::uint8_t kFallback = 3;
inline constexpr std::uint8_t kRegular = 0;

// How wide and high a letter's picture is in a face. It is two fifths of the
// size wide, plus a pixel for each style in turn, and half the size high, plus
// a pixel in the sans and two in the monospace face. So a glyph on a page shows
// which face it belongs to.
inline int WidthIn(std::uint8_t style, int size) { return (size * 2 / 5) + style; }
inline int HeightIn(std::uint8_t role, int size) { return (size / 2) + role; }

// A face with the letters a to z, each advancing the pen half the size; a y
// three pixels taller than the rest; a space of a quarter of the size; a
// hyphen; an ascent of four fifths of the size, a descent of a quarter, and a
// line height of one and a fifth times the size. A face of the serif or the
// sans also has a small capital x, four pixels wider than its x, which advances
// the pen as far.
inline ImageFace TestFace(std::uint8_t role, std::uint8_t style, std::uint16_t size) {
  ImageFace face = EmptyFace(role, style, size);
  face.ascent = static_cast<std::int16_t>(size * 4 / 5);
  face.descent = static_cast<std::int16_t>(size / 4);
  face.lineHeight = static_cast<std::uint16_t>(size * 6 / 5);
  const auto width = static_cast<std::uint8_t>(WidthIn(style, size));
  const auto height = static_cast<std::uint8_t>(HeightIn(role, size));
  for (std::uint32_t letter = 'a'; letter <= 'z'; ++letter) {
    face.glyphs[letter] = Block(static_cast<std::uint16_t>(size * 2), width, height, 3);
  }
  face.glyphs['y'] = Block(static_cast<std::uint16_t>(size * 2), width, static_cast<std::uint8_t>(height + 3), 2);
  face.glyphs[' '] = Blank(size);
  face.glyphs['-'] = Block(size, 5, 2);
  if (role == kSerif || role == kSans) {
    face.glyphs[draw::kFirstSmallCapital + ('x' - 'a')] =
        Block(static_cast<std::uint16_t>(size * 2), static_cast<std::uint8_t>(width + 4), height, 3);
  }
  return face;
}

// The serif in its four styles, the sans, the monospace face and the
// fallback, each at 20 and 30.
inline std::vector<ImageFace> TestFaces() {
  std::vector<ImageFace> faces;
  for (const std::uint16_t size : {std::uint16_t{20}, std::uint16_t{30}}) {
    for (std::uint8_t style = 0; style < 4; ++style) {
      faces.push_back(TestFace(kSerif, style, size));
    }
    faces.push_back(TestFace(kSans, kRegular, size));
    faces.push_back(TestFace(kMono, kRegular, size));
    ImageFace fallback = EmptyFace(kFallback, kRegular, size);
    fallback.glyphs['#'] = Block(static_cast<std::uint16_t>(size * 2), 3, 3, 3);
    faces.push_back(fallback);
  }
  return faces;
}

// A device for a desk: a simulated panel of 240 by 400, a clock, a stream whose
// bytes the test can read, and the bytes of a fonts image of the faces above.
struct DeskFixture {
  DeskFixture() {
    display.present = true;
    display.levels = 4;
    display.Resize({.width = 240, .height = 400});
  }

  std::vector<std::uint8_t> image = FontImageBytes(TestFaces());
  TraceFixture<64> trace;
  FakeSink sink;
  core::TraceStream stream{trace.tracer, sink};
  SteppingClock clock;
  FakeDisplay display;
  hw::PlanePanel planes{display, clock};
};

}  // namespace bn::test
