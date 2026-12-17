#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_source.h"
#include "draw/row_sink.h"

// Reads a JPEG picture, as ITU-T T.81 defines it.
//
// The JPEG reader reads a picture from a ByteSource a piece at a time and never
// holds the whole picture in memory. It reads the header first, which holds the
// picture's size and kind, and then, if the caller wants them, the rows, top
// first, passing each row to a RowSink. It keeps one MCU row of the picture:
// the 8 to 32 rows of pixels that it decodes together at full size, and fewer
// when it decodes the picture smaller.
//
// Supported pictures:
//
//   - Baseline and extended pictures, with Huffman coding and 8 bits per
//     sample: grayscale (one component) and YCbCr color (three), with any
//     sampling the standard allows, in one scan or in several.
//   - Progressive pictures, by their first scan alone (below).
//   - Restart markers.
//
// The output is 8-bit gray, one byte per pixel, from black (0) to white (255).
// A JPEG's gray is its first component, Y, which is 0.299 of red, 0.587 of
// green and 0.114 of blue (draw/gray.h), so the JPEG reader turns only Y back
// from frequencies into pixels. It decodes the two color components only as far
// as it must to find where Y's next block begins.
//
// Downscaling while decoding. The JPEG reader can decode a picture at a half, a
// quarter or an eighth of its size in each dimension (JpegReduction), which
// saves work and memory: each 8-by-8 block yields 4 by 4 pixels, 2 by 2 or one.
// Each output pixel is the average of the full-size pixels it covers in the
// block, which the JPEG reader computes from the block's frequencies in one
// transform, without reconstructing the full block. At an eighth, that is the
// block's average alone, and the JPEG reader does not even store the block's
// other frequencies. Each side of the decoded picture is the picture's side
// divided by the reduction, rounded up.
//
// Progressive pictures. A progressive picture is coded in scans over the whole
// picture, each of which adds to every block, and no pixel is final until the
// last scan. Keeping every block's coefficients between scans would need about
// two bytes per pixel. But the first scan holds each block's average, which is
// the picture at an eighth of its size, and the JPEG reader can decode that
// scan one MCU row at a time, like any other. So the JPEG reader decodes a
// progressive picture at an eighth, whatever reduction the caller requests,
// from the first scan that holds Y's averages, and does not read the rest of
// its scans. The JPEG reader treats as zero the low bits of an average that a
// later scan would refine.
//
// Not supported: arithmetic coding, lossless and hierarchical JPEG, samples of
// 12 or 16 bits, four components (CMYK), color coded as RGB (an Adobe marker
// before the frame header that states so, or components named R, G and B), a
// picture whose Y is sampled at a lower rate than another component, and a
// picture whose height is given only after its first scan (`DNL`). For each of
// these, the JPEG reader reads the header and rejects the picture with
// kUnsupported. The JPEG reader ignores the orientation in an Exif block.
//
// The file is not trusted. Whatever bytes the file holds, reading ends in a
// status. Between marker segments, the JPEG reader skips bytes that are not a
// marker until it finds one (JunkBytes() counts them), as other decoders do.
// Inside a scan's coded data, a code that no table defines, a coefficient past
// the end of a block, or a restart marker other than the expected one ends the
// reading with kBadData. Coded data that runs into the end of the file, or into
// the end-of-image marker, ends the reading with kTruncated. By then the JPEG
// reader has passed on the pixel rows of every MCU row that it completed before
// the error, but not those of the MCU row that holds the error.
//
// Memory. The caller supplies room for one MCU row (RowBytesFor()) when it
// constructs the JPEG reader. Reading only the header needs no room, so the
// room may then be empty. The object itself holds the tables (eight of Huffman
// codes and four of quantization), one block's values and a buffer for its
// input: 9,052 bytes on the device.
//
// Work per call. Each call of Step() does one of the following things and
// returns. It reads JPEG's first marker. Or it skips up to kSegmentBytes of
// what lies between segments while it looks for a marker. Or it reads one
// table, a frame or scan header, or up to kSegmentBytes of a segment that it
// skips. Or it skips up to kSegmentBytes of a scan that it does not decode. Or
// it decodes up to kMcusPerStep of a scan's MCUs (each of at most 10 blocks)
// and turns the Y blocks among them into pixels. Or it passes one row to the
// sink. So, whatever the file, one call consumes at most MostInputPerStep()
// bytes from its source: MCUs whose blocks have, for each of their 64
// coefficients, the longest code and the most extra bits possible, with every
// byte 0xFF and so followed by a 0, with kMostFillBytes fill bytes between
// the two, and a restart marker after each MCU; plus what the JPEG reader
// reads ahead into its buffer, kInputBytes. Pictures as encoders write them
// consume a few hundred bytes per call.
//
// Used by one task.

