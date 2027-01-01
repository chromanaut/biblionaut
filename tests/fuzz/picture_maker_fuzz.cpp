// The fuzz target for the picture maker (draw/picture_maker.h).
//
// The input:
//
//   byte 0         bit 0: the target reads the file as a JPEG if the bit is
//                  set, and otherwise as a PNG. Bit 2 of byte 5 overrides this
//                  bits 1 to 3: the number of gray levels: 2, 3, 4, 5, 8, 16,
//                  255, or 256
//                  bits 4 to 7: the most bytes that the source returns in each
//                  call: this number plus one, or no limit for 15
//   bytes 1 and 2  the width of the picture to make, low byte first. Side()
//                  keeps 0, and maps any other value to a side from 1 to
//                  kWidest
//   bytes 3 and 4  its height, in the same way
//   byte 5         bits 0 and 1: the room for the file's rows: 16 KB, 4 KB, 512
//                  bytes, or none
//                  bit 2: the target reads the file as a GIF
//                  bit 3: the maker reads the file from a ByteStore, not from a
//                  source
//                  bit 4: the maker dithers a picture of at least 8,192 pixels
//                  in jobs (core::CooperativeJobs)
//   the rest       the file
//
// The target checks that:
//
//   - reading the header ends, and a known header describes a picture of
//     nonzero width and height;
//   - the maker refuses a picture that it cannot make, and outputs no row of
//     it. It refuses a JPEG for lack of room only if the rows do not fit at an
//     eighth;
//   - a step reads at most MostInputPerStep() bytes from its source or
//     MostFilePerStep() bytes from its file, and outputs at most one row;
//   - WantsFile() returns true only for a JPEG;
//   - the rows arrive in order, each as wide as the picture, and never more of
//     them than its height;
//   - the rows have no more different grays than the picture has levels;
//   - a finished picture has every row and the status kOk, and an unfinished
//     one has another status;
//   - the maker begins no picture whose header specifies more than
//     PictureMaker::kMostPixels pixels or PictureMaker::kMostRows rows;
//   - the maker outputs no row of a GIF whose first image has more than
//     PictureMaker::kMostPixels pixels to decode.
//
// kMostSteps, kMostPixels, and kMostImagePixels limit the work for each input.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <set>
#include <span>
#include <vector>

#include "core/byte_source.h"
#include "core/cooperative_jobs.h"
#include "core/picture_size.h"
#include "draw/dither.h"
#include "draw/gif.h"
#include "draw/jpeg.h"
#include "draw/picture_maker.h"
#include "draw/png.h"
#include "draw/row_sink.h"
#include "draw/scale.h"
#include "fuzz_support.h"

