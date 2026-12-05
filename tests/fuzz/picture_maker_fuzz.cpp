// The fuzz target for the picture maker (draw/picture_maker.h).
//
// What it is given:
//
//   byte 0          bit 0: the file is read as a JPEG, else as a PNG,
//                   unless byte 5 says it is a GIF
//                   bits 1 to 3: the levels, 2, 3, 4, 5, 8, 16, 255 or 256
//                   bits 4 to 7: the most bytes the source gives at a call,
//                   one more than this, or all it is asked for if 15
//   bytes 1 and 2   the width it is made, and 3 and 4 its height: each a
//                   number of 16 bits, the low byte first, 0 as it is and
//                   anything else brought into 1 to 96
//   byte 5          the room for its rows as they are read: 16 KB, 4 KB,
//                   512 bytes or nothing, by its low two bits; and bit 2:
//                   the file is read as a GIF
//   the rest        the file
//
// The file is the book's and the size is what layout asks for. What has to
// hold, whatever they are:
//
//   - reading the header ends, and a header that is known says a picture
//     of some size;
//   - a picture that cannot be made is refused, and gives no row;
//   - a step takes no more from its source than MostInputPerStep(), and
//     gives one row at the most;
//   - the rows come in order, each as wide as the picture made and no more
//     of them than it is high, each pixel the gray of one of the levels;
//   - a picture finished has every row, and its status is that all went
//     well.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <span>
#include <vector>

#include "core/picture_size.h"
#include "draw/dither.h"
#include "draw/picture_maker.h"
#include "draw/png.h"
#include "draw/row_sink.h"
#include "draw/scale.h"
#include "fuzz_support.h"

namespace {

using bn::draw::PictureMaker;
using bn::draw::PictureMakeStatus;

constexpr std::uint32_t kWidest = 96;
// The most steps of making a picture that are taken: a file of a few KB
// can say it is a picture of millions of rows, which its reader goes
// through quickly but not in the milliseconds an input has.
constexpr std::size_t kMostSteps = 200000;
// And the most pixels the steps of making it go through, a step counted as
// a row as wide as the picture read or the one made, whichever is wider:
// a GIF of a few hundred bytes can say its screen is thousands of pixels
// wide and tens of thousands high, every row of which its reader gives,
// white about the image, for no input at all.
constexpr std::size_t kMostPixels = 4000000;

std::uint32_t Side(std::uint32_t number) { return number == 0 ? 0 : 1 + (number % kWidest); }

class Rows final : public bn::draw::RowSink {
 public:
  void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override {
    BN_FUZZ_CHECK(y == count, "a row was given out of its order");
    BN_FUZZ_CHECK(gray.size() == width, "a row is not as wide as the picture made");
    BN_FUZZ_CHECK(count < height, "more rows were given than the picture is high");
    for (const std::uint8_t pixel : gray) {
      grays.insert(pixel);
    }
    ++count;
    ++sinceStep;
  }

  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t count = 0;
  std::uint32_t sinceStep = 0;
  std::set<std::uint8_t> grays;
};

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const std::uint32_t choices = input.Byte();
  const bool jpeg = (choices & 1U) != 0;
  constexpr std::uint32_t kLevels[] = {2, 3, 4, 5, 8, 16, 255, 256};
  const std::uint32_t levels = kLevels[(choices >> 1U) & 7U];
  const std::size_t pieceChoice = choices >> 4U;
  const std::uint32_t width = Side(input.Number16());
  const std::uint32_t height = Side(input.Number16());
  constexpr std::size_t kRooms[] = {16384, 4096, 512, 0};
  const std::uint32_t roomChoice = input.Byte();
  const std::size_t room = kRooms[roomChoice & 3U];
  const bool gif = (roomChoice & 4U) != 0;
  const std::span<const std::uint8_t> file = input.Rest();
  const std::size_t piece = pieceChoice == 15 ? file.size() + 1 : pieceChoice + 1;