namespace bn::draw {

// The status of reading a picture.
enum class JpegStatus : std::uint8_t {
  kOk = 0,        // No error so far, or the reading finished.
  kNotJpeg,       // The file does not begin with JPEG's start-of-image marker.
  kBadMarker,     // A marker segment is shorter than any segment can be, or than its contents need; or a second
                  // start-of-image marker.
  kBadHeader,     // The frame header is not one that JPEG allows, or a second frame header follows, or a scan or
                  // the end comes before it.
  kBadTable,      // A Huffman or quantization table is not one that JPEG allows.
  kBadScan,       // A scan's header is not one that JPEG allows, or names a component or table that does not exist.
  kUnsupported,   // A kind of JPEG that this reader does not decode (above). The JPEG reader read the header
                  // and outputs no rows.
  kBadData,       // A scan's coded data is not what its tables allow.
  kTruncated,     // The file ended before its last row. The JPEG reader passed on the rows before that point.
  kNoRoom,        // The room for rows that the caller supplied is too small for this picture.
  kSourceFailed,  // The source reported an error.
};

// The name of a status, for diagnostics: "ok", "not jpeg", ...
const char* JpegStatusName(JpegStatus status) noexcept;

// How many times smaller in each dimension the JPEG reader decodes a picture.
enum class JpegReduction : std::uint8_t {
  kNone = 1,
  kHalf = 2,
  kQuarter = 4,
  kEighth = 8,
};

// The fields of a picture's header.
struct JpegHeader {
  std::uint32_t width = 0;  // In pixels: from 1 to 65535.
  std::uint32_t height = 0;
  std::uint8_t components = 0;  // 1 (gray) or 3 (YCbCr) if JpegReader decodes it; otherwise the frame's count.
  bool progressive = false;
  // The sampling factors of Y and of the color components, as the frame
  // header states them: from 1 to 4 in each dimension. The color components'
  // factors are 0 for a gray picture.
  std::uint8_t grayAcross = 0;
  std::uint8_t grayDown = 0;
  std::uint8_t colourAcross = 0;
  std::uint8_t colourDown = 0;
};

// The name of a kind of picture: "gray", or for a color picture its sampling
// ("4:4:4", "4:2:2", "4:2:0", "4:4:0", "4:1:1", or "ycbcr" for any other),
// preceded by "progressive" for a progressive picture.
const char* JpegKindName(const JpegHeader& header) noexcept;

// Reads one JPEG picture after another. The rows it passes to a RowSink stay
// unchanged until the next call of Step().
class JpegReader final {
 public:
  // The most bytes of a segment, or of what the JPEG reader skips, that one
  // Step() reads.
  static constexpr std::size_t kSegmentBytes = 1024;
  // The most MCUs that one Step() decodes.
  static constexpr std::size_t kMcusPerStep = 8;
  // The most blocks in an MCU, as the standard defines it.
  static constexpr std::size_t kMostBlocksPerMcu = 10;
  // How many bytes the JPEG reader reads from the source at a time.
  static constexpr std::size_t kInputBytes = 512;
  // The most fill bytes (0xFF) before a marker in a scan's coded data, or
  // between a data byte 0xFF and the 0 that follows it.
  static constexpr std::size_t kMostFillBytes = 16;

