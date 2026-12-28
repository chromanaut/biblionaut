// The fuzz target for the GIF reader (draw/gif.h).
//
// The input:
//
//   byte 0   bits 0 to 2: how many bytes the source returns in each call
//            bits 3 and 4: how much room there is for rows: what the
//              picture needs, a byte less, 64 bytes, or a lot
//            bit 5: the target uses the file as it is; otherwise it treats
//              what the first image's data blocks hold as the image's
//              indices, and compresses them before the GIF reader sees
//              them
//   byte 1   when the target compresses the data:
//            bits 0 to 2: how long its blocks are
//            bit 3: the table stays full, with no clear code
//            bits 4 and 5: a clear code after this many codes: never, 1,
//              7 or 300
//            bit 6: no end code after the last pixel
//            bit 7: no clear code before the first
//   the rest a GIF file, or bytes that look like one
//
// Nearly any change to a real file's compressed data would produce a
// compression code that cannot occur there, and the GIF reader would stop
// at it before placing any pixels. Compressing the indices here lets the
// engine's changes reach an image's pixels, its position on the screen,
// and its colors.
//
// The target reads the file four ways: for its header alone; with the
// room and pieces that byte 0 chooses; with all the room it needs, in
// pieces of 4 KB; and with the reference decoder, which reads the whole
// file at once (tests/support/gif_reference.h). What must hold, whatever
// the bytes are:
//
//   - no step reads more from its source than MostInputPerStep(), or
//     produces more than one row; and reading the header alone reads the
//     signature and the logical screen descriptor and no more;
//   - rows arrive in order, each as wide as the screen, no more of them
//     than it is high, and a picture is complete only with all of them;
//   - the GIF reader reports no room only when the room is less than
//     RowBytesFor() the header;
//   - once it has stopped, it stays stopped;
//   - reading the header alone produces the same header as the whole reading;
//   - with the room it needs, it ends as it ends in pieces of 4 KB, with
//     the same rows;
//   - it ends as the reference decoder ends, with the same rows and the
//     same number of extensions skipped.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "draw/gif.h"
#include "fuzz_support.h"
#include "gif_builder.h"
#include "gif_reference.h"

namespace {

using bn::draw::GifHeader;
using bn::draw::GifReader;
using bn::draw::GifStatus;

constexpr std::array<std::size_t, 8> kSourcePieces = {1, 2, 3, 17, 100, 1024, 4096, 65536};
constexpr std::array<std::size_t, 8> kBlockLengths = {1, 2, 3, 7, 64, 200, 254, 255};
constexpr std::array<std::size_t, 4> kClearsAfter = {0, 1, 7, 300};
// The target stops a reading once it has produced this much gray: a
// logical screen descriptor of a few bytes can stand for gigabytes of rows,
// and the engine looks for faults in what the file holds, not in how long a
// reading can be made to run.
constexpr std::size_t kMostGray = 262144;
// An image can be far wider than its screen, and the GIF reader decodes all of
// each of its rows and produces only what lies on the screen. For an image of
// more pixels to decode than this, the target takes no more steps after the
// image's descriptor than the GIF reader needs to decode this many.
constexpr std::size_t kMostImagePixels = 200000;
// The most room for rows that the target provides.
constexpr std::uint64_t kMostRoom = 4194304;

// The blocks that begin at `pos`, up to and including the empty block that
// ends them, or to the file's end: their bytes, one after another, and
// where they end.
std::pair<std::vector<std::uint8_t>, std::size_t> Blocks(std::span<const std::uint8_t> file, std::size_t pos) {
  std::vector<std::uint8_t> bytes;
  while (pos < file.size()) {
    const std::size_t length = file[pos];
    ++pos;
    if (length == 0) {
      break;
    }
    const std::size_t taken = std::min(length, file.size() - pos);
    bytes.insert(bytes.end(), file.begin() + static_cast<std::ptrdiff_t>(pos),
                 file.begin() + static_cast<std::ptrdiff_t>(pos + taken));
    pos += taken;
  }
  return {bytes, pos};
}

// The file as the GIF reader is to see it: its first image's data
// compressed here from the indices that its blocks hold.
std::vector<std::uint8_t> Prepare(std::span<const std::uint8_t> file, unsigned how) {
  std::vector<std::uint8_t> out(file.begin(), file.end());
  if (file.size() < 13) {
    return out;
  }
  std::size_t pos = 13;
  if ((file[10] & 0x80U) != 0) {
    pos += std::size_t{6} << (file[10] & 7U);
  }
  while (pos < file.size()) {
    const std::uint8_t kind = file[pos];
    if (kind == 0x21 && pos + 1 < file.size()) {
      pos = Blocks(file, pos + 2).second;
      continue;
    }
    if (kind != 0x2C || file.size() - pos < 10) {
      break;
    }
    std::size_t at = pos + 10;
    if ((file[pos + 9] & 0x80U) != 0) {
      at += std::size_t{6} << (file[pos + 9] & 7U);
    }
    if (at >= file.size()) {
      break;
    }
    const unsigned size = file[at];
    if (size < 2 || size > 8) {
      break;
    }
    auto [indices, end] = Blocks(file, at + 1);
    for (std::uint8_t& index : indices) {
      index = static_cast<std::uint8_t>(index & ((1U << size) - 1U));
    }
    bn::test::LzwOptions options;
    options.clearWhenFull = (how & 0x08U) == 0;
    options.clearAfter = kClearsAfter[(how >> 4U) & 3U];
    options.endCode = (how & 0x40U) == 0;
    options.clearFirst = (how & 0x80U) == 0;
    const std::vector<std::uint8_t> blocks =
        bn::test::GifBlocks(bn::test::LzwCodes(indices, size, options), kBlockLengths[how & 7U]);
    out.assign(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(at + 1));
    out.insert(out.end(), blocks.begin(), blocks.end());
    out.insert(out.end(), file.begin() + static_cast<std::ptrdiff_t>(end), file.end());
    return out;
  }
  return out;
}

// Keeps the rows, and checks them against what the GIF reader promises
// about them.
class Rows final : public bn::draw::RowSink {
 public:
  explicit Rows(const GifReader& reader) : reader_(reader) {}

