#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/arena.h"
#include "core/byte_source.h"
#include "core/byte_store.h"
#include "draw/row_sink.h"

// Reads a JPEG picture, as ITU-T T.81 defines it.
//
// The JPEG reader reads a picture from a ByteSource a piece at a time and never
// holds the whole picture in memory. It reads the header first, which holds the
// picture's size and kind, and then, if the caller wants them, the rows, top
// first, passing each row to a RowSink. It keeps one MCU row of the picture:
// the 8 to 32 rows of pixels that it decodes together at full size, and fewer
// when it decodes the picture smaller. It can also read the picture from a
// ByteStore, a file whose bytes it reads at any place, which it needs to read
// every scan of a progressive picture (below).
//
// Supported pictures:
//
//   - Baseline and extended pictures, with Huffman coding and 8 bits per
//     sample: grayscale (one component) and YCbCr color (three), with any
//     sampling the standard allows, in one scan or in several.
//   - Progressive pictures: from a ByteStore, by every scan that holds Y; from
//     a ByteSource, by their first scan alone (below).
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
// two bytes per pixel. The JPEG reader keeps one block's instead, in one of
// two ways (JpegScans).
//
// Every scan, from a ByteStore. A scan changes a block from that block's
// earlier coefficients and from what the scan itself carries from block to
// block, and from nothing else. And every scan of Y visits Y's blocks in the
// same order, except a scan of averages that also holds the color components,
// which visits them an MCU at a time. So the JPEG reader first reads the file
// from its start to its end, and records where each scan that holds Y begins
// and the Huffman tables it uses (it never reads a scan that holds only
// color). Then it reads those scans in step, each from its own place in the
// file, through a buffer of its own. For each MCU row it reads the averages from the scans that hold them
// into a row of averages. Then, for each block, it reads the block's other
// coefficients from every other scan in the file's order, and turns the
// finished block into pixels. The rows are those of a baseline picture with
// the same coefficients, at any reduction. At an eighth, the JPEG reader reads
// only the scans of averages.
//
// What the JPEG reader records for a scan is in the caller's memory: 92 bytes
// on the device, 912 for each Huffman table that the scan uses and no earlier
// recorded scan uses unchanged, and the buffer that it reads the scan's part
// of the file into. Once it has recorded the last scan, the scans share the
// room that is left as their buffers: each a whole number of a card's
// sectors, at least one and at most kFileBytes, because a card yields
// several sectors faster in one read than in a read each. It reads the file
// in the same way while it looks for the scans, through the room for rows,
// which holds no row until then, where that room holds two sectors or more.
// It records at most kMostScans scans.
// It leaves out a scan that it has no room to record with a buffer of one
// sector, and every scan after it: the rows are then those of the picture as the scans before it leave it,
// which is the whole picture, less exact (ScansLeftOut()). It reads the
// quantization table that Y has at the first scan it records.
//
// A file that ends before its end-of-image marker, between segments or inside
// a scan's coded data, is read as far as its scans go: the reading ends with
// kTruncated at the first MCU row for which a recorded scan has no data. A
// picture has rows only if one of its recorded scans holds the first bits of
// Y's averages. Without one, the reading ends before any row: with kTruncated
// if the file has no such scan, as when the JPEG reader reads the picture by
// its first scan, and with kNoRoom if the JPEG reader left that scan out.
//
// The first scan alone, from a ByteSource, which yields its bytes only once.
// The first scan that holds Y's averages provides each block's average, which
// is the picture at an eighth of its size, and the JPEG reader decodes that
// scan one MCU row at a time, like any other. So it decodes the picture at an
// eighth, whatever reduction the caller requests, and does not read the rest
// of its scans. It treats as zero the low bits of an average that a later scan
// would refine.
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
// constructs the JPEG reader, and, to read every scan of a progressive
// picture, room for its scans (ScanBytesFor() is the least). Reading only the
// header needs no room, so the room may then be empty. The object itself holds
// the tables (eight of Huffman codes and four of quantization), one block's
// values and a buffer for its input.
//
// Work per call. Each call of Step() does one of the following things and
// returns. It reads JPEG's first marker. Or it skips up to kSegmentBytes of
// what lies between segments while it looks for a marker. Or it reads one
// table, a frame or scan header, or up to kSegmentBytes of a segment that it
// skips. Or it skips up to kSegmentBytes of a scan that it does not decode. Or
// it decodes up to kMcusPerStep of a scan's MCUs (each of at most 10 blocks)
// and turns the Y blocks among them into pixels. Or, of a progressive picture
// that it reads by every scan, it decodes up to kScanBlocksPerStep blocks of
// its scans: of one scan of averages, or of the other scans for as many of
// Y's blocks as that allows, which it finishes and turns into pixels. Or it
// passes one row to the sink. So, whatever the file, one call consumes at
// most MostInputPerStep()
// bytes from its source: MCUs whose blocks have, for each of their 64
// coefficients, the longest code and the most extra bits possible, with every
// byte 0xFF and so followed by a 0, with kMostFillBytes fill bytes between
// the two, and a restart marker after each MCU; plus what the JPEG reader
// reads ahead into its buffer, kInputBytes. Pictures as encoders write them
// consume a few hundred bytes per call. From a ByteStore, one call reads at
// most MostFilePerStep() bytes.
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