  // The best reduction at which to decode a picture that is shown at a size:
  // the largest reduction that still leaves the decoded picture at least that
  // large in both dimensions. An eighth for a progressive picture, whatever
  // the size.
  static JpegReduction ReductionFor(const JpegHeader& header, std::uint32_t shownWidth,
                                    std::uint32_t shownHeight) noexcept;
  // The same, for a caller with `roomBytes` bytes for the picture's rows
  // (RowBytesFor()): where the rows do not fit at that reduction, the next one
  // at which they do. The decoded picture can then be smaller than the size it
  // is shown at, and the caller enlarges it. An eighth where the rows fit at no
  // reduction.
  static JpegReduction ReductionThatFits(const JpegHeader& header, std::uint32_t shownWidth, std::uint32_t shownHeight,
                                         std::size_t roomBytes) noexcept;
  // The reduction that the JPEG reader applies to a picture when the caller
  // requests `asked`: an eighth if the picture is progressive.
  static JpegReduction ReductionTaken(const JpegHeader& header, JpegReduction asked) noexcept;
  // The picture's sides when decoded at a reduction (ReductionTaken()): each
  // side divided by the reduction, rounded up.
  static std::uint32_t WidthAt(const JpegHeader& header, JpegReduction asked) noexcept;
  static std::uint32_t HeightAt(const JpegHeader& header, JpegReduction asked) noexcept;

  // How much room the rows of a picture need at a reduction: one MCU row, as
  // wide as the picture's MCUs reach across, at the decoded size. 0 for the
  // header of a picture that this reader does not decode.
  static std::uint64_t RowBytesFor(const JpegHeader& header, JpegReduction asked) noexcept;

  // The most bytes that one Step() consumes from its source, whatever the
  // file.
  static constexpr std::size_t MostInputPerStep() noexcept {
    // A block: the longest code and most extra bits for its average (16 and
    // 11) and for each of its 63 other coefficients (16 and 10). Every byte
    // can be a 0xFF, which the file follows with fill bytes and a 0.
    constexpr std::size_t kBlockBits = (16 + 11) + (63 * (16 + 10));
    constexpr std::size_t kBlockBytes = (kMostFillBytes + 2) * ((kBlockBits + 7) / 8);
    // An MCU, and the restart marker after it with its fill bytes.
    constexpr std::size_t kMcu = (kMostBlocksPerMcu * kBlockBytes) + kMostFillBytes + 2;
    constexpr std::size_t kRows = kMcusPerStep * kMcu;
    // A call that reads a segment: a marker and up to kSegmentBytes.
    constexpr std::size_t kSegment = kSegmentBytes + 4;
    return (kRows > kSegment ? kRows : kSegment) + kInputBytes;
  }

  // `rows` is where the JPEG reader keeps an MCU row. The caller supplies it,
  // and it must last as long as the JPEG reader is in use. It may be empty, or
  // too small, if the JPEG reader will read only headers: if the caller
  // requests a picture's rows and they do not fit, the JPEG reader rejects the
  // picture with kNoRoom once it has read the header.
  explicit JpegReader(std::span<std::uint8_t> rows) noexcept;

  JpegReader(const JpegReader&) = delete;
  JpegReader& operator=(const JpegReader&) = delete;
  ~JpegReader() = default;

  // Prepares to read a picture from `source` at a reduction (an eighth for a
  // progressive picture). `source` must last until the reading finishes.
  // With a sink, Step() continues through the picture's rows and passes each
  // row to the sink. Without one, Step() stops once it has read and checked
  // the header, and Header() then returns the header's fields. Begin() reads
  // nothing.
  void Begin(core::ByteSource& source, RowSink* sink, JpegReduction reduction = JpegReduction::kNone) noexcept;

  // Does the next piece of the reading, a bounded amount (see above). Returns
  // true if there is more to do, and false once the JPEG reader has read the
  // header (without a sink), has passed on every row, or has failed: Status()
  // reports which.
  [[nodiscard]] bool Step() noexcept;

  // Calls Begin(), and then Step() until it returns false.
  JpegStatus Read(core::ByteSource& source, RowSink* sink, JpegReduction reduction = JpegReduction::kNone) noexcept;

  JpegStatus Status() const noexcept { return status_; }

  // Whether the JPEG reader has read and checked the header, and the header's
  // fields.
  bool HeaderKnown() const noexcept { return headerKnown_; }
  const JpegHeader& Header() const noexcept { return header_; }

  // Once the header is known: the reduction at which the JPEG reader decodes
  // the picture, and the picture's size at that reduction.
  JpegReduction Reduction() const noexcept { return reduction_; }
  std::uint32_t Width() const noexcept { return outWidth_; }
  std::uint32_t Height() const noexcept { return outHeight_; }