  void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override {
    BN_FUZZ_CHECK(reader_.HeaderKnown(), "a row was given before the header was known");
    BN_FUZZ_CHECK(y == count, "a row was given out of its order");
    BN_FUZZ_CHECK(y < reader_.Header().height, "more rows were given than the picture has");
    BN_FUZZ_CHECK(gray.size() == reader_.Header().width, "a row was given that is not as wide as the picture");
    pixels.insert(pixels.end(), gray.begin(), gray.end());
    ++count;
  }

  std::uint32_t count = 0;
  std::vector<std::uint8_t> pixels;

 private:
  const GifReader& reader_;
};

struct Reading {
  GifStatus status = GifStatus::kOk;
  bool headerKnown = false;
  GifHeader header;
  std::uint32_t rows = 0;
  std::uint32_t passed = 0;
  std::vector<std::uint8_t> gray;
  bool leftOff = false;
  bool imageKnown = false;
  std::uint64_t imagePixels = 0;
};

bool SameHeader(const GifHeader& a, const GifHeader& b) {
  return a.width == b.width && a.height == b.height && a.version89 == b.version89 && a.colours == b.colours;
}

Reading ReadWith(std::span<const std::uint8_t> file, std::size_t piece, std::uint64_t room) {
  static std::vector<std::uint8_t> tables(GifReader::kTableBytes);
  std::vector<std::uint8_t> rows(static_cast<std::size_t>(room), 0xA5);
  GifReader reader(tables, rows);
  bn::fuzz::PiecewiseSource source(file, piece);
  Rows sink(reader);
  reader.Begin(source, &sink);
  Reading reading;
  std::size_t imageSteps = 0;
  for (;;) {
    const std::size_t before = source.Taken();
    const std::uint32_t rowsBefore = sink.count;
    const bool more = reader.Step();
    BN_FUZZ_CHECK(source.Taken() - before <= GifReader::MostInputPerStep(),
                  "a step took more from its source than a step may");
    BN_FUZZ_CHECK(sink.count - rowsBefore <= 1, "a step gave more than one row");
    BN_FUZZ_CHECK(sink.count == 0 || reader.ImageKnown(), "a row was given before the image's descriptor was read");
    if (!more) {
      break;
    }
    imageSteps += reader.ImageKnown() ? 1 : 0;
    const bool decodesTooMany =
        reader.ImagePixels() > kMostImagePixels && imageSteps > kMostImagePixels / GifReader::kPixelsPerStep;
    if (sink.pixels.size() >= kMostGray || decodesTooMany) {
      reading.leftOff = true;
      break;
    }
  }
  reading.status = reader.Status();
  reading.headerKnown = reader.HeaderKnown();
  reading.header = reader.Header();
  reading.rows = reader.RowsGiven();
  reading.passed = reader.ExtensionsPassedOver();
  reading.imageKnown = reader.ImageKnown();
  reading.imagePixels = reader.ImagePixels();
  reading.gray = std::move(sink.pixels);
  BN_FUZZ_CHECK(reading.rows == sink.count, "the count of rows given is not the rows given");
  if (reading.leftOff) {
    return reading;
  }
  BN_FUZZ_CHECK(!reader.Step() && reader.Status() == reading.status, "a reading that had stopped went on");
  if (reading.headerKnown) {
    BN_FUZZ_CHECK(reading.header.width >= 1 && reading.header.height >= 1, "a screen of no size was taken");
    BN_FUZZ_CHECK(reading.status != GifStatus::kOk || reading.rows == reading.header.height,
                  "a picture was called whole without all its rows");
    BN_FUZZ_CHECK(reading.status != GifStatus::kNoRoom || GifReader::RowBytesFor(reading.header) > room,
                  "no room was said where there was room");
  } else {
    BN_FUZZ_CHECK(reading.rows == 0 && reading.status != GifStatus::kOk, "a picture without a header was read");
  }
  return reading;
}

}  // namespace

// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned first = input.Byte();
  const unsigned second = input.Byte();
  const std::span<const std::uint8_t> given = input.Rest();
  const bool asIs = (first & 0x20U) != 0;
  const std::vector<std::uint8_t> file =
      asIs ? std::vector<std::uint8_t>(given.begin(), given.end()) : Prepare(given, second);

  // The header alone, with no memory at all.
  GifReader peek({}, {});
  bn::fuzz::PiecewiseSource peekSource(file, kSourcePieces[first & 7U]);
  const GifStatus headerStatus = peek.Read(peekSource, nullptr);
  BN_FUZZ_CHECK(headerStatus != GifStatus::kOk || (peek.HeaderKnown() && peekSource.Taken() == 13),
                "reading the header alone did not read the header, or read more");
  BN_FUZZ_CHECK(headerStatus != GifStatus::kNoRoom, "reading the header alone wanted room");
  const std::uint64_t needed = peek.HeaderKnown() ? GifReader::RowBytesFor(peek.Header()) : 0;
  const std::uint64_t plenty = std::min(needed, kMostRoom);

  // With the room and the pieces chosen.
  std::uint64_t room = 0;
  switch ((first >> 3U) & 3U) {
    case 0:
      room = plenty;
      break;
    case 1:
      room = plenty > 0 ? plenty - 1 : 0;
      break;
    case 2:
      room = 64;
      break;
    default:
      room = kMostRoom;
      break;
  }
  const Reading chosen = ReadWith(file, kSourcePieces[first & 7U], room);
  BN_FUZZ_CHECK(
      chosen.headerKnown == peek.HeaderKnown() && (!chosen.headerKnown || SameHeader(chosen.header, peek.Header())),
      "the header alone said another thing than the whole reading");
  if (headerStatus != GifStatus::kOk) {
    BN_FUZZ_CHECK(chosen.status == headerStatus, "a header the header alone refused was refused another way");
  }

  // With the room it needs, in pieces of 4 KB.
  const Reading whole = ReadWith(file, 4096, plenty);
  if (!chosen.leftOff && !whole.leftOff && chosen.status != GifStatus::kNoRoom) {
    BN_FUZZ_CHECK(chosen.status == whole.status && chosen.gray == whole.gray,
                  "the reading went otherwise in other pieces, or with more room");
  }

  // And with the reference decoder.
  const bn::test::GifReference plain = bn::test::ReadGifPlainly(file, plenty, kMostGray);
  const std::size_t common = std::min(whole.gray.size(), plain.gray.size());
  BN_FUZZ_CHECK(
      std::equal(whole.gray.begin(), whole.gray.begin() + static_cast<std::ptrdiff_t>(common), plain.gray.begin()),
      "the rows are not the plain reading's");
  // Both read the image's descriptor before they produce a row, so this holds
  // for a reading that left off too.
  BN_FUZZ_CHECK(whole.imageKnown == plain.imageKnown && whole.imagePixels == plain.imagePixels,
                "the pixels to decode for the image are not the plain reading's count");
  if (whole.leftOff || plain.leftOff) {
    return 0;
  }
  BN_FUZZ_CHECK(whole.headerKnown == plain.headerKnown, "the plain reading read the header otherwise");
  BN_FUZZ_CHECK(whole.status == plain.status && whole.rows == plain.rows,
                "the reading ended otherwise than the plain reading");
  BN_FUZZ_CHECK(whole.passed == plain.passed, "the reading passed over other extensions than the plain reading");
  return 0;
}
