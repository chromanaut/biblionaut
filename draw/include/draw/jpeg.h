#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/arena.h"
#include "core/byte_source.h"
#include "core/byte_store.h"
#include "draw/row_sink.h"

namespace bn::draw {

// The status of reading a JPEG.
enum class JpegStatus : std::uint8_t {
  kOk = 0,        // No error so far, or the reading finished.
  kNotJpeg,       // The file does not begin with JPEG's start-of-image marker.
  kBadMarker,     // A segment has an invalid length, or the file has a second start-of-image marker.
  kBadHeader,     // The frame header is invalid, comes twice, or is missing before the first scan or the end.
  kBadTable,      // A Huffman or quantization table is invalid.
  kBadScan,       // A scan's header is invalid, or names a component or a table that the file does not define.
  kUnsupported,   // JpegReader read the header, but does not decode this kind of JPEG (docs/pictures.md).
  kBadData,       // A scan's coded data is invalid.
  kTruncated,     // The file, or the picture's data, ended before the last row.
  kNoRoom,        // The caller's memory for rows or for scans is too small for this picture.
  kSourceFailed,  // The source or the file reported an error.
};

// Returns the name of a status, for diagnostics: "ok", "not jpeg", ...
const char* JpegStatusName(JpegStatus status) noexcept;

// The divisor for the width and the height of a picture that JpegReader decodes
// smaller.
enum class JpegReduction : std::uint8_t {
  kNone = 1,
  kHalf = 2,
  kQuarter = 4,
  kEighth = 8,
};

// The scans of a progressive picture that JpegReader decodes. The choice has no
// effect on other pictures.
enum class JpegScans : std::uint8_t {
  kFirst,  // Only the first scan with Y's DC coefficients, which gives the picture at an eighth of its size.
  kAll,    // Every scan that holds Y, at any reduction. Needs a ByteStore.
};

// The fields of a picture's header.
struct JpegHeader {
  std::uint32_t width = 0;  // In pixels: from 1 to 65535.
  std::uint32_t height = 0;
  std::uint8_t components = 0;  // JpegReader decodes only 1 (gray) and 3 (YCbCr).
  bool progressive = false;
  // The sampling factors of Y and of the second component, from 1 to 4. Those
  // of the second component are 0 for a gray picture.
  std::uint8_t grayAcross = 0;
  std::uint8_t grayDown = 0;
  std::uint8_t colourAcross = 0;
  std::uint8_t colourDown = 0;
};

// Returns the name of a kind of picture. For one component, this is "gray". For
// three, it is the sampling: "4:4:4", "4:2:2", "4:2:0", "4:4:0", "4:1:1", or
// "ycbcr" for any other. Both begin with "progressive" for a progressive
// picture. For four components, the name is "cmyk", and otherwise "other".
const char* JpegKindName(const JpegHeader& header) noexcept;

// Decodes the Y component of JPEG pictures (ITU-T T.81), one picture after
// another, into rows of 8-bit gray. docs/pictures.md (JPEG) lists the kinds
// that it supports, and explains how it works.
//
// Call Begin(), and then Step() until it returns false. Without a sink,
// JpegReader stops after the header. With a sink, it outputs the rows from
// the top, at most one per step. A row stays unchanged until the next call to
// Step(). If the reading fails, the sink has the rows of every MCU row before
// the error.
//
// From a ByteSource, JpegReader decodes a progressive picture only at an eighth
// of its size. From a ByteStore, it can use any reduction (JpegScans).
//
// The caller supplies the memory for rows and scans. The object itself is more
// than 9 KB, so keep it off the stack.
//
// In this class, the "average" of a block is its DC coefficient, and the
// "other" coefficients are the AC coefficients. An MCU is a group of blocks
// that a scan stores together, and an "MCU row" is a row of MCUs across the
// picture.
//
// Used by one task.
class JpegReader final {
 public:
  // The most bytes of a segment, or of skipped data, that one Step() reads.
  static constexpr std::size_t kSegmentBytes = 1024;
  // The most MCUs that one Step() decodes.
  static constexpr std::size_t kMcusPerStep = 8;
  // The most blocks in an MCU, which the standard sets.
  static constexpr std::size_t kMostBlocksPerMcu = 10;
  // The size of a read from the source, which is a sector of a card.
  static constexpr std::size_t kInputBytes = 512;
  // The largest read from a ByteStore for JpegScans::kAll. A card returns
  // several sectors faster in one read than in several.
  static constexpr std::size_t kFileBytes = 4096;
  // The most fill bytes (0xFF) that JpegReader accepts in a scan's coded data,
  // before a marker or between a data byte 0xFF and the 0 after it.
  static constexpr std::size_t kMostFillBytes = 16;
  // The most scans of a progressive picture that JpegReader decodes.
  static constexpr std::size_t kMostScans = 16;
  // The most blocks that one Step() decodes for JpegScans::kAll. A block counts
  // once for each scan that JpegReader reads it from.
  static constexpr std::size_t kScanBlocksPerStep = kMcusPerStep * kMostBlocksPerMcu;

