// The fuzz target for replaying a recording of a drawing (draw/spool.h), which
// the caller reads back from a card.
//
// The input:
//
//   byte 0    bits 0 and 1: the picture's width
//             bits 2 and 3: how many rows a band has
//             bits 4 and 5: how many bands the picture has
//             bits 6 and 7: which read of the store fails, or 0 for none
//   the rest  the chunks that the store returns, each after a byte that selects
//             its band. If a chunk is short, the store fills it with the byte
//             that ends a chunk
//
// The target records a drawing with as many chunks in each band as the input
// has for that band. It then makes the store return the input's chunks instead.
// It checks that:
//
//   - the replay of a band ends. It takes no more steps than the recording has
//     chunks, plus the fillings that those chunks can hold;
//   - a step reads at most one chunk and fills at most once, and its lines add
//     to no more cells than the lines of one chunk can;
//   - the replay writes nothing outside the band's strip. At the end, the target
//     fills once more, which consumes the remaining lines. The filler's cells,
//     and the memory around them, are then as they were at the start;
//   - the replay ends with kOk, with kBadRecord, or, only if the store failed,
//     with kStoreFailed. After a failure, the writer replays nothing;
//   - a second replay of a band draws the same pixels, whichever band the
//     writer replayed before it.
//
// The target stops replaying after the filler has done kMostWork work.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "draw/fill.h"
#include "draw/fixed.h"
#include "draw/spool.h"
#include "fuzz_support.h"

namespace {

using bn::draw::Filler;
using bn::draw::FillRule;
using bn::draw::Fixed;
using bn::draw::kFixedOne;
using bn::draw::SpoolStatus;
using bn::draw::SpoolWriter;

constexpr std::array<std::size_t, 4> kWidths = {1, 40, 480, 3000};
constexpr std::array<std::size_t, 4> kRows = {1, 5, 16, 64};
constexpr std::array<std::size_t, 4> kBands = {1, 2, 3, SpoolWriter::kMostBands};
constexpr std::array<std::size_t, 4> kFailingReads = {0, 1, 2, 5};
// The most work of the filler in one pass over the bands: cells added to, plus
// pixels examined.
constexpr std::size_t kMostWork = 400000;
// The byte that ends a chunk that is not full.
constexpr std::uint8_t kChunkEnd = 0xC0;
// The guards around the memory that the filler may write.
constexpr std::size_t kGuard = 64;
constexpr std::uint8_t kGuardByte = 0xA5;
constexpr std::int16_t kGuardCell = 0x5A5A;

// Accepts the writer's chunks, and returns the input's chunks instead.
class Chunks final : public bn::draw::SpoolStore {
 public:
  bool Append(std::span<const std::uint8_t> bytes) noexcept override {
    BN_FUZZ_CHECK(bytes.size() == SpoolWriter::kChunkBytes, "the writer appended what is not a chunk");
    ++appended;
    return true;
  }
  bool ReadAt(std::uint32_t offset, std::span<std::uint8_t> bytes) noexcept override {
    ++reads;
    BN_FUZZ_CHECK(bytes.size() == SpoolWriter::kChunkBytes && offset % SpoolWriter::kChunkBytes == 0 &&
                      offset / SpoolWriter::kChunkBytes < returned.size(),
                  "the writer read what is not a chunk that it appended");
    if (reads == failingRead) {
      failed = true;
      return false;
    }
    std::ranges::fill(bytes, kChunkEnd);
    std::ranges::copy(returned[offset / SpoolWriter::kChunkBytes], bytes.begin());
    return true;
  }