// Which scans of a progressive picture the JPEG reader decodes (above). It
// decodes every other picture in the same way with either.
enum class JpegScans : std::uint8_t {
  kFirst,  // The first scan of Y's averages alone: the picture at an eighth.
  kAll,    // Every scan that holds Y: the picture at any reduction. Only from a ByteStore.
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
  // How many bytes the JPEG reader reads from the source at a time: a card's
  // sector.
  static constexpr std::size_t kInputBytes = 512;
  // The most bytes that the JPEG reader reads at a time from one place in a
  // file whose every scan it reads, where it has the room: whole sectors,
  // which a card yields faster in one read than in several.
  static constexpr std::size_t kFileBytes = 4096;
  // The most fill bytes (0xFF) before a marker in a scan's coded data, or
  // between a data byte 0xFF and the 0 that follows it.
  static constexpr std::size_t kMostFillBytes = 16;
  // The most scans of a progressive picture that the JPEG reader records and
  // decodes in step.
  static constexpr std::size_t kMostScans = 16;
  // The most blocks that Step() decodes from the scans of a progressive
  // picture read by every scan, a block of each scan counting once: as many
  // as it decodes of any other picture.
  static constexpr std::size_t kScanBlocksPerStep = kMcusPerStep * kMostBlocksPerMcu;

  // The best reduction at which to decode a picture that is shown at a size:
  // the largest reduction that still leaves the decoded picture at least that
  // large in both dimensions. An eighth for a progressive picture read by its
  // first scan, whatever the size.
  static JpegReduction ReductionFor(const JpegHeader& header, std::uint32_t shownWidth, std::uint32_t shownHeight,
                                    JpegScans scans = JpegScans::kFirst) noexcept;
  // The same, for a caller with `roomBytes` bytes for the picture's rows
  // (RowBytesFor()): where the rows do not fit at that reduction, the next one
  // at which they do. The decoded picture can then be smaller than the size it
  // is shown at, and the caller enlarges it. An eighth where the rows fit at no
  // reduction.
  static JpegReduction ReductionThatFits(const JpegHeader& header, std::uint32_t shownWidth, std::uint32_t shownHeight,
                                         std::size_t roomBytes, JpegScans scans = JpegScans::kFirst) noexcept;
  // The reduction that the JPEG reader applies to a picture when the caller
  // requests `asked`: an eighth if the picture is progressive and read by its
  // first scan.
  static JpegReduction ReductionTaken(const JpegHeader& header, JpegReduction asked,
                                      JpegScans scans = JpegScans::kFirst) noexcept;
  // The picture's sides when decoded at a reduction (ReductionTaken()): each
  // side divided by the reduction, rounded up.
  static std::uint32_t WidthAt(const JpegHeader& header, JpegReduction asked,
                               JpegScans scans = JpegScans::kFirst) noexcept;
  static std::uint32_t HeightAt(const JpegHeader& header, JpegReduction asked,
                                JpegScans scans = JpegScans::kFirst) noexcept;