  // Returns the largest reduction at which the decoded picture is at least
  // `shownWidth` by `shownHeight`, or kNone if there is none. Returns kEighth
  // for a progressive picture with JpegScans::kFirst.
  static JpegReduction ReductionFor(const JpegHeader& header, std::uint32_t shownWidth, std::uint32_t shownHeight,
                                    JpegScans scans = JpegScans::kFirst) noexcept;
  // Returns ReductionFor() if the picture's rows (RowBytesFor()) fit in
  // `roomBytes` at that reduction. Otherwise returns the next larger reduction
  // at which they fit, and the decoded picture is then smaller than shown.
  // Returns kEighth if the rows do not fit at any reduction.
  static JpegReduction ReductionThatFits(const JpegHeader& header, std::uint32_t shownWidth, std::uint32_t shownHeight,
                                         std::size_t roomBytes, JpegScans scans = JpegScans::kFirst) noexcept;
  // Returns the reduction that JpegReader uses if the caller requests `asked`:
  // kEighth for a progressive picture with JpegScans::kFirst, and otherwise
  // `asked`.
  static JpegReduction ReductionTaken(const JpegHeader& header, JpegReduction asked,
                                      JpegScans scans = JpegScans::kFirst) noexcept;
  // Return the size of the decoded picture: each side divided by
  // ReductionTaken(), rounded up.
  static std::uint32_t WidthAt(const JpegHeader& header, JpegReduction asked,
                               JpegScans scans = JpegScans::kFirst) noexcept;
  static std::uint32_t HeightAt(const JpegHeader& header, JpegReduction asked,
                                JpegScans scans = JpegScans::kFirst) noexcept;

  // Returns how many bytes the rows of a picture need: one MCU row at the
  // decoded size. Returns 0 if JpegReader does not support the number of
  // components or their sampling.
  static std::uint64_t RowBytesFor(const JpegHeader& header, JpegReduction asked,
                                   JpegScans scans = JpegScans::kFirst) noexcept;
  // Returns the fewest bytes of memory for scans that JpegScans::kAll needs,
  // which are enough for one scan of averages. With less, the reading ends with
  // kNoRoom after the header. Returns 0 for a picture that is not progressive,
  // and if RowBytesFor() returns 0.
  static std::uint64_t ScanBytesFor(const JpegHeader& header) noexcept;

