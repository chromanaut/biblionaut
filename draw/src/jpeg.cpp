#include "draw/jpeg.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "core/arena.h"
#include "core/byte_source.h"
#include "core/byte_store.h"
#include "core/endian.h"
#include "draw/fixed.h"

namespace bn::draw {

namespace {

// Markers, by the byte after their 0xFF.
constexpr std::uint8_t kStartOfImage = 0xD8;
constexpr std::uint8_t kEndOfImage = 0xD9;
constexpr std::uint8_t kFirstRestart = 0xD0;
constexpr std::uint8_t kLastRestart = 0xD7;
constexpr std::uint8_t kTemporary = 0x01;
constexpr std::uint8_t kHuffmanTables = 0xC4;
constexpr std::uint8_t kArithmeticConditioning = 0xCC;
constexpr std::uint8_t kExtension = 0xC8;
constexpr std::uint8_t kQuantizationTables = 0xDB;
constexpr std::uint8_t kRestartInterval = 0xDD;
constexpr std::uint8_t kStartOfScan = 0xDA;
constexpr std::uint8_t kAdobe = 0xEE;

// Returns whether a marker begins a frame header. Three other markers, named
// above, are in the same range.
bool IsFrame(std::uint8_t marker) noexcept {
  return marker >= 0xC0 && marker <= 0xCF && marker != kHuffmanTables && marker != kExtension &&
         marker != kArithmeticConditioning;
}
bool IsProgressiveFrame(std::uint8_t marker) noexcept {
  return marker == 0xC2 || marker == 0xC6 || marker == 0xCA || marker == 0xCE;
}

// The position of each coefficient in its block, in the zigzag order in which a
// file stores the coefficients.
constexpr std::array<std::uint8_t, 64> kNatural = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

// T.81's inverse transform (A.3.3) in one dimension. Entry [u][x] is the
// contribution of frequency u to pixel x, C(u)/2 * cos((2x + 1)u pi / 16),
// multiplied by 4096 and rounded. C(0) is 1/sqrt(2), and every other C(u) is 1.
constexpr std::array<std::array<std::int32_t, 8>, 8> kWhole = {{
    {1448, 1448, 1448, 1448, 1448, 1448, 1448, 1448},
    {2009, 1703, 1138, 400, -400, -1138, -1703, -2009},
    {1892, 784, -784, -1892, -1892, -784, 784, 1892},
    {1703, -400, -2009, -1138, 1138, 2009, 400, -1703},
    {1448, -1448, -1448, 1448, 1448, -1448, -1448, 1448},
    {1138, -2009, 400, 1703, -1703, -400, 2009, -1138},
    {784, -1892, 1892, -784, -784, 1892, -1892, 784},
    {400, -1138, 1703, -2009, 2009, -1703, 1138, -400},
}};
// The same transform for a half and a quarter of the size. Entry [u][X] is the
// average contribution of frequency u to the 2 or 4 full-size pixels that pixel
// X covers, computed from the cosines and not from the rounded table above.
constexpr std::array<std::array<std::int32_t, 4>, 8> kHalf = {{
    {1448, 1448, 1448, 1448},
    {1856, 769, -769, -1856},
    {1338, -1338, -1338, 1338},
    {652, -1573, 1573, -652},
    {0, 0, 0, 0},
    {-435, 1051, -1051, 435},
    {-554, 554, 554, -554},
    {-369, -153, 153, 369},
}};
constexpr std::array<std::array<std::int32_t, 2>, 8> kQuarter = {{
    {1448, 1448},
    {1312, -1312},
    {0, 0},
    {-461, 461},
    {0, 0},
    {308, -308},
    {0, 0},
    {-261, 261},
}};

// The limit on a coefficient after multiplication by its quantization step. An
// encoder's coefficients are far smaller (at most 1,024 plus half a step), and
// with this limit, the transform's sums cannot overflow.
constexpr std::int32_t kMostCoefficient = 16383;
// The limit on the values between the transform's two passes, which have 3
// fractional bits. An encoder's picture produces at most about 37,000.
constexpr std::int32_t kMostBetween = 65535;
// The limit on an average before multiplication by its quantization step.
constexpr std::int32_t kMostAverage = 32767;

std::int32_t Clamp(std::int64_t value, std::int32_t most) noexcept {
  return static_cast<std::int32_t>(std::clamp<std::int64_t>(value, -most, most));
}

std::uint8_t ToPixel(std::int32_t value) noexcept {
  return static_cast<std::uint8_t>(std::clamp<std::int32_t>(value + 128, 0, 255));
}

// Returns whether each row of a table is symmetric about its middle for an even
// frequency, and antisymmetric for an odd one. The transforms below rely on
// this.
template <std::size_t N>
constexpr bool ReadsTheSameFromEitherEnd(const std::array<std::array<std::int32_t, N>, 8>& table) noexcept {
  for (std::size_t u = 0; u < 8; ++u) {
    for (std::size_t x = 0; x < N; ++x) {
      if (table[u][N - 1 - x] != (u % 2 == 0 ? table[u][x] : -table[u][x])) {
        return false;
      }
    }
  }
  return true;
}
static_assert(ReadsTheSameFromEitherEnd(kWhole) && ReadsTheSameFromEitherEnd(kHalf) &&
              ReadsTheSameFromEitherEnd(kQuarter));

// Transforms one row or column of a full-size block. As in Transform() below, a
// pixel and its mirror pixel share their products. Pixels 0 and 3 also share
// the products of the even frequencies, and so do pixels 1 and 2. Within each
// pair, the sums of frequencies 0 and 4 are equal, and the sums of 2 and 6
// differ only in sign. So the even part needs six multiplications instead of
// sixteen.
//
// The sums fit in 32 bits: each has at most eight products of kMostBetween and
// 2009.
template <std::size_t Step, class Store>
void WholeLine(const std::int32_t* line, Store store) noexcept {
  const std::int32_t outer = kWhole[0][0] * (line[0] + line[4 * Step]);
  const std::int32_t inner = kWhole[0][0] * (line[0] - line[4 * Step]);
  const std::int32_t edge = (kWhole[2][0] * line[2 * Step]) + (kWhole[6][0] * line[6 * Step]);
  const std::int32_t middle = (kWhole[2][1] * line[2 * Step]) + (kWhole[6][1] * line[6 * Step]);

  const auto pair = [&](std::size_t x, std::int32_t even) {
    const std::int32_t odd = (kWhole[1][x] * line[Step]) + (kWhole[3][x] * line[3 * Step]) +
                             (kWhole[5][x] * line[5 * Step]) + (kWhole[7][x] * line[7 * Step]);
    store(x, even + odd);
    store(7 - x, even - odd);
  };
  pair(0, outer + edge);
  pair(1, inner + middle);
  pair(2, inner - middle);
  pair(3, outer - edge);
}

void WholeBlock(const std::array<std::int32_t, 64>& block, std::array<std::int32_t, 64>& work, std::uint8_t* out,
                std::size_t stride) noexcept {
  for (std::size_t u = 0; u < 8; ++u) {
    WholeLine<8>(&block[u], [&](std::size_t y, std::int32_t sum) {
      work[(y * 8) + u] = std::clamp<std::int32_t>(ShiftDown(sum + 256, 9), -kMostBetween, kMostBetween);
    });
  }
  for (std::size_t y = 0; y < 8; ++y) {
    std::uint8_t* row = out + (y * stride);
    WholeLine<1>(&work[y * 8], [&](std::size_t x, std::int32_t sum) { row[x] = ToPixel(ShiftDown(sum + 16384, 15)); });
  }
}

// Transforms a block into N by N pixels, first down each column and then across
// each row, and writes the rows of pixels `stride` bytes apart. Every
// coefficient right of `lastAcross` or below `lastDown` must be 0.
//
// Transform() computes each pixel together with its mirror pixel in the same
// row or column. Even frequencies contribute equally to both, and odd
// frequencies contribute with opposite signs. So one pixel is the sum of the
// even and the odd part, and the other is their difference. This halves the
// multiplications, and gives exactly the same result as multiplying by every
// entry of the table.
template <std::size_t N>
void Transform(const std::array<std::int32_t, 64>& block, std::array<std::int32_t, 64>& work,
               const std::array<std::array<std::int32_t, N>, 8>& table, std::size_t lastAcross, std::size_t lastDown,
               std::uint8_t* out, std::size_t stride) noexcept {
  for (std::size_t u = 0; u <= lastAcross; ++u) {
    for (std::size_t y = 0; y < N / 2; ++y) {
      std::int32_t even = 0;
      for (std::size_t v = 0; v <= lastDown; v += 2) {
        even += table[v][y] * block[(v * 8) + u];
      }
      std::int32_t odd = 0;
      for (std::size_t v = 1; v <= lastDown; v += 2) {
        odd += table[v][y] * block[(v * 8) + u];
      }
      // Keeps three fractional bits.
      work[(y * 8) + u] = std::clamp<std::int32_t>(ShiftDown(even + odd + 256, 9), -kMostBetween, kMostBetween);
      work[((N - 1 - y) * 8) + u] =
          std::clamp<std::int32_t>(ShiftDown(even - odd + 256, 9), -kMostBetween, kMostBetween);
    }
  }
  for (std::size_t y = 0; y < N; ++y) {
    std::uint8_t* row = out + (y * stride);
    for (std::size_t x = 0; x < N / 2; ++x) {
      std::int32_t even = 0;
      for (std::size_t u = 0; u <= lastAcross; u += 2) {
        even += table[u][x] * work[(y * 8) + u];
      }
      std::int32_t odd = 0;
      for (std::size_t u = 1; u <= lastAcross; u += 2) {
        odd += table[u][x] * work[(y * 8) + u];
      }
      row[x] = ToPixel(ShiftDown(even + odd + 16384, 15));
      row[N - 1 - x] = ToPixel(ShiftDown(even - odd + 16384, 15));
    }
  }
}

}  // namespace

const char* JpegStatusName(JpegStatus status) noexcept {
  switch (status) {
    case JpegStatus::kOk:
      return "ok";
    case JpegStatus::kNotJpeg:
      return "not jpeg";
    case JpegStatus::kBadMarker:
      return "bad marker";
    case JpegStatus::kBadHeader:
      return "bad header";
    case JpegStatus::kBadTable:
      return "bad table";
    case JpegStatus::kBadScan:
      return "bad scan";
    case JpegStatus::kUnsupported:
      return "unsupported";
    case JpegStatus::kBadData:
      return "bad data";
    case JpegStatus::kTruncated:
      return "truncated";
    case JpegStatus::kNoRoom:
      return "no room";
    case JpegStatus::kSourceFailed:
      return "source failed";
  }
  return "unknown";
}

const char* JpegKindName(const JpegHeader& header) noexcept {
  struct Kind {
    std::uint8_t across;
    std::uint8_t down;
    const char* name;
    const char* progressive;
  };
  static constexpr std::array<Kind, 5> kKinds = {{
      {1, 1, "4:4:4", "progressive 4:4:4"},
      {2, 1, "4:2:2", "progressive 4:2:2"},
      {2, 2, "4:2:0", "progressive 4:2:0"},
      {1, 2, "4:4:0", "progressive 4:4:0"},
      {4, 1, "4:1:1", "progressive 4:1:1"},
  }};
  if (header.components == 1) {
    return header.progressive ? "progressive gray" : "gray";
  }
  if (header.components != 3) {
    return header.components == 4 ? "cmyk" : "other";
  }
  if (header.colourAcross == 1 && header.colourDown == 1) {
    for (const Kind& kind : kKinds) {
      if (kind.across == header.grayAcross && kind.down == header.grayDown) {
        return header.progressive ? kind.progressive : kind.name;
      }
    }
  }
  return header.progressive ? "progressive ycbcr" : "ycbcr";
}

JpegReduction JpegReader::ReductionFor(const JpegHeader& header, std::uint32_t shownWidth, std::uint32_t shownHeight,
                                       JpegScans scans) noexcept {
  if (header.progressive && scans == JpegScans::kFirst) {
    return JpegReduction::kEighth;
  }
  for (const JpegReduction reduction : {JpegReduction::kEighth, JpegReduction::kQuarter, JpegReduction::kHalf}) {
    if (WidthAt(header, reduction, scans) >= shownWidth && HeightAt(header, reduction, scans) >= shownHeight) {
      return reduction;
    }
  }
  return JpegReduction::kNone;
}

JpegReduction JpegReader::ReductionThatFits(const JpegHeader& header, std::uint32_t shownWidth,
                                            std::uint32_t shownHeight, std::size_t roomBytes,
                                            JpegScans scans) noexcept {
  const JpegReduction best = ReductionFor(header, shownWidth, shownHeight, scans);
  for (const JpegReduction reduction : {JpegReduction::kNone, JpegReduction::kHalf, JpegReduction::kQuarter}) {
    if (reduction >= best && RowBytesFor(header, reduction, scans) <= roomBytes) {
      return reduction;
    }
  }
  return JpegReduction::kEighth;
}

JpegReduction JpegReader::ReductionTaken(const JpegHeader& header, JpegReduction asked, JpegScans scans) noexcept {
  if (header.progressive && scans == JpegScans::kFirst) {
    return JpegReduction::kEighth;
  }
  switch (asked) {
    case JpegReduction::kNone:
    case JpegReduction::kHalf:
    case JpegReduction::kQuarter:
    case JpegReduction::kEighth:
      return asked;
  }
  return JpegReduction::kNone;
}

std::uint32_t JpegReader::WidthAt(const JpegHeader& header, JpegReduction asked, JpegScans scans) noexcept {
  const auto by = std::uint32_t{std::to_underlying(ReductionTaken(header, asked, scans))};
  return (header.width + by - 1) / by;
}

std::uint32_t JpegReader::HeightAt(const JpegHeader& header, JpegReduction asked, JpegScans scans) noexcept {
  const auto by = std::uint32_t{std::to_underlying(ReductionTaken(header, asked, scans))};
  return (header.height + by - 1) / by;
}

std::uint64_t JpegReader::RowBytesFor(const JpegHeader& header, JpegReduction asked, JpegScans scans) noexcept {
  if (header.width == 0 || header.height == 0 || header.grayAcross == 0 || header.grayDown == 0) {
    return 0;
  }
  const std::uint64_t side = 8 / std::uint64_t{std::to_underlying(ReductionTaken(header, asked, scans))};
  if (header.components == 1) {
    // In a scan of one component, an MCU is one block (T.81 A.2.2).
    return ((header.width + 7) / 8) * side * side;
  }
  if (header.components != 3 || header.colourAcross > header.grayAcross || header.colourDown > header.grayDown) {
    return 0;
  }
  // This is the size for a scan of all components, which covers whole MCUs. A
  // scan of Y alone needs at most as much.
  const std::uint64_t across = header.grayAcross;
  const std::uint64_t units = (header.width + (8 * across) - 1) / (8 * across);
  return units * across * side * header.grayDown * side;
}

namespace {

// The size of the buffer for Y's averages, in blocks. It covers whole MCUs,
// because a scan of all components also holds the blocks of Y that fill the
// last MCU past the picture's edge.
struct Averages {
  std::uint64_t across = 0;
  std::uint64_t rows = 0;
};
Averages AveragesOf(const JpegHeader& header) noexcept {
  if (header.components == 1) {
    return {(std::uint64_t{header.width} + 7) / 8, 1};
  }
  const std::uint64_t across = header.grayAcross;
  return {((header.width + (8 * across) - 1) / (8 * across)) * across, header.grayDown};
}

}  // namespace

std::uint64_t JpegReader::ScanBytesFor(const JpegHeader& header) noexcept {
  if (!header.progressive || RowBytesFor(header, JpegReduction::kEighth, JpegScans::kAll) == 0) {
    return 0;
  }
  const Averages averages = AveragesOf(header);
  // The arena can add up to alignof(std::max_align_t) bytes of padding before
  // each piece.
  constexpr std::uint64_t kPieces = 4 + kMostComponents;
  return (averages.across * averages.rows * sizeof(std::int16_t)) + sizeof(std::array<std::uint16_t, 64>) +
         sizeof(Scan) + kInputBytes + (std::uint64_t{header.components} * sizeof(Huffman)) +
         (kPieces * alignof(std::max_align_t));
}

JpegReader::JpegReader(std::span<std::uint8_t> rows, std::span<std::uint8_t> scans) noexcept
    : rowMemory_(rows), scanMemory_(scans.data(), scans.size()) {}

void JpegReader::Begin(core::ByteStore& file, RowSink* sink, JpegReduction reduction, JpegScans scans) noexcept {
  Reset(sink, reduction);
  file_ = &file;
  scansAsked_ = scans;
}

void JpegReader::Begin(core::ByteSource& source, RowSink* sink, JpegReduction reduction) noexcept {
  Reset(sink, reduction);
  source_ = &source;
}

void JpegReader::Reset(RowSink* sink, JpegReduction reduction) noexcept {
  source_ = nullptr;
  file_ = nullptr;
  scansAsked_ = JpegScans::kFirst;
  sink_ = sink;
  status_ = JpegStatus::kOk;
  stage_ = Stage::kStart;
  asked_ = reduction;
  reduction_ = JpegReduction::kNone;
  in_ = Input{};
  in_.data = input_.data();
  sawFF_ = false;
  scanMemory_.Reset();
  recorded_ = {};
  recording_ = false;
  scans_ = {};
  scanTotal_ = 0;
  scansLeftOut_ = 0;
  averagesLeftOut_ = false;
  steps_ = nullptr;
  averages_ = {};
  averagesAcross_ = 0;
  blocksAcross_ = 0;
  blocksDown_ = 0;
  blockRowsPerMcu_ = 1;
  otherScans_ = 0;
  scanAt_ = 0;
  unitX_ = 0;
  unitRow_ = 0;
  header_ = JpegHeader{};
  headerKnown_ = false;
  frameSeen_ = false;
  frameMarker_ = 0;
  adobeTransform_ = -1;
  restartInterval_ = 0;
  componentCount_ = 0;
  components_ = {};
  for (Huffman& table : huffman_) {
    table.defined = false;
  }
  quantizationDefined_ = {};
  segment_ = Segment::kPass;
  segmentLeft_ = 0;
  scanCount_ = 0;
  successive_ = 0;
  interleaved_ = false;
  ResetBits();
  blockSide_ = 8;
  bufferWidth_ = 0;
  rowsPerMcu_ = 0;
  outWidth_ = 0;
  outHeight_ = 0;
  rowsGiven_ = 0;
  rowsMade_ = 0;
  segmentsPassedOver_ = 0;
  scansPassedOver_ = 0;
  junkBytes_ = 0;
}

JpegStatus JpegReader::Read(core::ByteSource& source, RowSink* sink, JpegReduction reduction) noexcept {
  Begin(source, sink, reduction);
  while (Step()) {
  }
  return status_;
}

JpegStatus JpegReader::Read(core::ByteStore& file, RowSink* sink, JpegReduction reduction, JpegScans scans) noexcept {
  Begin(file, sink, reduction, scans);
  while (Step()) {
  }
  return status_;
}

bool JpegReader::Step() noexcept {
  switch (stage_) {
    case Stage::kStart:
      return ReadStart();
    case Stage::kMarker:
      return FindMarker();
    case Stage::kSegment:
      return ReadSegment();
    case Stage::kSkipScan:
      return SkipScan();
    case Stage::kDecode:
      return Decode();
    case Stage::kAverages:
      return DecodeAverages();
    case Stage::kBlocks:
      return DecodeBlocks();
    case Stage::kGive:
      return Give();
    case Stage::kDone:
      return false;
  }
  return false;
}

bool JpegReader::Fail(JpegStatus status) noexcept {
  status_ = status;
  stage_ = Stage::kDone;
  return false;
}

bool JpegReader::Finish() noexcept {
  stage_ = Stage::kDone;
  return false;
}

// ---- Bytes ----

bool JpegReader::Byte(std::uint8_t& out) noexcept {
  if (in_.at == in_.end) {
    if (in_.ended || in_.failed) {
      return false;
    }
    // End each read of a file at a multiple of the buffer's size. Then only the
    // first read at a new position covers part of a sector.
    const std::ptrdiff_t read = file_ != nullptr
                                    ? file_->ReadAt(in_.offset, {in_.data, in_.size - (in_.offset % in_.size)})
                                    : source_->Read({in_.data, kInputBytes});
    if (read < 0) {
      in_.failed = true;
      return false;
    }
    if (read == 0) {
      in_.ended = true;
      return false;
    }
    in_.at = 0;
    in_.end = static_cast<std::size_t>(read);
    in_.offset += static_cast<std::uint32_t>(read);
  }
  out = in_.data[in_.at++];
  return true;
}

bool JpegReader::Fill(std::span<std::uint8_t> dst) noexcept {
  for (std::uint8_t& byte : dst) {
    if (!Byte(byte)) {
      return Fail(in_.failed ? JpegStatus::kSourceFailed : JpegStatus::kTruncated);
    }
  }
  segmentLeft_ -= std::min(segmentLeft_, dst.size());
  return true;
}

void JpegReader::ReadThroughRows() noexcept {
  // The bytes to skip for the alignment that the card's driver needs.
  const std::size_t before =
      (kBufferAlignment - (reinterpret_cast<std::uintptr_t>(rowMemory_.data()) % kBufferAlignment)) % kBufferAlignment;
  if (rowMemory_.size() < before + (2 * kInputBytes)) {
    return;  // A buffer of whole sectors here would not be larger than input_.
  }
  // Drop the buffered bytes, and read them again into the new buffer.
  in_.offset -= static_cast<std::uint32_t>(in_.end - in_.at);
  in_.at = 0;
  in_.end = 0;
  in_.data = rowMemory_.data() + before;
  in_.size = std::min(kFileBytes, ((rowMemory_.size() - before) / kInputBytes) * kInputBytes);
}

// ---- Markers and segments ----

bool JpegReader::ReadStart() noexcept {
  std::array<std::uint8_t, 2> start{};
  for (std::uint8_t& byte : start) {
    if (!Byte(byte)) {
      return Fail(in_.failed ? JpegStatus::kSourceFailed : JpegStatus::kNotJpeg);
    }
  }
  if (start[0] != 0xFF || start[1] != kStartOfImage) {
    return Fail(JpegStatus::kNotJpeg);
  }
  stage_ = Stage::kMarker;
  return true;
}

bool JpegReader::FindMarker() noexcept {
  for (std::size_t count = 0; count < kSegmentBytes; ++count) {
    std::uint8_t byte = 0;
    if (!Byte(byte)) {
      return EndOfFile(frameSeen_ ? JpegStatus::kTruncated : JpegStatus::kBadHeader);
    }
    if (!sawFF_) {
      if (byte == 0xFF) {
        sawFF_ = true;
      } else {
        ++junkBytes_;
      }
      continue;
    }
    if (byte == 0xFF) {
      continue;  // A fill byte.
    }
    sawFF_ = false;
    if (byte == 0x00) {
      junkBytes_ += 2;
      continue;
    }
    return TakeMarker(byte);
  }
  return true;
}

bool JpegReader::EndOfFile(JpegStatus otherwise) noexcept {
  if (in_.failed) {
    return Fail(JpegStatus::kSourceFailed);
  }
  if (recording_) {
    return StartScans();
  }
  return Fail(otherwise);
}

bool JpegReader::SkipScan() noexcept {
  for (std::size_t count = 0; count < kSegmentBytes; ++count) {
    std::uint8_t byte = 0;
    if (!Byte(byte)) {
      return EndOfFile(JpegStatus::kTruncated);
    }
    if (!sawFF_) {
      sawFF_ = byte == 0xFF;
      continue;
    }
    if (byte == 0xFF) {
      continue;
    }
    sawFF_ = false;
    // A data byte 0xFF (stored with a 0 after it) and the restart markers are
    // part of the scan.
    if (byte == 0x00 || (byte >= kFirstRestart && byte <= kLastRestart)) {
      continue;
    }
    return TakeMarker(byte);
  }
  return true;
}

bool JpegReader::TakeMarker(std::uint8_t marker) noexcept {
  if (marker == kStartOfImage) {
    return Fail(JpegStatus::kBadMarker);
  }
  if (marker == kEndOfImage) {
    if (recording_) {
      return StartScans();
    }
    // The picture has ended without the scan that JpegReader decodes.
    return Fail(frameSeen_ ? JpegStatus::kTruncated : JpegStatus::kBadHeader);
  }
  if (marker == kTemporary || (marker >= kFirstRestart && marker <= kLastRestart)) {
    ++segmentsPassedOver_;
    stage_ = Stage::kMarker;
    return true;
  }
  std::array<std::uint8_t, 2> length{};
  for (std::uint8_t& byte : length) {
    if (!Byte(byte)) {
      return EndOfFile(JpegStatus::kTruncated);
    }
  }
  const std::size_t whole = core::LoadBe16(length);
  if (whole < 2) {
    return Fail(JpegStatus::kBadMarker);
  }
  segmentLeft_ = whole - 2;
  stage_ = Stage::kSegment;
  if (IsFrame(marker)) {
    segment_ = Segment::kFrame;
    frameMarker_ = marker;
  } else if (marker == kHuffmanTables) {
    segment_ = Segment::kHuffman;
  } else if (marker == kQuantizationTables) {
    segment_ = Segment::kQuantization;
  } else if (marker == kRestartInterval) {
    segment_ = Segment::kRestart;
  } else if (marker == kStartOfScan) {
    if (!frameSeen_) {
      return Fail(JpegStatus::kBadHeader);
    }
    segment_ = Segment::kScan;
  } else if (marker == kAdobe && !frameSeen_) {
    segment_ = Segment::kAdobe;
  } else {
    segment_ = Segment::kPass;
    ++segmentsPassedOver_;
  }
  return true;
}

bool JpegReader::ReadSegment() noexcept {
  switch (segment_) {
    case Segment::kPass: {
      const std::size_t count = std::min(segmentLeft_, kSegmentBytes);
      for (std::size_t i = 0; i < count; ++i) {
        std::uint8_t byte = 0;
        if (!Byte(byte)) {
          return Fail(in_.failed ? JpegStatus::kSourceFailed : JpegStatus::kTruncated);
        }
      }
      segmentLeft_ -= count;
      if (segmentLeft_ == 0) {
        stage_ = Stage::kMarker;
      }
      return true;
    }
    case Segment::kHuffman:
      return ReadHuffman();
    case Segment::kQuantization:
      return ReadQuantization();
    case Segment::kFrame:
      return ReadFrame(frameMarker_, segmentLeft_);
    case Segment::kScan:
      return ReadScan(segmentLeft_);
    case Segment::kRestart:
      return ReadRestartInterval(segmentLeft_);
    case Segment::kAdobe:
      return ReadAdobe(segmentLeft_);
  }
  return Fail(JpegStatus::kBadMarker);
}

bool JpegReader::ReadAdobe(std::size_t length) noexcept {
  // The segment holds "Adobe", a version, two words of flags, and the color
  // transform: 0 for RGB or CMYK, 1 for YCbCr, and 2 for YCCK.
  std::array<std::uint8_t, 12> body{};
  segment_ = Segment::kPass;
  if (length < body.size()) {
    return true;
  }
  if (!Fill(body)) {
    return false;
  }
  if (body[0] == 'A' && body[1] == 'd' && body[2] == 'o' && body[3] == 'b' && body[4] == 'e') {
    adobeTransform_ = body[11];
  }
  if (segmentLeft_ == 0) {
    stage_ = Stage::kMarker;
  }
  return true;
}

bool JpegReader::ReadRestartInterval(std::size_t length) noexcept {
  std::array<std::uint8_t, 2> body{};
  if (length != body.size()) {
    return Fail(JpegStatus::kBadMarker);
  }
  if (!Fill(body)) {
    return false;
  }
  restartInterval_ = core::LoadBe16(body);
  stage_ = Stage::kMarker;
  return true;
}

bool JpegReader::ReadHuffman() noexcept {
  if (segmentLeft_ == 0) {
    stage_ = Stage::kMarker;
    return true;
  }
  std::array<std::uint8_t, 17> head{};
  if (segmentLeft_ < head.size()) {
    return Fail(JpegStatus::kBadTable);
  }
  if (!Fill(head)) {
    return false;
  }
  const unsigned kind = head[0] >> 4U;
  const unsigned number = head[0] & 15U;
  if (kind > 1 || number > 3) {
    return Fail(JpegStatus::kBadTable);
  }
  std::size_t total = 0;
  for (std::size_t length = 1; length <= 16; ++length) {
    total += head[length];
  }
  if (total > 256 || total > segmentLeft_) {
    return Fail(JpegStatus::kBadTable);
  }
  Huffman& table = huffman_[(kind * 4) + number];
  table = Huffman{};
  recorded_[(kind * 4) + number] = nullptr;
  if (!Fill(std::span(table.values).first(total))) {
    return false;
  }
  // Assign the codes in order of length, and in increasing order within a
  // length (T.81 C.2). JPEG does not allow a code that is all ones.
  std::uint32_t code = 0;
  std::uint32_t at = 0;
  for (std::size_t length = 1; length <= 16; ++length) {
    const std::uint32_t count = head[length];
    table.largest[length] = -1;
    if (count > 0) {
      table.offset[length] = static_cast<std::int32_t>(at) - static_cast<std::int32_t>(code);
      if (length <= 8) {
        for (std::uint32_t i = 0; i < count; ++i) {
          const std::size_t first = std::size_t{code + i} << (8 - length);
          const std::size_t span = std::size_t{1} << (8 - length);
          for (std::size_t s = 0; s < span && first + s < 256; ++s) {
            table.fastLength[first + s] = static_cast<std::uint8_t>(length);
            table.fastValue[first + s] = table.values[std::size_t{at} + i];
          }
        }
      }
      code += count;
      at += count;
      if (code >= (1U << length)) {
        return Fail(JpegStatus::kBadTable);
      }
      table.largest[length] = static_cast<std::int32_t>(code - 1);
    }
    code <<= 1U;
  }
  table.defined = true;
  return true;
}

bool JpegReader::ReadQuantization() noexcept {
  if (segmentLeft_ == 0) {
    stage_ = Stage::kMarker;
    return true;
  }
  std::array<std::uint8_t, 1> head{};
  if (!Fill(head)) {
    return false;
  }
  const unsigned precision = head[0] >> 4U;
  const unsigned number = head[0] & 15U;
  if (precision > 1 || number > 3) {
    return Fail(JpegStatus::kBadTable);
  }
  const std::size_t size = precision == 0 ? 64 : 128;
  if (segmentLeft_ < size) {
    return Fail(JpegStatus::kBadTable);
  }
  std::array<std::uint8_t, 128> body{};
  if (!Fill(std::span(body).first(size))) {
    return false;
  }
  for (std::size_t k = 0; k < 64; ++k) {
    quantization_[number][k] = precision == 0 ? body[k] : core::LoadBe16(body, 2 * k);
  }
  quantizationDefined_[number] = true;
  return true;
}

bool JpegReader::ReadFrame(std::uint8_t marker, std::size_t length) noexcept {
  if (frameSeen_) {
    return Fail(JpegStatus::kBadHeader);
  }
  frameSeen_ = true;
  std::array<std::uint8_t, 6> head{};
  if (length < head.size()) {
    return Fail(JpegStatus::kBadHeader);
  }
  if (!Fill(head)) {
    return false;
  }
  const unsigned precision = head[0];
  const std::uint32_t height = core::LoadBe16(head, 1);
  const std::uint32_t width = core::LoadBe16(head, 3);
  const unsigned count = head[5];
  if (count == 0 || length != head.size() + (3 * std::size_t{count}) || width == 0) {
    return Fail(JpegStatus::kBadHeader);
  }
  for (unsigned i = 0; i < count; ++i) {
    std::array<std::uint8_t, 3> entry{};
    if (!Fill(entry)) {
      return false;
    }
    const unsigned across = entry[1] >> 4U;
    const unsigned down = entry[1] & 15U;
    if (across < 1 || across > 4 || down < 1 || down > 4 || entry[2] > 3) {
      return Fail(JpegStatus::kBadHeader);
    }
    if (i < kMostComponents) {
      for (unsigned j = 0; j < i; ++j) {
        if (components_[j].id == entry[0]) {
          return Fail(JpegStatus::kBadHeader);
        }
      }
      components_[i] =
          Component{entry[0], static_cast<std::uint8_t>(across), static_cast<std::uint8_t>(down), entry[2]};
    }
  }
  if (precision != 8 && precision != 12 && precision != 16) {
    return Fail(JpegStatus::kBadHeader);
  }
  componentCount_ = static_cast<std::uint8_t>(std::min<unsigned>(count, kMostComponents));
  header_.width = width;
  header_.height = height;
  header_.components = static_cast<std::uint8_t>(count);
  header_.progressive = IsProgressiveFrame(marker);
  header_.grayAcross = components_[0].across;
  header_.grayDown = components_[0].down;
  if (count > 1) {
    header_.colourAcross = components_[1].across;
    header_.colourDown = components_[1].down;
  }
  headerKnown_ = true;

  bool unsupported = (marker != 0xC0 && marker != 0xC1 && marker != 0xC2) || precision != 8 || height == 0 ||
                     (count != 1 && count != 3);
  if (count == 3) {
    const bool namedRgb = components_[0].id == 'R' && components_[1].id == 'G' && components_[2].id == 'B';
    unsupported = unsupported || adobeTransform_ == 0 || namedRgb;
    for (unsigned i = 1; i < 3; ++i) {
      unsupported =
          unsupported || components_[i].across > components_[0].across || components_[i].down > components_[0].down;
    }
  }
  if (unsupported) {
    return Fail(JpegStatus::kUnsupported);
  }
  reduction_ = ReductionTaken(header_, asked_, scansAsked_);
  outWidth_ = WidthAt(header_, asked_, scansAsked_);
  outHeight_ = HeightAt(header_, asked_, scansAsked_);
  if (sink_ == nullptr) {
    return Finish();
  }
  if (RowBytesFor(header_, asked_, scansAsked_) > rowMemory_.size()) {
    return Fail(JpegStatus::kNoRoom);
  }
  if (header_.progressive && scansAsked_ == JpegScans::kAll) {
    const Averages averages = AveragesOf(header_);
    if (ScanBytesFor(header_) > scanMemory_.Capacity()) {
      return Fail(JpegStatus::kNoRoom);
    }
    averages_ = scanMemory_.AllocateArray<std::int16_t>(static_cast<std::size_t>(averages.across * averages.rows));
    if (averages_.empty()) {
      return Fail(JpegStatus::kNoRoom);
    }
    averagesAcross_ = static_cast<std::uint32_t>(averages.across);
    blockRowsPerMcu_ = static_cast<std::uint32_t>(averages.rows);
    recording_ = true;
    ReadThroughRows();
  }
  stage_ = Stage::kMarker;
  return true;
}

bool JpegReader::ReadScan(std::size_t length) noexcept {
  std::array<std::uint8_t, 1> head{};
  if (length < 1) {
    return Fail(JpegStatus::kBadScan);
  }
  if (!Fill(head)) {
    return false;
  }
  const unsigned count = head[0];
  if (count < 1 || count > kMostComponents || length != 4 + (2 * std::size_t{count})) {
    return Fail(JpegStatus::kBadScan);
  }
  bool hasGray = false;
  unsigned blocks = 0;
  for (unsigned i = 0; i < count; ++i) {
    std::array<std::uint8_t, 2> entry{};
    if (!Fill(entry)) {
      return false;
    }
    unsigned found = kMostComponents;
    for (unsigned j = 0; j < componentCount_; ++j) {
      if (components_[j].id == entry[0]) {
        found = j;
      }
    }
    if (found == kMostComponents || (entry[1] >> 4U) > 3 || (entry[1] & 15U) > 3) {
      return Fail(JpegStatus::kBadScan);
    }
    for (unsigned j = 0; j < i; ++j) {
      if (scanComponents_[j] == found) {
        return Fail(JpegStatus::kBadScan);
      }
    }
    scanComponents_[i] = static_cast<std::uint8_t>(found);
    components_[found].dcTable = static_cast<std::uint8_t>(entry[1] >> 4U);
    components_[found].acTable = static_cast<std::uint8_t>(entry[1] & 15U);
    hasGray = hasGray || found == 0;
    blocks += std::uint32_t{components_[found].across} * components_[found].down;
  }
  std::array<std::uint8_t, 3> tail{};
  if (!Fill(tail)) {
    return false;
  }
  scanCount_ = static_cast<std::uint8_t>(count);
  const unsigned start = tail[0];
  const unsigned end = tail[1];
  const unsigned high = tail[2] >> 4U;
  const unsigned low = tail[2] & 15U;
  if (count > 1 && blocks > kMostBlocksPerMcu) {
    return Fail(JpegStatus::kBadScan);
  }
  if (header_.progressive) {
    if (start > end || end > 63 || (start == 0 && end != 0) || (start > 0 && count != 1) || high > 13 || low > 13) {
      return Fail(JpegStatus::kBadScan);
    }
  }
  if (recording_) {
    return RecordScan(count, start, end, high, low);
  }
  // Decode the first scan that holds Y, or in a progressive picture, the first
  // bits of Y's averages. Skip every other scan.
  const bool wanted = hasGray && (!header_.progressive || (start == 0 && high == 0));
  if (!wanted) {
    ++scansPassedOver_;
    sawFF_ = false;
    stage_ = Stage::kSkipScan;
    return true;
  }
  successive_ = static_cast<std::uint8_t>(header_.progressive ? low : 0);
  for (unsigned i = 0; i < count; ++i) {
    const Component& component = components_[scanComponents_[i]];
    if (!huffman_[component.dcTable].defined || (!header_.progressive && !huffman_[4 + component.acTable].defined)) {
      return Fail(JpegStatus::kBadScan);
    }
  }
  if (!quantizationDefined_[components_[0].table]) {
    return Fail(JpegStatus::kBadScan);
  }
  return StartRows();
}

// ---- Rows ----

bool JpegReader::StartRows() noexcept {
  blockSide_ = 8 / std::uint32_t{std::to_underlying(reduction_)};
  interleaved_ = scanCount_ > 1;
  const Component& gray = components_[0];
  if (interleaved_) {
    // No component has larger sampling factors than Y, so Y's factors set the
    // size of an MCU.
    mcusAcross_ = (header_.width + (8U * gray.across) - 1) / (8U * gray.across);
    mcusDown_ = (header_.height + (8U * gray.down) - 1) / (8U * gray.down);
    bufferWidth_ = mcusAcross_ * gray.across * blockSide_;
    rowsPerMcu_ = gray.down * blockSide_;
  } else {
    mcusAcross_ = (header_.width + 7) / 8;
    mcusDown_ = (header_.height + 7) / 8;
    bufferWidth_ = mcusAcross_ * blockSide_;
    rowsPerMcu_ = blockSide_;
  }
  if (std::uint64_t{bufferWidth_} * rowsPerMcu_ > rowMemory_.size()) {
    return Fail(JpegStatus::kNoRoom);
  }
  for (Component& component : components_) {
    component.last = 0;
  }
  mcuX_ = 0;
  mcuY_ = 0;
  mcusToRestart_ = restartInterval_;
  nextRestart_ = 0;
  ResetBits();
  stage_ = Stage::kDecode;
  return true;
}

bool JpegReader::Decode() noexcept {
  for (std::size_t count = 0; count < kMcusPerStep; ++count) {
    if (!DecodeMcu()) {
      return false;
    }
    if (++mcuX_ == mcusAcross_) {
      mcuX_ = 0;
      ++mcuY_;
      rowsMade_ = std::min(outHeight_, rowsMade_ + rowsPerMcu_);
      stage_ = Stage::kGive;
      return true;
    }
  }
  return true;
}

bool JpegReader::Give() noexcept {
  const std::uint32_t inRow = rowsGiven_ - ((mcuY_ - 1) * rowsPerMcu_);
  sink_->Row(rowsGiven_,
             std::span<const std::uint8_t>(rowMemory_.data() + (std::size_t{inRow} * bufferWidth_), outWidth_));
  ++rowsGiven_;
  if (rowsGiven_ == outHeight_) {
    return Finish();
  }
  if (rowsGiven_ == rowsMade_) {
    stage_ = recording_ ? Stage::kAverages : Stage::kDecode;
  }
  return true;
}

bool JpegReader::DecodeMcu() noexcept {
  if (restartInterval_ != 0) {
    if (mcusToRestart_ == 0) {
      const JpegStatus restarted = Restart(nextRestart_);
      if (restarted != JpegStatus::kOk) {
        return Fail(restarted);
      }
      for (Component& component : components_) {
        component.last = 0;
      }
      mcusToRestart_ = restartInterval_;
    }
    --mcusToRestart_;
  }
  bool decoded = true;
  if (interleaved_) {
    for (unsigned i = 0; i < scanCount_ && decoded; ++i) {
      Component& component = components_[scanComponents_[i]];
      const bool gray = scanComponents_[i] == 0;
      for (unsigned down = 0; down < component.down && decoded; ++down) {
        for (unsigned across = 0; across < component.across && decoded; ++across) {
          decoded = header_.progressive ? DecodeAverage(component, gray) : DecodeBlock(component, gray);
          if (decoded && gray) {
            MakePixels((mcuX_ * component.across) + across, down);
          }
        }
      }
    }
  } else {
    Component& gray = components_[0];
    decoded = header_.progressive ? DecodeAverage(gray, true) : DecodeBlock(gray, true);
    if (decoded) {
      MakePixels(mcuX_, 0);
    }
  }
  return Check(decoded);
}

bool JpegReader::Check(bool decoded) noexcept {
  if (in_.failed) {
    return Fail(JpegStatus::kSourceFailed);
  }
  if (in_.ranOut) {
    // The data is truncated if the file or the picture ends there. It is
    // invalid if another marker follows.
    return Fail(in_.dataMarker == 0 || in_.dataMarker == kEndOfImage ? JpegStatus::kTruncated : JpegStatus::kBadData);
  }
  return decoded || Fail(JpegStatus::kBadData);
}

bool JpegReader::DecodeBlock(Component& component, bool wanted) noexcept {
  const std::int32_t size = DecodeValue(huffman_[component.dcTable]);
  if (size < 0 || size > 11) {
    return false;
  }
  component.last = std::clamp<std::int32_t>(component.last + ReceiveExtend(static_cast<unsigned>(size)), -kMostAverage,
                                            kMostAverage);
  const std::array<std::uint16_t, 64>& steps = quantization_[component.table];
  if (wanted) {
    block_.fill(0);
    block_[0] = Clamp(std::int64_t{component.last} * steps[0], kMostCoefficient);
    acSeen_ = false;
    lastAcross_ = 0;
    lastDown_ = 0;
  }
  // An eighth of the size needs only the average.
  const bool keep = wanted && blockSide_ > 1;
  const Huffman& ac = huffman_[4 + component.acTable];
  for (std::uint32_t k = 1; k < 64;) {
    const std::int32_t value = DecodeValue(ac);
    if (value < 0) {
      return false;
    }
    const std::uint32_t run = static_cast<std::uint32_t>(value) >> 4U;
    const std::uint32_t bits = static_cast<std::uint32_t>(value) & 15U;
    if (bits == 0) {
      if (run != 15) {
        break;  // The rest of the block is 0.
      }
      k += 16;
      continue;
    }
    k += run;
    if (k > 63 || bits > 10) {
      return false;
    }
    const std::int32_t coefficient = ReceiveExtend(bits);
    if (keep) {
      const std::uint8_t at = kNatural[k];
      block_[at] = Clamp(std::int64_t{coefficient} * steps[k], kMostCoefficient);
      acSeen_ = true;
      lastAcross_ = std::max<std::uint32_t>(lastAcross_, at & 7U);
      lastDown_ = std::max<std::uint32_t>(lastDown_, at >> 3U);
    }
    ++k;
  }
  return true;
}

bool JpegReader::DecodeAverage(Component& component, bool wanted) noexcept {
  const std::int32_t size = DecodeValue(huffman_[component.dcTable]);
  if (size < 0 || size > 11) {
    return false;
  }
  component.last = std::clamp<std::int32_t>(component.last + ReceiveExtend(static_cast<unsigned>(size)), -kMostAverage,
                                            kMostAverage);
  if (wanted) {
    const std::int64_t average =
        std::int64_t{component.last} * static_cast<std::int64_t>(std::uint64_t{1} << successive_);
    block_[0] = Clamp(average * quantization_[component.table][0], kMostCoefficient);
    acSeen_ = false;
  }
  return true;
}

void JpegReader::MakePixels(std::uint32_t blockX, std::uint32_t blockY) noexcept {
  const std::size_t side = blockSide_;
  std::uint8_t* out = rowMemory_.data() + (std::size_t{blockY} * side * bufferWidth_) + (std::size_t{blockX} * side);
  if (!acSeen_ || side == 1) {
    // Without other coefficients, every pixel has the block's average.
    const std::uint8_t pixel = ToPixel(ShiftDown(block_[0] + 4, 3));
    for (std::size_t y = 0; y < side; ++y) {
      std::fill_n(out + (y * bufferWidth_), side, pixel);
    }
    return;
  }
  if (side == 8) {
    WholeBlock(block_, work_, out, bufferWidth_);
  } else if (side == 4) {
    Transform<4>(block_, work_, kHalf, lastAcross_, lastDown_, out, bufferWidth_);
  } else {
    Transform<2>(block_, work_, kQuarter, lastAcross_, lastDown_, out, bufferWidth_);
  }
}

JpegStatus JpegReader::Restart(std::uint8_t& next) noexcept {
  // Only the padding bits of the last byte can come before the marker.
  if (in_.bitCount - in_.zeroBits >= 8) {
    return JpegStatus::kBadData;
  }
  if (!in_.dataEnded) {
    in_.bits = 0;
    in_.bitCount = 0;
    in_.zeroBits = 0;
    MoreBits();
  }
  if (in_.failed) {
    return JpegStatus::kSourceFailed;
  }
  if (!in_.dataEnded) {
    return JpegStatus::kBadData;
  }
  if (in_.dataMarker == 0 || in_.dataMarker == kEndOfImage) {
    return JpegStatus::kTruncated;
  }
  if (in_.dataMarker != kFirstRestart + next) {
    return JpegStatus::kBadData;
  }
  next = static_cast<std::uint8_t>((next + 1U) & 7U);
  ResetBits();
  return JpegStatus::kOk;
}

// ---- Every scan of a progressive picture ----

bool JpegReader::RecordScan(unsigned count, unsigned start, unsigned end, unsigned high, unsigned low) noexcept {
  const auto skip = [this]() noexcept {
    sawFF_ = false;
    stage_ = Stage::kSkipScan;
    return true;
  };
  const auto leaveOut = [this, &skip, start, high]() noexcept {
    ++scansLeftOut_;
    averagesLeftOut_ = averagesLeftOut_ || (start == 0 && high == 0);
    return skip();
  };
  bool hasGray = false;
  for (unsigned i = 0; i < count; ++i) {
    hasGray = hasGray || scanComponents_[i] == 0;
  }
  // An eighth of the size needs only the averages.
  if (!hasGray || (start > 0 && reduction_ == JpegReduction::kEighth)) {
    ++scansPassedOver_;
    return skip();
  }
  // A scan of first bits of averages needs a table for each component, and a
  // scan of other coefficients needs one. A scan that refines averages has no
  // Huffman codes.
  std::array<std::size_t, kMostComponents> tables{};
  std::size_t tableCount = 0;
  if (start > 0) {
    tables[tableCount++] = 4U + components_[0].acTable;
  } else if (high == 0) {
    for (unsigned i = 0; i < count; ++i) {
      tables[tableCount++] = components_[scanComponents_[i]].dcTable;
    }
  }
  for (std::size_t i = 0; i < tableCount; ++i) {
    if (!huffman_[tables[i]].defined) {
      return Fail(JpegStatus::kBadScan);
    }
  }
  if (!quantizationDefined_[components_[0].table]) {
    return Fail(JpegStatus::kBadScan);
  }
  // After a scan that JpegReader left out, leave out every later scan too. It
  // can refine coefficients from the missing scan.
  if (scansLeftOut_ > 0 || scanTotal_ == kMostScans) {
    return leaveOut();
  }
  // The most memory that this scan can need, including padding for alignment.
  // StartScans() allocates the scans' buffers only after the last scan, so keep
  // enough memory free for the smallest buffer for each scan.
  std::size_t needed = sizeof(Scan) + alignof(Scan) + ((scanTotal_ + 1) * kInputBytes) + kBufferAlignment;
  if (steps_ == nullptr) {
    needed += sizeof(*steps_) + alignof(std::uint16_t);
  }
  for (std::size_t i = 0; i < tableCount; ++i) {
    needed += recorded_[tables[i]] == nullptr ? sizeof(Huffman) + alignof(Huffman) : 0;
  }
  if (scanMemory_.Remaining() < needed) {
    return leaveOut();
  }
  if (steps_ == nullptr) {
    steps_ = scanMemory_.Create<std::array<std::uint16_t, 64>>(quantization_[components_[0].table]);
  }
  Scan* scan = scanMemory_.Create<Scan>();
  bool room = steps_ != nullptr && scan != nullptr;
  for (std::size_t i = 0; i < tableCount && room; ++i) {
    if (recorded_[tables[i]] == nullptr) {
      recorded_[tables[i]] = scanMemory_.Create<Huffman>(huffman_[tables[i]]);
    }
    scan->tables[i] = recorded_[tables[i]];
    room = scan->tables[i] != nullptr;
  }
  if (!room) {
    return leaveOut();
  }
  // The scan's data begins at the next byte in the buffer.
  scan->in.offset = in_.offset - static_cast<std::uint32_t>(in_.end - in_.at);
  scan->count = static_cast<std::uint8_t>(count);
  for (unsigned i = 0; i < count; ++i) {
    scan->components[i] = scanComponents_[i];
  }
  scan->start = static_cast<std::uint8_t>(start);
  scan->end = static_cast<std::uint8_t>(end);
  scan->high = static_cast<std::uint8_t>(high);
  scan->low = static_cast<std::uint8_t>(low);
  scan->restartInterval = restartInterval_;
  scan->toRestart = restartInterval_;
  scans_[scanTotal_++] = scan;
  return skip();
}

bool JpegReader::StartScans() noexcept {
  // Without the first bits of Y's averages, the other scans give no usable
  // picture.
  bool averagesGiven = false;
  for (std::uint32_t i = 0; i < scanTotal_; ++i) {
    averagesGiven = averagesGiven || (scans_[i]->start == 0 && scans_[i]->high == 0);
  }
  if (!averagesGiven) {
    return Fail(averagesLeftOut_ ? JpegStatus::kNoRoom : JpegStatus::kTruncated);
  }
  // Divide the remaining memory into equal buffers of whole sectors. Larger
  // buffers need fewer reads of the card.
  const std::size_t left = scanMemory_.Remaining() - std::min(scanMemory_.Remaining(), kBufferAlignment);
  const std::size_t each = std::min<std::size_t>(kFileBytes, ((left / scanTotal_) / kInputBytes) * kInputBytes);
  for (std::uint32_t i = 0; i < scanTotal_; ++i) {
    scans_[i]->in.data = each == 0 ? nullptr : static_cast<std::uint8_t*>(scanMemory_.Allocate(each, kBufferAlignment));
    scans_[i]->in.size = each;
    if (scans_[i]->in.data == nullptr) {
      return Fail(JpegStatus::kNoRoom);
    }
  }
  blockSide_ = 8 / std::uint32_t{std::to_underlying(reduction_)};
  blocksAcross_ = (header_.width + 7) / 8;
  blocksDown_ = (header_.height + 7) / 8;
  // The rows need only the blocks that cover the picture, which are the blocks
  // in a scan of Y alone. Only averages_ also holds the rest of the last MCU.
  bufferWidth_ = blocksAcross_ * blockSide_;
  rowsPerMcu_ = blockRowsPerMcu_ * blockSide_;
  mcusAcross_ = averagesAcross_ / (componentCount_ == 1 ? 1U : components_[0].across);
  mcusDown_ = (blocksDown_ + blockRowsPerMcu_ - 1) / blockRowsPerMcu_;
  if (std::uint64_t{bufferWidth_} * rowsPerMcu_ > rowMemory_.size()) {
    return Fail(JpegStatus::kNoRoom);
  }
  std::ranges::fill(averages_, std::int16_t{0});
  mcuY_ = 0;
  scanAt_ = 0;
  unitX_ = 0;
  unitRow_ = 0;
  otherScans_ = 0;
  for (std::uint32_t i = 0; i < scanTotal_; ++i) {
    otherScans_ += scans_[i]->start != 0 ? 1U : 0U;
  }
  in_ = Input{};
  stage_ = Stage::kAverages;
  return true;
}

bool JpegReader::RestartScan(Scan& scan) noexcept {
  if (scan.restartInterval == 0) {
    return true;
  }
  if (scan.toRestart == 0) {
    const JpegStatus restarted = Restart(scan.nextRestart);
    if (restarted != JpegStatus::kOk) {
      return Fail(restarted);
    }
    scan.last = {};
    scan.endOfBand = 0;
    scan.toRestart = scan.restartInterval;
  }
  --scan.toRestart;
  return true;
}

bool JpegReader::DecodeAverages() noexcept {
  while (scanAt_ < scanTotal_ && scans_[scanAt_]->start != 0) {
    ++scanAt_;
  }
  if (scanAt_ == scanTotal_) {
    scanAt_ = 0;
    unitX_ = 0;
    unitRow_ = 0;
    stage_ = Stage::kBlocks;
    return true;
  }
  Scan& scan = *scans_[scanAt_];
  // A scan of Y alone stores Y's blocks row by row. A scan of several
  // components stores MCUs, which can have more than one row of Y's blocks.
  const bool together = scan.count > 1;
  const std::uint32_t across = together ? mcusAcross_ : blocksAcross_;
  const std::uint32_t rows = together ? 1 : std::min(blockRowsPerMcu_, blocksDown_ - (mcuY_ * blockRowsPerMcu_));
  std::size_t blocksPerUnit = 1;
  if (together) {
    blocksPerUnit = 0;
    for (unsigned i = 0; i < scan.count; ++i) {
      const Component& component = components_[scan.components[i]];
      blocksPerUnit += std::size_t{component.across} * component.down;
    }
  }
  in_ = scan.in;
  for (std::size_t blocks = 0; blocks == 0 || blocks + blocksPerUnit <= kScanBlocksPerStep; blocks += blocksPerUnit) {
    if (!DecodeAverageUnit(scan, unitX_, unitRow_)) {
      return false;
    }
    if (++unitX_ == across) {
      unitX_ = 0;
      if (++unitRow_ == rows) {
        unitRow_ = 0;
        ++scanAt_;
        break;
      }
    }
  }
  scan.in = in_;
  return true;
}

bool JpegReader::DecodeAverageUnit(Scan& scan, std::uint32_t unitX, std::uint32_t unitRow) noexcept {
  if (!RestartScan(scan)) {
    return false;
  }
  const bool together = scan.count > 1;
  bool decoded = true;
  for (unsigned i = 0; i < scan.count && decoded; ++i) {
    const Component& component = components_[scan.components[i]];
    const bool gray = scan.components[i] == 0;
    const std::uint32_t blocksAcross = together ? component.across : 1;
    const std::uint32_t blocksDown = together ? component.down : 1;
    for (std::uint32_t down = 0; down < blocksDown && decoded; ++down) {
      for (std::uint32_t across = 0; across < blocksAcross && decoded; ++across) {
        const std::size_t at =
            (std::size_t{unitRow + down} * averagesAcross_) + (std::size_t{unitX} * blocksAcross) + across;
        if (scan.high != 0) {
          if (Bit() && gray) {
            // The scan stores one bit of the average in two's complement.
            const std::uint32_t bits = static_cast<std::uint16_t>(averages_[at]) | (1U << scan.low);
            averages_[at] = static_cast<std::int16_t>(static_cast<std::uint16_t>(bits));
          }
          continue;
        }
        const std::int32_t size = DecodeValue(*scan.tables[i]);
        if (size < 0 || size > 11) {
          decoded = false;
          break;
        }
        scan.last[i] = std::clamp<std::int32_t>(scan.last[i] + ReceiveExtend(static_cast<unsigned>(size)),
                                                -kMostAverage, kMostAverage);
        if (gray) {
          averages_[at] = static_cast<std::int16_t>(Clamp(
              std::int64_t{scan.last[i]} * static_cast<std::int64_t>(std::uint64_t{1} << scan.low), kMostAverage));
        }
      }
    }
  }
  return Check(decoded);
}

bool JpegReader::DecodeBlocks() noexcept {
  const std::uint32_t rows = std::min(blockRowsPerMcu_, blocksDown_ - (mcuY_ * blockRowsPerMcu_));
  // JpegReader decodes each block of Y once from every one of these scans.
  const std::size_t each = std::max<std::size_t>(otherScans_, 1);
  for (std::size_t blocks = 0; blocks == 0 || blocks + each <= kScanBlocksPerStep; blocks += each) {
    if (!FinishBlock(unitX_, unitRow_)) {
      return false;
    }
    if (++unitX_ == blocksAcross_) {
      unitX_ = 0;
      if (++unitRow_ == rows) {
        unitRow_ = 0;
        ++mcuY_;
        rowsMade_ = std::min(outHeight_, rowsMade_ + rowsPerMcu_);
        stage_ = Stage::kGive;
        return true;
      }
    }
  }
  return true;
}

bool JpegReader::FinishBlock(std::uint32_t blockX, std::uint32_t blockRow) noexcept {
  // The previous block has no values after scannedTo_, so clear only up to
  // there.
  std::fill_n(scanned_.begin(), scannedTo_ + 1, 0);
  scannedTo_ = 0;
  scanned_[0] = averages_[(std::size_t{blockRow} * averagesAcross_) + blockX];
  for (std::uint32_t i = 0; i < scanTotal_; ++i) {
    Scan& scan = *scans_[i];
    if (scan.start == 0) {
      continue;
    }
    // Within an end-of-band run, a scan of first bits has no data for the
    // block. A scan that refines has only one bit for each coefficient that
    // already has a value, so it has no data if all the coefficients in its
    // range are 0. With restart markers, RestartScan() must still count the
    // block.
    if (scan.endOfBand > 0 && scan.restartInterval == 0 && (scan.high == 0 || scannedTo_ < scan.start)) {
      --scan.endOfBand;
      continue;
    }
    in_ = scan.in;
    if (!RestartScan(scan) || !Check(scan.high == 0 ? DecodeFirstBits(scan) : DecodeRefinement(scan))) {
      return false;
    }
    scan.in = in_;
  }
  block_.fill(0);
  block_[0] = Clamp(std::int64_t{scanned_[0]} * (*steps_)[0], kMostCoefficient);
  acSeen_ = false;
  lastAcross_ = 0;
  lastDown_ = 0;
  for (std::size_t k = 1; k <= scannedTo_; ++k) {
    if (scanned_[k] != 0) {
      const std::uint8_t at = kNatural[k];
      block_[at] = Clamp(std::int64_t{scanned_[k]} * (*steps_)[k], kMostCoefficient);
      acSeen_ = true;
      lastAcross_ = std::max<std::uint32_t>(lastAcross_, at & 7U);
      lastDown_ = std::max<std::uint32_t>(lastDown_, at >> 3U);
    }
  }
  MakePixels(blockX, blockRow);
  return true;
}

// Follows T.81 G.1.2.2.
bool JpegReader::DecodeFirstBits(Scan& scan) noexcept {
  if (scan.endOfBand > 0) {
    --scan.endOfBand;
    return true;
  }
  const Huffman& table = *scan.tables[0];
  for (std::uint32_t k = scan.start; k <= scan.end;) {
    const std::int32_t value = DecodeValue(table);
    if (value < 0) {
      return false;
    }
    const std::uint32_t run = static_cast<std::uint32_t>(value) >> 4U;
    const std::uint32_t bits = static_cast<std::uint32_t>(value) & 15U;
    if (bits == 0) {
      if (run == 15) {
        k += 16;
        continue;
      }
      // An end-of-band run: this block and the next ones have no more
      // coefficients in this scan. The run has 2^run blocks, plus the number in
      // the next `run` bits.
      scan.endOfBand = (1U << run) - 1U;
      if (run > 0) {
        scan.endOfBand += PeekBits(run);
        SkipBits(run);
      }
      break;
    }
    k += run;
    if (k > scan.end || bits > 10) {
      return false;
    }
    scanned_[k] = ReceiveExtend(bits) * static_cast<std::int32_t>(1U << scan.low);
    scannedTo_ = std::max(scannedTo_, k);
    ++k;
  }
  return true;
}

// Follows T.81 G.1.2.3. The scan has one bit for each coefficient that already
// has a value, and a set bit increases its magnitude. Between these bits, the
// scan's codes give a first value to other coefficients.
bool JpegReader::DecodeRefinement(Scan& scan) noexcept {
  const std::uint32_t bit = 1U << scan.low;
  const auto plus = static_cast<std::int32_t>(bit);
  const auto refine = [this, bit, plus](std::int32_t& coefficient) noexcept {
    if (Bit() && (static_cast<std::uint32_t>(coefficient) & bit) == 0) {
      coefficient += coefficient >= 0 ? plus : -plus;
    }
  };
  std::uint32_t k = scan.start;
  if (scan.endOfBand == 0) {
    const Huffman& table = *scan.tables[0];
    for (; k <= scan.end; ++k) {
      const std::int32_t value = DecodeValue(table);
      if (value < 0) {
        return false;
      }
      std::uint32_t run = static_cast<std::uint32_t>(value) >> 4U;
      const std::uint32_t bits = static_cast<std::uint32_t>(value) & 15U;
      std::int32_t fresh = 0;
      if (bits != 0) {
        if (bits != 1) {
          return false;
        }
        fresh = Bit() ? plus : -plus;
      } else if (run != 15) {
        // An end-of-band run, as in DecodeFirstBits(). Here, endOfBand also
        // counts the current block.
        scan.endOfBand = 1U << run;
        if (run > 0) {
          scan.endOfBand += PeekBits(run);
          SkipBits(run);
        }
        break;
      }
      // Skip `run` coefficients that are 0, and stop at the next 0. Refine the
      // coefficients with a value on the way. All coefficients after scannedTo_
      // are 0.
      for (; k <= scan.end; ++k) {
        if (k > scannedTo_) {
          k += run;
          break;
        }
        if (scanned_[k] != 0) {
          refine(scanned_[k]);
        } else if (run == 0) {
          break;
        } else {
          --run;
        }
      }
      if (fresh != 0) {
        if (k > scan.end) {
          return false;
        }
        scanned_[k] = fresh;
        scannedTo_ = std::max(scannedTo_, k);
      }
    }
  }
  if (scan.endOfBand > 0) {
    const std::uint32_t last = std::min<std::uint32_t>(scan.end, scannedTo_);
    for (; k <= last; ++k) {
      if (scanned_[k] != 0) {
        refine(scanned_[k]);
      }
    }
    --scan.endOfBand;
  }
  return true;
}

// ---- Bits ----

void JpegReader::ResetBits() noexcept {
  in_.bits = 0;
  in_.bitCount = 0;
  in_.zeroBits = 0;
  in_.dataEnded = false;
  in_.dataMarker = 0;
  in_.ranOut = false;
}

void JpegReader::MoreBits() noexcept {
  while (in_.bitCount <= 24) {
    std::uint8_t byte = 0;
    if (!in_.dataEnded) {
      if (!Byte(byte)) {
        in_.dataEnded = true;
        in_.dataMarker = 0;
      } else if (byte == 0xFF) {
        std::uint8_t next = 0xFF;
        bool more = true;
        for (std::size_t fill = 0; next == 0xFF && more && fill <= kMostFillBytes; ++fill) {
          more = Byte(next);
        }
        if (!more) {
          in_.dataEnded = true;
          in_.dataMarker = 0;
        } else if (next != 0x00) {
          // This is a marker, or 0xFF after too many fill bytes. Check()
          // reports either as invalid data if the block needs more bits, unless
          // the marker is the end of the picture.
          in_.dataEnded = true;
          in_.dataMarker = next;
        }
      }
    }
    if (in_.dataEnded) {
      byte = 0;
      in_.zeroBits += 8;
    }
    in_.bits |= std::uint32_t{byte} << (24U - in_.bitCount);
    in_.bitCount += 8;
  }
}

std::uint32_t JpegReader::PeekBits(unsigned count) noexcept {
  if (in_.bitCount < count) {
    MoreBits();
  }
  return in_.bits >> (32U - count);
}

void JpegReader::SkipBits(unsigned count) noexcept {
  const unsigned real = in_.bitCount - in_.zeroBits;
  if (count > real) {
    in_.ranOut = true;
    in_.zeroBits -= count - real;
  }
  in_.bits <<= count;
  in_.bitCount -= count;
}

bool JpegReader::Bit() noexcept {
  const bool bit = PeekBits(1) != 0;
  SkipBits(1);
  return bit;
}

std::int32_t JpegReader::ReceiveExtend(unsigned count) noexcept {
  if (count == 0) {
    return 0;
  }
  const std::uint32_t bits = PeekBits(count);
  SkipBits(count);
  // Values in the lower half of the range are negative (T.81 F.2.2.1).
  const auto value = static_cast<std::int32_t>(bits);
  if (bits < (1U << (count - 1))) {
    return value - static_cast<std::int32_t>((1U << count) - 1U);
  }
  return value;
}

std::int32_t JpegReader::DecodeValue(const Huffman& table) noexcept {
  const std::uint32_t first = PeekBits(8);
  if (table.fastLength[first] != 0) {
    SkipBits(table.fastLength[first]);
    return table.fastValue[first];
  }
  const std::uint32_t next = PeekBits(16);
  for (unsigned length = 9; length <= 16; ++length) {
    const auto code = static_cast<std::int32_t>(next >> (16U - length));
    if (code <= table.largest[length]) {
      SkipBits(length);
      const std::int32_t index = table.offset[length] + code;
      return table.values[static_cast<std::size_t>(index)];
    }
  }
  return -1;
}

}  // namespace bn::draw