  // How many rows the JPEG reader has passed to the sink.
  std::uint32_t RowsGiven() const noexcept { return rowsGiven_; }
  // How many marker segments the JPEG reader skipped because it does not use
  // them, how many scans it skipped, and how many bytes between segments were
  // not a marker.
  std::uint32_t SegmentsPassedOver() const noexcept { return segmentsPassedOver_; }
  std::uint32_t ScansPassedOver() const noexcept { return scansPassedOver_; }
  std::uint32_t JunkBytes() const noexcept { return junkBytes_; }

 private:
  static constexpr std::size_t kMostComponents = 4;

  struct Huffman {
    bool defined = false;
    // The values, in the order of their codes.
    std::array<std::uint8_t, 256> values{};
    // For each code length from 1 to 16: the largest code of that length
    // (-1 if none), and the index where its values begin, minus its first
    // code.
    std::array<std::int32_t, 18> largest{};
    std::array<std::int32_t, 17> offset{};
    // For each value of the next 8 bits: the length of the code that they
    // begin with if it is 8 bits or fewer (0 if not), and the code's value.
    std::array<std::uint8_t, 256> fastLength{};
    std::array<std::uint8_t, 256> fastValue{};
  };

  struct Component {
    std::uint8_t id = 0;
    std::uint8_t across = 0;  // Sampling, 1 to 4.
    std::uint8_t down = 0;
    std::uint8_t table = 0;  // Quantization table.
    // In the scan being decoded: its Huffman tables, and its last average.
    std::uint8_t dcTable = 0;
    std::uint8_t acTable = 0;
    std::int32_t last = 0;
  };

  enum class Stage : std::uint8_t {
    kStart,     // Nothing has been read yet.
    kMarker,    // Looking for the next marker.
    kSegment,   // In a marker segment.
    kSkipScan,  // In the coded data of a scan that the JPEG reader skips.
    kDecode,    // In the coded data of the scan that the JPEG reader decodes.
    kGive,      // An MCU row is complete, and the JPEG reader is passing on its rows.
    kDone,      // Finished, one way or another.
  };

  // The kind of the segment being read.
  enum class Segment : std::uint8_t { kPass, kHuffman, kQuantization, kFrame, kScan, kRestart, kAdobe };

  bool ReadStart() noexcept;
  bool FindMarker() noexcept;
  bool TakeMarker(std::uint8_t marker) noexcept;
  bool ReadSegment() noexcept;
  bool ReadFrame(std::uint8_t marker, std::size_t length) noexcept;
  bool ReadScan(std::size_t length) noexcept;
  bool ReadRestartInterval(std::size_t length) noexcept;
  bool ReadAdobe(std::size_t length) noexcept;
  bool ReadHuffman() noexcept;
  bool ReadQuantization() noexcept;
  bool SkipScan() noexcept;
  bool Decode() noexcept;
  bool Give() noexcept;
  // Prepares to decode the scan whose header the JPEG reader has just read.
  bool StartRows() noexcept;
  // Decodes one MCU; returns false, with the status set, if its data is
  // invalid.
  bool DecodeMcu() noexcept;
  bool DecodeBlock(Component& component, bool wanted) noexcept;
  bool DecodeAverage(Component& component, bool wanted) noexcept;
  // Turns the block's coefficients into pixels at a position in the MCU row.
  void MakePixels(std::uint32_t blockX, std::uint32_t blockY) noexcept;
  // At the end of a restart interval: checks for the expected restart marker
  // and resets the averages. Returns the error if the marker is not there.
  JpegStatus Restart() noexcept;

  // Read bytes from the source through the buffer. Byte() returns false at
  // the end of the source or if the source failed, and sets ended_ or
  // failed_.
  bool Byte(std::uint8_t& out) noexcept;
  // Fills all of `dst`, counting its bytes against the segment. Returns
  // false, with the status set, if the source failed or ended first.
  bool Fill(std::span<std::uint8_t> dst) noexcept;
  // Read bits of a scan's coded data, with the stuffed byte after each 0xFF
  // removed. Past the end of the data (a marker, or the end of the file),
  // the bits are 0, and consuming one of them marks the data as run out.
  void MoreBits() noexcept;
  std::uint32_t PeekBits(unsigned count) noexcept;
  void SkipBits(unsigned count) noexcept;
  std::int32_t ReceiveExtend(unsigned count) noexcept;
  // Decodes the next value with a Huffman table; returns -1 if no code of
  // the table begins there.
  std::int32_t DecodeValue(const Huffman& table) noexcept;
  // Restarts the bits at the start of a byte, as at a restart marker.
  void ResetBits() noexcept;