  // Returns the most bytes that one Step() consumes from a ByteSource.
  static constexpr std::size_t MostInputPerStep() noexcept {
    // The longest code and the most extra bits for a block's average (16 and
    // 11) and for each of its 63 other coefficients (16 and 10). Every byte can
    // be 0xFF, with fill bytes and a 0 after it.
    constexpr std::size_t kBlockBits = (16 + 11) + (63 * (16 + 10));
    constexpr std::size_t kBlockBytes = (kMostFillBytes + 2) * ((kBlockBits + 7) / 8);
    // An MCU, and the restart marker after it with its fill bytes.
    constexpr std::size_t kMcu = (kMostBlocksPerMcu * kBlockBytes) + kMostFillBytes + 2;
    constexpr std::size_t kRows = kMcusPerStep * kMcu;
    // A step that reads a segment: a marker, its length, and up to
    // kSegmentBytes.
    constexpr std::size_t kSegment = kSegmentBytes + 4;
    return (kRows > kSegment ? kRows : kSegment) + kInputBytes;
  }
  // Returns the most bytes that one Step() reads from a ByteStore.
  static constexpr std::size_t MostFilePerStep() noexcept {
    // A block needs no more bits in a progressive scan than in a baseline scan:
    // at most a code and its extra bits for each coefficient, or one bit for a
    // coefficient that the scan refines.
    constexpr std::size_t kBlockBits = (16 + 11) + (63 * (16 + 10));
    constexpr std::size_t kBlockBytes = (kMostFillBytes + 2) * ((kBlockBits + 7) / 8);
    // A restart marker with its fill bytes can come before each block, and each
    // scan can read up to kFileBytes past the data that the step decodes.
    constexpr std::size_t kBlocks =
        (kScanBlocksPerStep * (kBlockBytes + kMostFillBytes + 2)) + (kMostScans * kFileBytes);
    return kBlocks > MostInputPerStep() ? kBlocks : MostInputPerStep();
  }

  // `rows` is the memory for an MCU row (RowBytesFor()), and `scans` is the
  // memory for the scans of JpegScans::kAll (ScanBytesFor()). Both must outlast
  // this object. `rows` may be empty if the caller reads only headers, and
  // `scans` if it never uses kAll. If a picture needs more, the reading ends
  // with kNoRoom after the header.
  explicit JpegReader(std::span<std::uint8_t> rows, std::span<std::uint8_t> scans = {}) noexcept;

  JpegReader(const JpegReader&) = delete;
  JpegReader& operator=(const JpegReader&) = delete;
  ~JpegReader() = default;

  // Prepares to read a picture, without reading anything. `sink` may be null,
  // to read only the header. `source` and `sink` must last until Step() returns
  // false. JpegReader ignores `reduction` for a progressive picture, and
  // decodes it at an eighth of its size.
  void Begin(core::ByteSource& source, RowSink* sink, JpegReduction reduction = JpegReduction::kNone) noexcept;
  // Does the same for a file that JpegReader can read at any offset.
  // JpegScans::kAll needs such a file.
  void Begin(core::ByteStore& file, RowSink* sink, JpegReduction reduction = JpegReduction::kNone,
             JpegScans scans = JpegScans::kAll) noexcept;

  // Does the next small part of the work. Returns true if there is more to do.
  // Returns false once JpegReader has finished or failed (Status()).
  [[nodiscard]] bool Step() noexcept;

  // Calls Begin(), and then Step() until it returns false.
  JpegStatus Read(core::ByteSource& source, RowSink* sink, JpegReduction reduction = JpegReduction::kNone) noexcept;
  JpegStatus Read(core::ByteStore& file, RowSink* sink, JpegReduction reduction = JpegReduction::kNone,
                  JpegScans scans = JpegScans::kAll) noexcept;

  JpegStatus Status() const noexcept { return status_; }

  // Returns whether JpegReader has read the header. It returns true even for a
  // picture that JpegReader rejects with kUnsupported.
  bool HeaderKnown() const noexcept { return headerKnown_; }
  const JpegHeader& Header() const noexcept { return header_; }

  // Return the reduction at which JpegReader decodes the picture, and the size
  // at that reduction, once it has accepted the header.
  JpegReduction Reduction() const noexcept { return reduction_; }
  std::uint32_t Width() const noexcept { return outWidth_; }
  std::uint32_t Height() const noexcept { return outHeight_; }

  // Returns how many rows JpegReader has passed to the sink.
  std::uint32_t RowsGiven() const noexcept { return rowsGiven_; }
  // Return how many segments and scans JpegReader skipped because it does not
  // need them, and how many bytes between segments were not a marker.
  std::uint32_t SegmentsPassedOver() const noexcept { return segmentsPassedOver_; }
  std::uint32_t ScansPassedOver() const noexcept { return scansPassedOver_; }
  std::uint32_t JunkBytes() const noexcept { return junkBytes_; }
  // Returns kAll once JpegReader has accepted the header of a progressive
  // picture whose rows it decodes with JpegScans::kAll. Otherwise returns
  // kFirst.
  JpegScans Scans() const noexcept { return recording_ ? JpegScans::kAll : JpegScans::kFirst; }
  // For JpegScans::kAll, return how many scans JpegReader decodes, and how many
  // scans of Y it left out because they did not fit in the memory for scans or
  // came after the first kMostScans.
  std::uint32_t ScansRecorded() const noexcept { return scanTotal_; }
  std::uint32_t ScansLeftOut() const noexcept { return scansLeftOut_; }