  // How much room the rows of a picture need at a reduction: one MCU row, as
  // wide as the picture's MCUs reach across, at the decoded size. 0 for the
  // header of a picture that this reader does not decode.
  static std::uint64_t RowBytesFor(const JpegHeader& header, JpegReduction asked,
                                   JpegScans scans = JpegScans::kFirst) noexcept;
  // The least room for scans with which the JPEG reader reads a progressive
  // picture by every scan: a row of Y's averages, and one scan of averages
  // with a Huffman table for each component. With less, the reading ends
  // with kNoRoom once the header is read. 0 for a picture that is not
  // progressive, which needs none, and for the header of a picture that
  // this reader does not decode.
  static std::uint64_t ScanBytesFor(const JpegHeader& header) noexcept;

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
  // The most bytes that one Step() reads from a file, whatever the file.
  static constexpr std::size_t MostFilePerStep() noexcept {
    // A block of one scan needs no more than a block of a baseline scan: at
    // most a code and its extra bits for each coefficient, and in a scan that
    // refines, a bit for each coefficient that has a value.
    constexpr std::size_t kBlockBits = (16 + 11) + (63 * (16 + 10));
    constexpr std::size_t kBlockBytes = (kMostFillBytes + 2) * ((kBlockBits + 7) / 8);
    // Each block can follow a restart marker with its fill bytes. Each scan
    // reads up to kFileBytes at a time, so its last read can go that far
    // past what the step decodes.
    constexpr std::size_t kBlocks =
        (kScanBlocksPerStep * (kBlockBytes + kMostFillBytes + 2)) + (kMostScans * kFileBytes);
    return kBlocks > MostInputPerStep() ? kBlocks : MostInputPerStep();
  }

  // `rows` is where the JPEG reader keeps an MCU row. The caller supplies it,
  // and it must last as long as the JPEG reader is in use. It may be empty, or
  // too small, if the JPEG reader will read only headers: if the caller
  // requests a picture's rows and they do not fit, the JPEG reader rejects the
  // picture with kNoRoom once it has read the header. `scans` is where it
  // keeps what it records of a progressive picture's scans, on the same terms;
  // it may be empty if the JPEG reader will read no progressive picture by
  // every scan.
  explicit JpegReader(std::span<std::uint8_t> rows, std::span<std::uint8_t> scans = {}) noexcept;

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
  // The same, from a file, which the JPEG reader reads from its start, and of
  // a progressive picture, with `scans` as kAll, every scan that holds Y
  // again, each from its own place. `file` must last until the reading
  // finishes.
  void Begin(core::ByteStore& file, RowSink* sink, JpegReduction reduction = JpegReduction::kNone,
             JpegScans scans = JpegScans::kAll) noexcept;

  // Does the next piece of the reading, a bounded amount (see above). Returns
  // true if there is more to do, and false once the JPEG reader has read the
  // header (without a sink), has passed on every row, or has failed: Status()
  // reports which.
  [[nodiscard]] bool Step() noexcept;

  // Calls Begin(), and then Step() until it returns false.
  JpegStatus Read(core::ByteSource& source, RowSink* sink, JpegReduction reduction = JpegReduction::kNone) noexcept;
  JpegStatus Read(core::ByteStore& file, RowSink* sink, JpegReduction reduction = JpegReduction::kNone,
                  JpegScans scans = JpegScans::kAll) noexcept;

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
  // Which scans of the picture the JPEG reader decodes: kAll once it has read
  // the header of a progressive picture that it reads by every scan.
  JpegScans Scans() const noexcept { return recording_ ? JpegScans::kAll : JpegScans::kFirst; }
  // Of a progressive picture read by every scan: how many scans the JPEG
  // reader has recorded to decode, and how many scans that hold Y it left out
  // for lack of room or because the picture has more than kMostScans.
  std::uint32_t ScansRecorded() const noexcept { return scanTotal_; }
  std::uint32_t ScansLeftOut() const noexcept { return scansLeftOut_; }

 private:
  static constexpr std::size_t kMostComponents = 4;
  // Where a buffer for a file's bytes begins: at an address that a card's
  // driver transfers whole sectors to without a copy of its own.
  static constexpr std::size_t kBufferAlignment = 4;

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