  bool Fail(JpegStatus status) noexcept;
  bool Finish() noexcept;

  std::span<std::uint8_t> rowMemory_;
  core::ByteSource* source_ = nullptr;
  RowSink* sink_ = nullptr;
  JpegStatus status_ = JpegStatus::kOk;
  Stage stage_ = Stage::kDone;
  JpegReduction asked_ = JpegReduction::kNone;
  JpegReduction reduction_ = JpegReduction::kNone;

  // The buffer for the source.
  std::array<std::uint8_t, kInputBytes> input_{};
  std::size_t inputAt_ = 0;
  std::size_t inputEnd_ = 0;
  bool ended_ = false;
  bool failed_ = false;
  // The JPEG reader has read a 0xFF and does not yet know what follows it.
  bool sawFF_ = false;

  JpegHeader header_;
  bool headerKnown_ = false;
  bool frameSeen_ = false;
  std::uint8_t frameMarker_ = 0;
  std::int32_t adobeTransform_ = -1;  // As an Adobe marker states it; -1 without one.
  std::uint16_t restartInterval_ = 0;
  std::uint8_t componentCount_ = 0;
  std::array<Component, kMostComponents> components_{};
  std::array<Huffman, 8> huffman_{};                             // Four for averages, then four for the others.
  std::array<std::array<std::uint16_t, 64>, 4> quantization_{};  // In the order coefficients are coded.
  std::array<bool, 4> quantizationDefined_{};

  // The segment being read.
  Segment segment_ = Segment::kPass;
  std::size_t segmentLeft_ = 0;

  // The scan that the JPEG reader decodes: its components in order, and which
  // of them is Y.
  std::array<std::uint8_t, kMostComponents> scanComponents_{};
  std::uint8_t scanCount_ = 0;
  std::uint8_t successive_ = 0;  // Al: how far the averages of a progressive scan are shifted.
  bool interleaved_ = false;
  std::uint32_t mcusAcross_ = 0;
  std::uint32_t mcusDown_ = 0;
  std::uint32_t mcuX_ = 0;
  std::uint32_t mcuY_ = 0;
  std::uint32_t mcusToRestart_ = 0;
  std::uint8_t nextRestart_ = 0;

  // The buffered bits of the coded data: `bitCount_` bits at the top of
  // `bits_`, of which the last `zeroBits_` are past the end of the data.
  std::uint32_t bits_ = 0;
  unsigned bitCount_ = 0;
  unsigned zeroBits_ = 0;
  bool dataEnded_ = false;       // The JPEG reader has reached a marker or the end of the file.
  std::uint8_t dataMarker_ = 0;  // The marker reached; 0 for the end of the file.
  bool ranOut_ = false;          // The JPEG reader has consumed a bit past the end of the data.

  // An MCU row, as pixels: `rowsPerMcu_` rows of `bufferWidth_`.
  std::uint32_t blockSide_ = 8;  // Pixels that a block yields in each dimension: 8 divided by the reduction.
  std::uint32_t bufferWidth_ = 0;
  std::uint32_t rowsPerMcu_ = 0;
  std::uint32_t outWidth_ = 0;
  std::uint32_t outHeight_ = 0;
  std::uint32_t rowsGiven_ = 0;
  std::uint32_t rowsMade_ = 0;  // The picture's rows in the MCU rows decoded so far.

  // A block's coefficients, in their positions in the block, and the partly
  // transformed pixels; whether the block has any coefficient other than its
  // average, and the rightmost and lowest positions among those it has.
  std::array<std::int32_t, 64> block_{};
  std::array<std::int32_t, 64> work_{};
  bool acSeen_ = false;
  std::uint32_t lastAcross_ = 0;
  std::uint32_t lastDown_ = 0;

  std::uint32_t segmentsPassedOver_ = 0;
  std::uint32_t scansPassedOver_ = 0;
  std::uint32_t junkBytes_ = 0;
};

}  // namespace bn::draw