 private:
  static constexpr std::size_t kMostComponents = 4;
  // The alignment that the card's driver needs to transfer whole sectors into a
  // buffer without a copy.
  static constexpr std::size_t kBufferAlignment = 4;

  struct Huffman {
    bool defined = false;
    // The values, in the order of their codes.
    std::array<std::uint8_t, 256> values{};
    // For each code length from 1 to 16, the largest code of that length (-1 if
    // none), and the index of its first value minus its first code.
    std::array<std::int32_t, 18> largest{};
    std::array<std::int32_t, 17> offset{};
    // For each combination of the next 8 bits, the length of the code at their
    // start (0 if the code is longer than 8 bits), and the code's value.
    std::array<std::uint8_t, 256> fastLength{};
    std::array<std::uint8_t, 256> fastValue{};
  };

  struct Component {
    std::uint8_t id = 0;
    std::uint8_t across = 0;  // Sampling, 1 to 4.
    std::uint8_t down = 0;
    std::uint8_t table = 0;  // Quantization table.
    // The component's Huffman tables and last average in the current scan.
    std::uint8_t dcTable = 0;
    std::uint8_t acTable = 0;
    std::int32_t last = 0;
  };

  // A position in the file, with the bytes and bits that JpegReader has
  // buffered there. JpegScans::kAll has one for each scan.
  struct Input {
    std::uint8_t* data = nullptr;
    std::size_t size = kInputBytes;  // The size of `data` in bytes, a multiple of a sector.
    std::size_t at = 0;
    std::size_t end = 0;
    std::uint32_t offset = 0;  // The file offset of the next read.
    bool ended = false;
    bool failed = false;
    // The buffered bits of the coded data are the top `bitCount` bits of
    // `bits`. MoreBits() has added `zeroBits` zeros to them past the end of the
    // data. If fewer bits are left than that, JpegReader has consumed a zero.
    std::uint32_t bits = 0;
    unsigned bitCount = 0;
    unsigned zeroBits = 0;
    bool dataEnded = false;       // Whether the data has reached a marker or the end of the file.
    std::uint8_t dataMarker = 0;  // That marker, or 0 for the end of the file.
  };

  // A recorded scan of a progressive picture.
  struct Scan {
    Input in;
    // The scan's components in order, with the Huffman table and the last
    // average of each. A scan of other coefficients has one component. A scan
    // that refines averages has no tables.
    std::array<const Huffman*, kMostComponents> tables{};
    std::array<std::int32_t, kMostComponents> last{};
    std::array<std::uint8_t, kMostComponents> components{};
    std::uint8_t count = 0;
    std::uint8_t start = 0;  // T.81's Ss and Se: the first and the last coefficient in the scan.
    std::uint8_t end = 0;
    std::uint8_t high = 0;  // T.81's Ah: 0 if the scan holds the first bits of its coefficients.
    std::uint8_t low = 0;   // T.81's Al: the number of low bits that the scan leaves to later scans.
    std::uint8_t nextRestart = 0;
    std::uint16_t restartInterval = 0;
    std::uint32_t toRestart = 0;
    // How many of the next blocks have no new coefficient in this scan.
    std::uint32_t endOfBand = 0;
  };

  enum class Stage : std::uint8_t {
    kStart,     // Nothing has been read yet.
    kMarker,    // Looking for the next marker.
    kSegment,   // In a marker segment.
    kSkipScan,  // Skipping the coded data of a scan.
    kDecode,    // Decoding the only scan that JpegReader needs.
    kAverages,  // Reading the averages of an MCU row (JpegScans::kAll).
    kBlocks,    // Adding the other coefficients, and making that row's pixels (JpegScans::kAll).
    kGive,      // Passing the rows of a complete MCU row to the sink.
    kDone,      // Finished or failed.
  };

