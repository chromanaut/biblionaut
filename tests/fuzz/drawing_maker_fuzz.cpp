// The fuzz target for the drawing maker (draw/drawing_maker.h).
//
// The input:
//
//   byte 0         bits 0 to 2: the number of gray levels: 2, 3, 4, 5, 8, 16,
//                  255, or 256
//                  bits 3 and 4: the bytes that the maker reads at a time: 1,
//                  7, 100, or 512
//                  bits 5 and 6: the memory for a band's cells: 32 KB, 8 KB, 2
//                  KB, or none
//                  bit 7: the store fails after 16 chunks
//   bytes 1 and 2  the width and the height of the picture to make. Side()
//                  keeps 0, and maps any other value to a side from 1 to 160.
//   the rest       the file
//
// The target checks that:
//
//   - the maker refuses a picture that it cannot make, and outputs no row of
//     it;
//   - a step reads the source at most once, outputs at most one row, and
//     appends at most DrawingMaker::kChunksPerStep chunks to the recording;
//   - the maker reports the failure when the store rejects a chunk;
//   - the maker never runs out of room for a picture that it began, and stops
//     with kTooLarge only when the recording has reached its maximum length;
//   - the maker outputs no row before the source ends;
//   - the rows arrive in order, each as wide as the picture, and never more of
//     them than its height;
//   - each pixel is the gray of one of the levels;
//   - a finished picture has every row, and an unfinished one has a status that
//     gives the reason;
//   - a finished picture has the same pixels as the file rendered whole,
//     without a recording.
//
// The target stops a picture after kMostLines lines.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "core/text.h"
#include "draw/dither.h"
#include "draw/drawing_maker.h"
#include "draw/fill.h"
#include "draw/fixed.h"
#include "draw/row_sink.h"
#include "draw/spool.h"
#include "draw/svg_render.h"
#include "fuzz_support.h"

namespace {

using bn::draw::DrawingMaker;
using bn::draw::DrawingMakeStatus;
using bn::draw::SpoolWriter;

constexpr std::uint32_t kLargest = 160;
constexpr std::size_t kRowBytes = 16384;
constexpr std::size_t kMostStored = 16;
// The target stops a picture after the renderer has drawn this many lines. A
// few bytes of `use` elements or dashes can demand far more.
constexpr std::uint32_t kMostLines = 100000;

std::uint32_t Side(std::uint32_t number) { return number == 0 ? 0 : 1 + (number % kLargest); }

class Rows final : public bn::draw::RowSink {
 public:
  void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override {
    BN_FUZZ_CHECK(y == count, "a row was given out of its order");
    BN_FUZZ_CHECK(gray.size() == width, "a row is not as wide as the picture made");
    BN_FUZZ_CHECK(count < height, "more rows were given than the picture is high");
    BN_FUZZ_CHECK(source->Taken() == size, "a row came before the source's end");
    pixels.insert(pixels.end(), gray.begin(), gray.end());
    ++count;
  }

  const bn::fuzz::PiecewiseSource* source = nullptr;
  std::size_t size = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t count = 0;
  std::vector<std::uint8_t> pixels;
};

class Store final : public bn::draw::SpoolStore {
 public:
  bool Append(std::span<const std::uint8_t> more) noexcept override {
    if (fails && bytes.size() >= kMostStored * SpoolWriter::kChunkBytes) {
      failed = true;
      return false;
    }
    bytes.insert(bytes.end(), more.begin(), more.end());
    return true;
  }
  bool ReadAt(std::uint32_t offset, std::span<std::uint8_t> out) noexcept override {
    BN_FUZZ_CHECK(offset + out.size() <= bytes.size(), "the maker read past what it stored");
    std::copy_n(bytes.begin() + offset, out.size(), out.begin());
    return true;
  }