  // A place that the JPEG reader reads from, with the bytes and the bits that
  // it has buffered there: the file from its start, or one scan of a
  // progressive picture.
  struct Input {
    std::uint8_t* data = nullptr;  // Its buffer.
    // The buffer's size: kInputBytes, or more whole sectors of a file.
    std::size_t size = kInputBytes;
    std::size_t at = 0;
    std::size_t end = 0;
    std::uint32_t offset = 0;  // In a file: where its next read begins.
    bool ended = false;
    bool failed = false;
    // The buffered bits of the coded data: `bitCount` bits at the top of
    // `bits`, of which the last `zeroBits` are past the end of the data.
    std::uint32_t bits = 0;
    unsigned bitCount = 0;
    unsigned zeroBits = 0;
    bool dataEnded = false;       // The JPEG reader has reached a marker or the end of the file.
    std::uint8_t dataMarker = 0;  // The marker reached; 0 for the end of the file.
    bool ranOut = false;          // The JPEG reader has consumed a bit past the end of the data.
  };

  // A scan of a progressive picture that the JPEG reader decodes in step with
  // the others.
  struct Scan {
    Input in;
    // Its components in order, with the Huffman table and the last average of
    // each. A scan of coefficients other than averages has one component, and
    // a scan that refines averages has no tables.
    std::array<const Huffman*, kMostComponents> tables{};
    std::array<std::int32_t, kMostComponents> last{};
    std::array<std::uint8_t, kMostComponents> components{};
    std::uint8_t count = 0;
    std::uint8_t start = 0;  // Ss and Se: the first and the last coefficient it holds.
    std::uint8_t end = 0;
    std::uint8_t high = 0;  // Ah: 0 for a scan that holds its coefficients' first bits.
    std::uint8_t low = 0;   // Al: how many low bits of its coefficients later scans hold.
    std::uint8_t nextRestart = 0;
    std::uint16_t restartInterval = 0;
    std::uint32_t toRestart = 0;
    // How many more blocks have no further coefficient in this scan.
    std::uint32_t endOfBand = 0;
  };

  enum class Stage : std::uint8_t {
    kStart,     // Nothing has been read yet.
    kMarker,    // Looking for the next marker.
    kSegment,   // In a marker segment.
    kSkipScan,  // In the coded data of a scan that the JPEG reader skips.
    kDecode,    // In the coded data of the scan that the JPEG reader decodes.
    kAverages,  // Of a progressive picture read by every scan: reading an MCU row's averages.
    kBlocks,    // The same: finishing that MCU row's blocks from the other scans.
    kGive,      // An MCU row is complete, and the JPEG reader is passing on its rows.
    kDone,      // Finished, one way or another.
  };

  // The kind of the segment being read.
  enum class Segment : std::uint8_t { kPass, kHuffman, kQuantization, kFrame, kScan, kRestart, kAdobe };

  void Reset(RowSink* sink, JpegReduction reduction) noexcept;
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
  // The file has ended where a marker or a scan's data should continue:
  // begins the rows of a progressive picture whose scans are recorded, and
  // otherwise fails with `otherwise`, or as the source did.
  bool EndOfFile(JpegStatus otherwise) noexcept;
  // Has the JPEG reader read the rest of the file through the room for rows,
  // kFileBytes at a time where the room allows, until it has found the scans
  // of a progressive picture: it keeps no row before then.
  void ReadThroughRows() noexcept;
  // Records the scan whose header the JPEG reader has just read, or leaves
  // it out. Returns false, with the status set, if the scan's tables are
  // missing.
  bool RecordScan(unsigned count, unsigned start, unsigned end, unsigned high, unsigned low) noexcept;
  // Begins the rows of a progressive picture from its recorded scans, each
  // with its share of the room that is left as a buffer, or fails if none of
  // them holds the first bits of Y's averages.
  bool StartScans() noexcept;
  bool DecodeAverages() noexcept;
  bool DecodeBlocks() noexcept;
  // Decodes one MCU or block of a scan of averages into the row of averages.
  bool DecodeAverageUnit(Scan& scan, std::uint32_t unitX, std::uint32_t unitRow) noexcept;
  // Finishes one block from the scans of its other coefficients, and turns
  // it into pixels.
  bool FinishBlock(std::uint32_t blockX, std::uint32_t blockRow) noexcept;
  // Decodes a block's part of a scan that holds the first bits of its
  // coefficients, or of one that refines them. They return false if its data
  // is invalid.
  bool DecodeFirstBits(Scan& scan) noexcept;
  bool DecodeRefinement(Scan& scan) noexcept;
  // At a restart of a scan read in step, if one is due. Returns false, with
  // the status set, if the marker is not there.
  bool RestartScan(Scan& scan) noexcept;
  // After decoding from the input: fails if the source failed or the data
  // ran out, or if `decoded` is false.
  bool Check(bool decoded) noexcept;
  // Prepares to decode the scan whose header the JPEG reader has just read.
  bool StartRows() noexcept;
  // Decodes one MCU; returns false, with the status set, if its data is
  // invalid.
  bool DecodeMcu() noexcept;
  bool DecodeBlock(Component& component, bool wanted) noexcept;
  bool DecodeAverage(Component& component, bool wanted) noexcept;
  // Turns the block's coefficients into pixels at a position in the MCU row.
  void MakePixels(std::uint32_t blockX, std::uint32_t blockY) noexcept;
  // At the end of a restart interval: checks for restart marker `next`, and
  // counts it. Returns the error if the marker is not there.
  JpegStatus Restart(std::uint8_t& next) noexcept;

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
  bool Bit() noexcept;
  std::int32_t ReceiveExtend(unsigned count) noexcept;
  // Decodes the next value with a Huffman table; returns -1 if no code of
  // the table begins there.
  std::int32_t DecodeValue(const Huffman& table) noexcept;
  // Restarts the bits at the start of a byte, as at a restart marker.
  void ResetBits() noexcept;