  std::vector<std::uint8_t> window(bn::draw::PngReader::kWindowBytes);
  std::vector<std::uint8_t> rowMemory(room);
  std::vector<std::uint32_t> sums(bn::draw::Scaler::SumsFor(kWidest));
  std::vector<std::uint8_t> scaled(kWidest);
  std::vector<std::uint8_t> row(kWidest);
  std::vector<std::int16_t> errors(bn::draw::Ditherer::ErrorsFor(kWidest));
  const PictureMaker::Memory memory{
      .window = window, .rows = rowMemory, .sums = sums, .scaled = scaled, .row = row, .errors = errors};
  // It is large: off the stack.
  const auto maker = std::make_unique<PictureMaker>(memory, nullptr);
  const bn::core::PictureKind kind = gif    ? bn::core::PictureKind::kGif
                                     : jpeg ? bn::core::PictureKind::kJpeg
                                            : bn::core::PictureKind::kPng;

  bn::fuzz::PiecewiseSource header(file, piece);
  maker->BeginHeader(header, kind);
  std::size_t steps = 0;
  bool more = true;
  while (more && steps < kMostSteps) {
    const std::size_t before = header.Taken();
    more = maker->Step();
    ++steps;
    BN_FUZZ_CHECK(header.Taken() - before <= PictureMaker::MostInputPerStep(),
                  "a step of reading the header took more than its bound");
  }
  BN_FUZZ_CHECK(!more, "reading the header did not end");
  if (maker->HeaderKnown()) {
    BN_FUZZ_CHECK(maker->Width() > 0 && maker->Height() > 0, "a header known says a picture of no size");
  } else {
    BN_FUZZ_CHECK(maker->Status() != PictureMakeStatus::kOk, "a header not known, and all was well");
  }

  Rows rows;
  rows.width = width;
  rows.height = height;
  bn::fuzz::PiecewiseSource source(file, piece);
  if (!maker->Make(source, width, height, levels, rows)) {
    BN_FUZZ_CHECK(maker->Status() != PictureMakeStatus::kOk, "a picture was refused, and all was well");
    BN_FUZZ_CHECK(!maker->Step(), "a picture refused has more to do");
    BN_FUZZ_CHECK(rows.count == 0, "a picture refused gave rows");
    return 0;
  }
  BN_FUZZ_CHECK(maker->Status() == PictureMakeStatus::kOk, "a picture begun is not well");
  BN_FUZZ_CHECK(width > 0 && height > 0 && width <= kWidest && levels >= 2 && levels <= 256,
                "a picture was begun of a size or levels that cannot be made");
  more = true;
  steps = 0;
  const std::size_t pixelsPerStep = std::max<std::size_t>(maker->ReadWidth(), width);
  const std::size_t mostSteps = std::min(kMostSteps, kMostPixels / pixelsPerStep);
  while (more && steps < mostSteps) {
    const std::size_t before = source.Taken();
    rows.sinceStep = 0;
    more = maker->Step();
    ++steps;
    BN_FUZZ_CHECK(source.Taken() - before <= PictureMaker::MostInputPerStep(), "a step took more than its bound");
    BN_FUZZ_CHECK(rows.sinceStep <= 1, "a step gave more than one row");
  }
  BN_FUZZ_CHECK(rows.count == maker->RowsMade(), "the rows given are not as many as it says");
  BN_FUZZ_CHECK(rows.grays.size() <= levels, "a pixel is not the gray of one of the levels");
  if (!more) {
    BN_FUZZ_CHECK(!maker->Finished() || (rows.count == height && maker->Status() == PictureMakeStatus::kOk),
                  "a picture finished without all its rows");
    BN_FUZZ_CHECK(maker->Finished() || maker->Status() != PictureMakeStatus::kOk,
                  "a picture not finished, and all was well");
  }
  return 0;
}