  std::vector<std::uint8_t> bytes;
  bool fails = false;
  bool failed = false;
};

// Renders the file in one strip and dithers it. The maker must output the same
// pixels.
std::vector<std::uint8_t> Whole(std::span<const std::uint8_t> file, std::uint32_t width, std::uint32_t height,
                                std::uint32_t levels) {
  using bn::draw::Filler;
  using bn::draw::Fixed;
  using bn::draw::kFixedOne;
  std::vector<std::uint8_t> gray(std::size_t{width} * height, std::uint8_t{255});
  std::vector<std::int16_t> cells(Filler::CellsFor(width, height));
  std::vector<std::uint8_t> kept(DrawingMaker::kDefinitionBytes);
  Filler filler;
  BN_FUZZ_CHECK(filler.Begin(gray, width, 0, cells), "the filler did not begin");
  const auto renderer = std::make_unique<bn::draw::SvgRenderer>();
  renderer->KeepDefinitionsIn(kept);
  renderer->SetThinnestStroke(kFixedOne);
  renderer->Begin(&filler, static_cast<Fixed>(width) * kFixedOne, static_cast<Fixed>(height) * kFixedOne);
  for (std::size_t at = 0; at < file.size() || renderer->Pending();) {
    at += renderer->Step(bn::core::TextOf(file.subspan(at)));
  }
  static_cast<void>(renderer->Finish());
  std::vector<std::int16_t> errors(bn::draw::Ditherer::ErrorsFor(width));
  bn::draw::Ditherer ditherer;
  BN_FUZZ_CHECK(ditherer.Begin(width, levels, errors), "the ditherer did not begin");
  for (std::uint32_t y = 0; y < height; ++y) {
    BN_FUZZ_CHECK(ditherer.Row(std::span<std::uint8_t>(gray).subspan(std::size_t{y} * width, width)),
                  "the ditherer rejected a row");
  }
  return gray;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const std::uint32_t choices = input.Byte();
  constexpr std::uint32_t kLevels[] = {2, 3, 4, 5, 8, 16, 255, 256};
  constexpr std::size_t kInputs[] = {1, 7, 100, 512};
  constexpr std::size_t kCells[] = {32768, 8192, 2048, 0};
  const std::uint32_t levels = kLevels[choices & 7U];
  const std::uint32_t width = Side(input.Byte());
  const std::uint32_t height = Side(input.Byte());
  const std::span<const std::uint8_t> file = input.Rest();

  std::vector<std::uint8_t> window(DrawingMaker::kWindowBytes);
  std::vector<std::uint8_t> rowMemory(kRowBytes);
  std::vector<std::uint8_t> part(kInputs[(choices >> 3U) & 3U]);
  std::vector<std::uint8_t> cells(kCells[(choices >> 5U) & 3U]);
  std::vector<std::int16_t> errors(bn::draw::Ditherer::ErrorsFor(kLargest));
  const DrawingMaker::Memory memory{
      .window = window, .rows = rowMemory, .input = part, .afterSource = cells, .errors = errors};
  // The maker is too large for the stack.
  const auto maker = std::make_unique<DrawingMaker>(memory, nullptr);

  bn::fuzz::PiecewiseSource source(file, part.size());
  Store store;
  store.fails = (choices & 0x80U) != 0;
  Rows rows;
  rows.source = &source;
  rows.size = file.size();
  rows.width = width;
  rows.height = height;
  if (!maker->Make(source, width, height, levels, rows, &store)) {
    BN_FUZZ_CHECK(maker->Status() == DrawingMakeStatus::kBadSize || maker->Status() == DrawingMakeStatus::kNoRoom,
                  "a picture was refused, and its status does not say why");
    BN_FUZZ_CHECK(!maker->Step() && rows.count == 0 && source.Calls() == 0, "a picture refused was begun");
    return 0;
  }
  BN_FUZZ_CHECK(width > 0 && height > 0, "a picture of no size was begun");
  bool more = true;
  while (more) {
    const std::size_t calls = source.Calls();
    const std::uint32_t before = rows.count;
    const auto recorded = store.bytes.size();
    more = maker->Step();
    BN_FUZZ_CHECK(store.bytes.size() - recorded <= DrawingMaker::kChunksPerStep * SpoolWriter::kChunkBytes,
                  "a step recorded too many chunks");
    BN_FUZZ_CHECK(source.Calls() - calls <= 1, "a step read its source more than once");
    BN_FUZZ_CHECK(rows.count - before <= 1, "a step gave more than one row");
    if (maker->Report().lines > kMostLines) {
      return 0;
    }
  }
  BN_FUZZ_CHECK(rows.count == maker->RowsMade(), "the rows given are not as many as it says");
  if (store.failed) {
    BN_FUZZ_CHECK(maker->Status() == DrawingMakeStatus::kStoreFailed, "the store failed without stopping the maker");
  }
  // The maker has room for a limited number of commands and lines between
  // steps. A step that exceeded that room would end with kNoRoom or kTooLarge.
  BN_FUZZ_CHECK(maker->Status() != DrawingMakeStatus::kNoRoom, "the maker ran out of room for a picture it began");
  if (maker->Status() == DrawingMakeStatus::kTooLarge) {
    BN_FUZZ_CHECK(store.bytes.size() == DrawingMaker::kMostRecorded, "a recording with room left was too large");
  }
  if (!maker->Finished()) {
    BN_FUZZ_CHECK(maker->Status() != DrawingMakeStatus::kOk, "a picture not finished, and all was well");
    return 0;
  }
  BN_FUZZ_CHECK(maker->Status() == DrawingMakeStatus::kOk && rows.count == height,
                "a picture finished without all its rows");
  std::array<bool, 256> allowed{};
  for (std::uint32_t level = 0; level < levels; ++level) {
    allowed[((level * 255) + ((levels - 1) / 2)) / (levels - 1)] = true;
  }
  for (const auto pixel : rows.pixels) {
    BN_FUZZ_CHECK(allowed[pixel], "a pixel is not the gray of one of the levels");
  }
  BN_FUZZ_CHECK(rows.pixels == Whole(file, width, height, levels), "a picture differs from the one rendered whole");
  return 0;
}