  // The kind of the current segment.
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
  // Handles the end of the file between segments or in skipped data. Fails with
  // kSourceFailed if the source failed. Otherwise calls StartScans() if
  // recording_ is true, or fails with `otherwise`.
  bool EndOfFile(JpegStatus otherwise) noexcept;
  // Uses the memory for rows as the input buffer, if it holds at least two
  // sectors, until JpegReader has found all the scans. No row needs that memory
  // earlier.
  void ReadThroughRows() noexcept;
  // Records the scan whose header JpegReader has just read, or skips it.
  // Returns false, with the status set, if the file has not defined the scan's
  // tables.
  bool RecordScan(unsigned count, unsigned start, unsigned end, unsigned high, unsigned low) noexcept;
  // Gives each recorded scan its buffer, and begins the rows. Fails if none of
  // the scans holds the first bits of Y's averages.
  bool StartScans() noexcept;
  bool DecodeAverages() noexcept;
  bool DecodeBlocks() noexcept;
  // Decodes one MCU or block of a scan of averages into averages_.
  bool DecodeAverageUnit(Scan& scan, std::uint32_t unitX, std::uint32_t unitRow) noexcept;
  // Reads the other coefficients of a block from their scans, and transforms
  // the block into pixels.
  bool FinishBlock(std::uint32_t blockX, std::uint32_t blockRow) noexcept;
  // Decode a block's part of a scan that holds the first bits of its
  // coefficients, or of a scan that refines them. They return false if the data
  // is invalid.
  bool DecodeFirstBits(Scan& scan) noexcept;
  bool DecodeRefinement(Scan& scan) noexcept;
  // Counts an MCU or block of a recorded scan in its restart interval. At the
  // end of an interval, first reads the restart marker. Returns false, with the
  // status set, if the marker is missing.
  bool RestartScan(Scan& scan) noexcept;
  // Call this after decoding. Fails if the source failed, if the data ran out,
  // or if `decoded` is false.
  bool Check(bool decoded) noexcept;
  // Prepares to decode the scan whose header JpegReader has just read.
  bool StartRows() noexcept;
  // Decodes one MCU. Returns false, with the status set, if its data is
  // invalid.
  bool DecodeMcu() noexcept;
  // Decode a block into block_, or only its average. If `wanted` is false, they
  // only consume the block's data. They return false if the data is invalid.
  bool DecodeBlock(Component& component, bool wanted) noexcept;
  bool DecodeAverage(Component& component, bool wanted) noexcept;
  // Transforms block_ into pixels, at a position in the MCU row in blocks.
  void MakePixels(std::uint32_t blockX, std::uint32_t blockY) noexcept;
  // Reads restart marker `next` at the end of a restart interval, and advances
  // `next`. Returns an error if the marker is missing.
  JpegStatus Restart(std::uint8_t& next) noexcept;

  // Reads a byte through the buffer of in_. Returns false at the end of the
  // source, or if the source failed, and sets in_.ended or in_.failed.
  bool Byte(std::uint8_t& out) noexcept;
  // Fills `dst`, and subtracts its bytes from segmentLeft_. Returns false, with
  // the status set, if the source failed or ended first.
  bool Fill(std::span<std::uint8_t> dst) noexcept;
  // Read bits of a scan's coded data, without the 0 that follows each byte
  // 0xFF. Past the end of the data (a marker, or the end of the file), the bits
  // are 0. Check() fails if JpegReader has consumed one of them.
  void MoreBits() noexcept;
  std::uint32_t PeekBits(unsigned count) noexcept;
  void SkipBits(unsigned count) noexcept;
  bool Bit() noexcept;
  std::int32_t ReceiveExtend(unsigned count) noexcept;
  // Decodes the next value with a Huffman table. Returns -1 if the next bits
  // are not a code of the table.
  std::int32_t DecodeValue(const Huffman& table) noexcept;
  // The same for a code of more than 8 bits.
  std::int32_t DecodeLongCode(const Huffman& table) noexcept;
  // Discards the buffered bits, as after a restart marker.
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