  std::vector<std::span<const std::uint8_t>> returned;
  std::size_t appended = 0;
  std::size_t reads = 0;
  std::size_t failingRead = 0;
  bool failed = false;
};

// Records lines in one band until the writer has appended a chunk of them.
void RecordAChunk(SpoolWriter& writer, const Chunks& store, std::size_t band, std::size_t rows) {
  const std::size_t before = store.appended;
  const auto top = static_cast<Fixed>(band * rows * kFixedOne);
  writer.MoveTo({.x = 0, .y = top});
  for (std::size_t line = 0; store.appended == before; ++line) {
    BN_FUZZ_CHECK(line <= SpoolWriter::kChunkBytes, "a chunk holds more lines than it has bytes");
    // The lines go down by half a pixel and back up, so that every line has a
    // record.
    writer.LineTo({.x = 0, .y = line % 2 == 0 ? top + (kFixedOne / 2) : top});
  }
  writer.Close();
}

// The result of replaying a band.
struct Replayed {
  SpoolStatus status = SpoolStatus::kOk;
  std::vector<std::uint8_t> gray;
  std::size_t work = 0;
};

Replayed Replay(SpoolWriter& writer, const Chunks& store, std::size_t band, std::size_t width, std::size_t rows,
                std::size_t mostWork) {
  Replayed replayed;
  const std::size_t pixels = width * rows;
  std::vector<std::uint8_t> gray(pixels + (2 * kGuard), kGuardByte);
  std::fill_n(gray.begin() + kGuard, pixels, std::uint8_t{255});
  const std::size_t cellCount = Filler::CellsFor(width, rows);
  std::vector<std::int16_t> cells(cellCount + (2 * kGuard), kGuardCell);
  std::vector<std::uint8_t> chunk(SpoolWriter::kChunkBytes);
  Filler filler;
  BN_FUZZ_CHECK(
      filler.Begin(std::span<std::uint8_t>(gray).subspan(kGuard, pixels), width, static_cast<std::int32_t>(band * rows),
                   std::span<std::int16_t>(cells).subspan(kGuard, cellCount)),
      "a band's strip was refused");
  const std::vector<std::int16_t> cellsBefore = cells;
  BN_FUZZ_CHECK(writer.BeginBand(band, chunk), "a band of a recording could not be begun");

  // A filling occupies at least four bytes of a chunk.
  const std::size_t mostSteps = (store.returned.size() * (1 + (SpoolWriter::kChunkBytes / 4))) + 1;
  // A line occupies at least two bytes.
  const std::uint64_t mostCells =
      std::uint64_t{SpoolWriter::kChunkBytes / 2} *
      Filler::MostCellsPerLine(static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(rows));
  bool more = true;
  for (std::size_t steps = 0; more; ++steps) {
    BN_FUZZ_CHECK(steps < mostSteps, "replaying a band does not end");
    const std::size_t reads = store.reads;
    const std::uint32_t touched = filler.CellsTouched();
    const std::uint32_t visited = filler.PixelsVisited();
    more = writer.ReplayStep(filler);
    BN_FUZZ_CHECK(store.reads - reads <= 1, "a step read more than one chunk");
    BN_FUZZ_CHECK(filler.PixelsVisited() - visited <= pixels, "a step filled more than once");
    BN_FUZZ_CHECK(filler.CellsTouched() - touched <= mostCells, "a step added to more cells than a chunk's lines can");
    replayed.work = std::size_t{filler.CellsTouched()} + filler.PixelsVisited();
    if (replayed.work > mostWork) {
      break;
    }
  }
  replayed.status = writer.Status();
  if (replayed.status != SpoolStatus::kOk) {
    BN_FUZZ_CHECK(
        replayed.status == SpoolStatus::kBadRecord || (replayed.status == SpoolStatus::kStoreFailed && store.failed),
        "replaying ended with a status that nothing explains");
    const std::size_t reads = store.reads;
    BN_FUZZ_CHECK(!writer.ReplayStep(filler) && !writer.BeginBand(band, chunk) && store.reads == reads,
                  "the writer went on after a failure");
  }
  BN_FUZZ_CHECK(!store.failed || replayed.status == SpoolStatus::kStoreFailed, "a failure of the store was lost");

  // A filling that draws nothing consumes the remaining lines.
  filler.Fill(FillRule::kNonZero, 0, 0);
  BN_FUZZ_CHECK(cells == cellsBefore, "the filler's cells do not end as they began");
  const auto isGuard = [](std::uint8_t byte) { return byte == kGuardByte; };
  BN_FUZZ_CHECK(std::ranges::all_of(std::span<const std::uint8_t>(gray).first(kGuard), isGuard) &&
                    std::ranges::all_of(std::span<const std::uint8_t>(gray).last(kGuard), isGuard),
                "a pixel outside the strip was written");
  replayed.gray = std::move(gray);
  return replayed;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  const std::size_t width = kWidths[choices & 3U];
  const std::size_t rows = kRows[(choices >> 2U) & 3U];
  const std::size_t bands = kBands[(choices >> 4U) & 3U];

  Chunks store;
  std::vector<std::uint8_t> buffers(SpoolWriter::BufferBytesFor(bands));
  std::vector<std::uint8_t> chunkBands((size / SpoolWriter::kChunkBytes) + 1 + bands);
  SpoolWriter writer;
  BN_FUZZ_CHECK(writer.Begin(static_cast<std::int32_t>(width), static_cast<std::int32_t>(bands * rows),
                             static_cast<std::int32_t>(rows), buffers, chunkBands, store),
                "a picture could not be recorded");
  std::vector<std::size_t> recorded;
  while (!input.Empty()) {
    const std::size_t band = input.Byte() % bands;
    RecordAChunk(writer, store, band, rows);
    store.returned.push_back(input.Take(SpoolWriter::kChunkBytes));
    BN_FUZZ_CHECK(store.returned.size() == store.appended, "the writer appended another chunk than the target asked");
    if (std::ranges::find(recorded, band) == recorded.end()) {
      recorded.push_back(band);
    }
  }
  BN_FUZZ_CHECK(writer.Finish() == SpoolStatus::kOk, "a recording with room for every chunk did not go right");
  // Finish() appends the chunk that each band had in progress. The store
  // returns these chunks empty.
  store.returned.resize(store.appended);

  store.failingRead = kFailingReads[(choices >> 6U) & 3U];
  std::vector<std::vector<std::uint8_t>> pictures;
  std::vector<std::size_t> work;
  std::size_t left = kMostWork;
  for (const std::size_t band : recorded) {
    Replayed replayed = Replay(writer, store, band, width, rows, left);
    if (replayed.status != SpoolStatus::kOk) {
      return 0;
    }
    pictures.push_back(std::move(replayed.gray));
    work.push_back(left);
    left -= std::min(left, replayed.work);
  }
  // Replay the bands in the reverse order, so that each replay usually follows
  // a different band.
  for (std::size_t i = recorded.size(); i-- > 0;) {
    const Replayed again = Replay(writer, store, recorded[i], width, rows, work[i]);
    if (again.status != SpoolStatus::kOk) {
      BN_FUZZ_CHECK(again.status == SpoolStatus::kStoreFailed, "a band replayed again is a bad recording");
      return 0;
    }
    BN_FUZZ_CHECK(again.gray == pictures[i], "a band replayed again comes out another picture");
  }
  return 0;
}