namespace {

using bn::draw::PictureMaker;
using bn::draw::PictureMakeStatus;

constexpr std::uint32_t kWidest = 96;
// The most steps that the target runs to make a picture. A file of a few KB can
// declare millions of rows, which take longer than the few milliseconds that an
// input may take.
constexpr std::size_t kMostSteps = 200000;
// The most pixels that those steps may process. The target counts each step as
// a row as wide as the file's picture or the picture made, whichever is wider.
// A GIF of a few hundred bytes can declare a screen thousands of pixels wide
// and tens of thousands high, and the GIF reader outputs every white row around
// the image without reading any input.
constexpr std::size_t kMostPixels = 4000000;
// A GIF's image can also be far wider than its screen. The GIF reader decodes
// all of each of the image's rows, and a decoded pixel costs far more than a
// white one. If an image has more pixels than this, the target runs only as
// many steps as the GIF reader needs to decode this many.
constexpr std::size_t kMostImagePixels = 500000;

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

// Returns the pixels that the GIF reader decodes for the first image of `file`.
// It reads the file with a separate reader, only as far as the image's
// descriptor. That takes few steps, because each step before the descriptor
// reads some of the file.
std::uint64_t GifImagePixels(std::span<const std::uint8_t> file) {
  class NoRows final : public bn::draw::RowSink {
   public:
    void Row(std::uint32_t /*y*/, std::span<const std::uint8_t> /*gray*/) noexcept override {}
  };
  static std::vector<std::uint8_t> tables(bn::draw::GifReader::kTableBytes);
  static std::vector<std::uint8_t> row(65535);
  bn::draw::GifReader reader(tables, row);
  bn::core::MemoryByteSource source(file);
  NoRows sink;
  reader.Begin(source, &sink);
  while (!reader.ImageKnown() && reader.Step()) {
  }
  return reader.ImagePixels();
}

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
  const bool fromFile = (roomChoice & 8U) != 0;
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
  bn::core::CooperativeJobs executor;
  std::unique_ptr<bn::draw::DitherJobs> jobs;
  // The maker is too large for the stack.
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
    BN_FUZZ_CHECK(!maker->WantsFile() || kind == bn::core::PictureKind::kJpeg,
                  "the maker wants a file for a picture that is not a JPEG");
  } else {
    BN_FUZZ_CHECK(maker->Status() != PictureMakeStatus::kOk, "a header not known, and all was well");
  }

  Rows rows;
  rows.width = width;
  rows.height = height;
  bn::fuzz::PiecewiseSource source(file, piece);
  bn::fuzz::CountedStore store(file);
  const bool begun =
      fromFile ? maker->Make(store, width, height, levels, rows) : maker->Make(source, width, height, levels, rows);
  if (!begun) {
    BN_FUZZ_CHECK(maker->Status() != PictureMakeStatus::kOk, "a picture was refused, and all was well");
    BN_FUZZ_CHECK(!maker->Step(), "a picture refused has more to do");
    BN_FUZZ_CHECK(rows.count == 0, "a picture refused gave rows");
    // The maker may refuse a JPEG for lack of room only if the JPEG's rows do
    // not fit even at an eighth.
    if (kind == bn::core::PictureKind::kJpeg && maker->Status() == PictureMakeStatus::kNoRoom) {
      const auto reader = std::make_unique<bn::draw::JpegReader>(std::span<std::uint8_t>{});
      bn::core::MemoryByteSource again(file);
      BN_FUZZ_CHECK(reader->Read(again, nullptr) == bn::draw::JpegStatus::kOk, "a header known does not read again");
      BN_FUZZ_CHECK(
          bn::draw::JpegReader::RowBytesFor(reader->Header(), bn::draw::JpegReduction::kEighth) > rowMemory.size(),
          "a JPEG was refused whose rows fit at an eighth");
    }
    return 0;
  }
  if ((roomChoice & 16U) != 0 && width * height >= 8192) {
    jobs = std::make_unique<bn::draw::DitherJobs>(executor);
    maker->UseJobs(*jobs);
  }
  BN_FUZZ_CHECK(maker->Status() == PictureMakeStatus::kOk, "a picture begun is not well");
  BN_FUZZ_CHECK(std::uint64_t{maker->Width()} * maker->Height() <= PictureMaker::kMostPixels &&
                    maker->Height() <= PictureMaker::kMostRows,
                "a picture was begun whose header specifies more pixels or rows than the most");
  BN_FUZZ_CHECK(width > 0 && height > 0 && width <= kWidest && levels >= 2 && levels <= 256,
                "a picture was begun of a size or levels that cannot be made");
  more = true;
  steps = 0;
  const std::uint64_t imagePixels = gif ? GifImagePixels(file) : 0;
  const std::size_t pixelsPerStep = std::max<std::size_t>(maker->ReadWidth(), width);
  std::size_t mostSteps = std::min(kMostSteps, kMostPixels / pixelsPerStep);
  if (imagePixels > kMostImagePixels) {
    mostSteps = std::min(mostSteps, kMostImagePixels / bn::draw::GifReader::kPixelsPerStep);
  }
  while (more && steps < mostSteps) {
    const std::size_t before = source.Taken();
    const std::size_t readBefore = store.Taken();
    rows.sinceStep = 0;
    more = maker->Step();
    ++steps;
    BN_FUZZ_CHECK(source.Taken() - before <= PictureMaker::MostInputPerStep(), "a step took more than its bound");
    BN_FUZZ_CHECK(store.Taken() - readBefore <= PictureMaker::MostFilePerStep(),
                  "a step read more from its file than its bound");
    BN_FUZZ_CHECK(!more || !maker->Finished(), "the maker reported a finished picture with work still pending");
    BN_FUZZ_CHECK(rows.sinceStep <= 1, "a step gave more than one row");
  }
  BN_FUZZ_CHECK(rows.count == maker->RowsMade(), "the rows given are not as many as it says");
  // If a GIF's image has too many pixels to decode, the maker learns this from
  // the image's descriptor, before any row.
  BN_FUZZ_CHECK(maker->Status() != PictureMakeStatus::kTooLarge || rows.count == 0, "a picture too large gave rows");
  BN_FUZZ_CHECK(imagePixels <= PictureMaker::kMostPixels || rows.count == 0,
                "a GIF gave rows whose image has more pixels to decode than the most");
  BN_FUZZ_CHECK(rows.grays.size() <= levels, "a pixel is not the gray of one of the levels");
  if (!more) {
    BN_FUZZ_CHECK(!maker->Finished() || (rows.count == height && maker->Status() == PictureMakeStatus::kOk),
                  "a picture finished without all its rows");
    BN_FUZZ_CHECK(maker->Finished() || maker->Status() != PictureMakeStatus::kOk,
                  "a picture not finished, and all was well");
  }
  return 0;
}