  // The buffer for reading the source or the file from its start, and the
  // current position.
  std::array<std::uint8_t, kInputBytes> input_{};
  Input in_;
  // Whether the last byte outside decoded data was 0xFF.
  bool sawFF_ = false;

  JpegHeader header_;
  bool headerKnown_ = false;
  bool frameSeen_ = false;
  std::uint8_t frameMarker_ = 0;
  std::int32_t adobeTransform_ = -1;  // The color transform in an Adobe segment, or -1 without one.
  std::uint16_t restartInterval_ = 0;
  std::uint8_t componentCount_ = 0;
  std::array<Component, kMostComponents> components_{};
  std::array<Huffman, 8> huffman_{};  // Four for averages, then four for the others.
  // The copy of each of those tables in scanMemory_, or null if no recorded
  // scan uses the current table.
  std::array<const Huffman*, 8> recorded_{};
  std::array<std::array<std::uint16_t, 64>, 4> quantization_{};  // In the order in which a file stores coefficients.
  std::array<bool, 4> quantizationDefined_{};

  // The current segment, and how many of its bytes are left.
  Segment segment_ = Segment::kPass;
  std::size_t segmentLeft_ = 0;

  // The current scan: its components in order, and its position.
  std::array<std::uint8_t, kMostComponents> scanComponents_{};
  std::uint8_t scanCount_ = 0;
  std::uint8_t successive_ = 0;  // T.81's Al: the number of low bits that the scan leaves out.
  bool interleaved_ = false;
  std::uint32_t mcusAcross_ = 0;
  std::uint32_t mcusDown_ = 0;
  std::uint32_t mcuX_ = 0;
  std::uint32_t mcuY_ = 0;
  std::uint32_t mcusToRestart_ = 0;
  std::uint8_t nextRestart_ = 0;

  // The members from here to scannedTo_ are for JpegScans::kAll.
  // Whether JpegReader decodes every scan of this picture, and whether it left
  // out the scan with the first bits of Y's averages.
  bool recording_ = false;
  bool averagesLeftOut_ = false;
  // The recorded scans, in the file's order.
  std::array<Scan*, kMostScans> scans_{};
  std::uint32_t scanTotal_ = 0;
  std::uint32_t scansLeftOut_ = 0;
  // Y's quantization table, as it was at the first recorded scan.
  const std::array<std::uint16_t, 64>* steps_ = nullptr;
  // Y's averages for an MCU row, with `averagesAcross_` in each row of blocks.
  std::span<std::int16_t> averages_;
  std::uint32_t averagesAcross_ = 0;
  // The number of Y's blocks across and down the picture, and how many rows of
  // them an MCU row has.
  std::uint32_t blocksAcross_ = 0;
  std::uint32_t blocksDown_ = 0;
  std::uint32_t blockRowsPerMcu_ = 1;
  // The position in the MCU row: the scan of averages and its MCU or block, and
  // then the block that receives its other coefficients.
  std::uint32_t scanAt_ = 0;
  std::uint32_t unitX_ = 0;
  std::uint32_t unitRow_ = 0;
  // The number of recorded scans that hold other coefficients.
  std::uint32_t otherScans_ = 0;
  // The current block's coefficients before multiplication by their
  // quantization steps, in the order in which a file stores them, and the index
  // of the last coefficient with a value. All coefficients after that index are
  // 0, even between blocks and pictures, so JpegReader does not examine or
  // clear them.
  std::array<std::int32_t, 64> scanned_{};
  std::uint32_t scannedTo_ = 0;

  // The layout of the MCU row in rowMemory_: `rowsPerMcu_` rows of
  // `bufferWidth_` pixels.
  std::uint32_t blockSide_ = 8;  // The width and height of a decoded block: 8 divided by the reduction.
  std::uint32_t bufferWidth_ = 0;
  std::uint32_t rowsPerMcu_ = 0;
  std::uint32_t outWidth_ = 0;
  std::uint32_t outHeight_ = 0;
  std::uint32_t rowsGiven_ = 0;
  std::uint32_t rowsMade_ = 0;  // The number of the picture's rows that JpegReader has decoded.

  // The current block's coefficients, by their positions in the block, and the
  // values between the two passes of the transform. Then whether the block has
  // other coefficients, and their rightmost and lowest positions.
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