  bool Fail(JpegStatus status) noexcept;
  bool Finish() noexcept;

  std::span<std::uint8_t> rowMemory_;
  core::Arena scanMemory_;
  core::ByteSource* source_ = nullptr;
  core::ByteStore* file_ = nullptr;
  RowSink* sink_ = nullptr;
  JpegScans scansAsked_ = JpegScans::kFirst;
  JpegStatus status_ = JpegStatus::kOk;
  Stage stage_ = Stage::kDone;
  JpegReduction asked_ = JpegReduction::kNone;
  JpegReduction reduction_ = JpegReduction::kNone;

  // The buffer for the source, or for the file as the JPEG reader reads it
  // from its start, and the place it is reading from now.
  std::array<std::uint8_t, kInputBytes> input_{};
  Input in_;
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
  std::array<Huffman, 8> huffman_{};  // Four for averages, then four for the others.
  // The recorded copy of each of those tables as it is now, if a recorded
  // scan uses it.
  std::array<const Huffman*, 8> recorded_{};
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

  // A progressive picture read by every scan: whether this is one, whether
  // a scan that the JPEG reader left out holds the first bits of Y's
  // averages, its recorded scans in the file's order, Y's quantization steps
  // as the first of them found them, and a row of Y's averages,
  // `averagesAcross_` to each row of blocks.
  bool recording_ = false;
  bool averagesLeftOut_ = false;
  std::array<Scan*, kMostScans> scans_{};
  std::uint32_t scanTotal_ = 0;
  std::uint32_t scansLeftOut_ = 0;
  const std::array<std::uint16_t, 64>* steps_ = nullptr;
  std::span<std::int16_t> averages_;
  std::uint32_t averagesAcross_ = 0;
  // Y's blocks across and down the picture, and how many rows of them an
  // MCU row holds.
  std::uint32_t blocksAcross_ = 0;
  std::uint32_t blocksDown_ = 0;
  std::uint32_t blockRowsPerMcu_ = 1;
  // Where the reading stands in the MCU row: the scan of averages and its
  // unit, and then the block.
  std::uint32_t scanAt_ = 0;
  std::uint32_t unitX_ = 0;
  std::uint32_t unitRow_ = 0;
  // How many of the recorded scans hold coefficients other than averages.
  std::uint32_t otherScans_ = 0;
  // A block's coefficients as its scans leave them, in the order they are
  // coded, before the JPEG reader multiplies them by their steps; and the
  // last of them that the scans have given a value so far, 0 for none but
  // the average. Every coefficient after that one is 0, from one block to
  // the next and from one picture to the next, so the JPEG reader passes
  // over the rest of the block without looking at it.
  std::array<std::int32_t, 64> scanned_{};
  std::uint32_t scannedTo_ = 0;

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
