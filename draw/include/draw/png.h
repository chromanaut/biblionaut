#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_source.h"
#include "core/inflate.h"
#include "draw/row_sink.h"

// Reads a PNG picture, as the W3C's specification of PNG defines it.
//
// The PNG reader reads a picture from a ByteSource a piece at a time and never
// holds the whole picture in memory. It reads the header first, which holds the
// picture's size and kind, and then, if the caller wants them, the rows, top
// first, passing each row to a RowSink as soon as the row is complete. It keeps
// only the row being decoded and the row above it, which PNG's filters refer
// back to.
//
// Supported pictures:
//
//   - Every kind of picture PNG has: grayscale at 1, 2, 4, 8 and 16 bits per
//     sample; truecolor (RGB), grayscale with alpha, and truecolor with
//     alpha (RGBA), at 8 and 16; indexed color from a palette, at 1, 2, 4
//     and 8.
//   - Transparency from an alpha sample, from a palette's alpha values, or
//     from a single gray or color value that marks transparent pixels
//     (`tRNS`).
//
// The output is 8-bit gray, one byte per pixel, as the picture looks on white
// paper: a color becomes the gray it looks (GrayOf() in draw/gray.h), and a
// pixel that is not fully opaque is composited over white in proportion to its
// alpha (OverWhite()). The PNG reader uses the high byte of a 16-bit sample,
// and stretches a sample of fewer than 8 bits to the whole range, so that its
// largest value is white. A palette index past the end of the palette decodes
// as black.
//
// Not supported:
//
//   - Interlaced pictures. The PNG reader reads their header and rejects their
//     rows (kInterlaced). An interlaced picture arrives in seven passes over
//     the whole picture, and none of its rows is complete until the last pass,
//     so the PNG reader cannot read it a row at a time.
//   - Chunks that describe color (`gAMA`, `cHRM`, `sRGB`, `iCCP`, `sBIT`): the
//     PNG reader turns the picture into gray, for paper.
//   - The background color that a picture specifies (`bKGD`): the picture is
//     laid on the page.
//   - Animation. The PNG reader reads an animated picture as its first picture,
//     which its `IDAT` chunks hold.
//   - Text, and every other chunk that a decoder is allowed to skip: the PNG
//     reader skips them.
//
// The file is not trusted. Whatever bytes the file holds, reading ends in a
// status. The PNG reader checks each chunk's CRC as it reads the chunk. A chunk
// with a wrong CRC ends the reading if the picture needs the chunk (`IHDR`,
// `PLTE`, `IDAT`), and the PNG reader skips the chunk otherwise. A chunk's CRC
// follows its data, so by the time the PNG reader finds that a data chunk's CRC
// is wrong, it has already passed on the rows decoded from that chunk. The PNG
// reader does not check the checksum at the end of the compressed data (zlib's
// Adler-32). By the time that checksum arrives, the inflater has already read
// it, because the inflater reads ahead, and every byte of it has passed its
// chunk's CRC check.
//
// Memory. The caller supplies the inflater's window, 32 KB (kWindowBytes), and
// room for two rows (RowBytesFor()) when it constructs the PNG reader. Reading
// only the header needs neither, and either may then be empty. The object
// itself is 3,048 bytes on the device, most of it the inflater and the palette
// converted to grays.
//
// Work per call. Each call of Step() does one of the following things and
// returns. It reads PNG's signature. Or it reads the start of a chunk. Or it
// reads up to kChunkBytes of a chunk and, if that reaches the chunk's end, the
// chunk's CRC. Or it reads the two bytes that begin the compressed data. Or it
// makes one request to the inflater for up to kRowBytesPerStep bytes of a row;
// if that completes the row, the PNG reader reverses the row's filter, converts
// the row to gray and passes it to the sink. The inflater's own bound
// (core::Inflater::MostInputFor()) limits the compressed bytes that such a call
// consumes. Chunk boundaries lie between those bytes: a picture's data may be
// split into chunks of any length, down to one byte, and the PNG reader skips a
// few empty chunks between two chunks that hold data (kMaxEmptyChunksInARow; it
// rejects more). So, whatever the file, one call consumes at most
// MostInputPerStep() bytes from its source: 284,196 bytes, for a file whose
// data is stored one byte per chunk with empty chunks between. Encoders write a
// picture's data in chunks of 8 KB or more, and for such a file a call consumes
// about as much as the inflater does.
//
// Used by one task.

namespace bn::draw {

// The status of reading a picture.
enum class PngStatus : std::uint8_t {
  kOk = 0,        // No error so far, or the reading finished.
  kNotPng,        // The file does not begin with PNG's signature.
  kBadHeader,     // The first chunk is not a header, or not one that PNG allows.
  kBadChecksum,   // A chunk that the picture needs has a wrong CRC.
  kBadChunk,      // A chunk is not one that PNG allows: longer than a chunk may be, with a name that is not four
                  // letters, a second header or palette, or a palette of the wrong length.
  kUnknownChunk,  // A chunk that a decoder must understand to read the picture, and that this reader does not.
  kNoPalette,     // An indexed-color picture has no palette before its data.
  kBadData,       // The compressed data is not valid PNG data, or a row has a filter that PNG does not have.
  kTruncated,     // The file ended before its last row. The PNG reader passed on the rows before that point.
  kInterlaced,    // The rows are interlaced. The PNG reader read the header and outputs no rows.
  kNoRoom,        // The window or the room for rows that the caller supplied is too small for this picture.
  kSourceFailed,  // The source reported an error.
};

// The name of a status, for diagnostics: "ok", "not png", ...
const char* PngStatusName(PngStatus status) noexcept;

// The kind of picture, by the number that PNG assigns it.
enum class PngColour : std::uint8_t {
  kGray = 0,
  kRgb = 2,
  kPalette = 3,
  kGrayAlpha = 4,
  kRgba = 6,
};

// The name of a kind of picture: "gray", "rgb", "palette", "gray+alpha",
// "rgba".
const char* PngColourName(PngColour colour) noexcept;

// The fields of a picture's header.
struct PngHeader {
  std::uint32_t width = 0;  // In pixels: from 1 to kMaxSide.
  std::uint32_t height = 0;
  std::uint8_t depth = 0;  // Bits per sample: 1, 2, 4, 8 or 16, as the kind of picture allows.
  PngColour colour = PngColour::kGray;
  bool interlaced = false;

  // How many samples a pixel has: 1 to 4.
  std::uint32_t Samples() const noexcept;
  // How many bytes a row's pixels take, not counting PNG's filter byte.
  std::uint64_t Stride() const noexcept;
};

// Reads one PNG picture after another. The rows it passes to a RowSink stay
// unchanged until the next call of Step().
class PngReader final {
 public:
  // The window that the PNG reader needs for reading rows: exactly this much,
  // or more.
  static constexpr std::size_t kWindowBytes = core::Inflater::kWindowBytes;
  // The most bytes of a chunk that one Step() reads.
  static constexpr std::size_t kChunkBytes = 1024;
  // The most bytes of a row that one Step() requests from the inflater.
  static constexpr std::size_t kRowBytesPerStep = 1024;
  // The most consecutive empty `IDAT` chunks that the PNG reader skips between
  // two chunks that hold data. No encoder writes an empty one: none of the
  // 2,743 pictures in the books examined has one.
  static constexpr unsigned kMaxEmptyChunksInARow = 2;
  // The largest width and height that PNG allows.
  static constexpr std::uint32_t kMaxSide = 0x7FFFFFFF;

  // How much room the rows of a picture need: two rows, each the larger of
  // its bytes with the filter byte in front of them and its gray output at
  // one byte per pixel. 0 for a header that PNG does not allow.
  static std::uint64_t RowBytesFor(const PngHeader& header) noexcept;

  // The most bytes that one Step() consumes from its source, whatever the
  // file.
  static constexpr std::size_t MostInputPerStep() noexcept {
    // A call that reads a row: the compressed data that the inflater may
    // consume, plus, for each time the inflater reads the source (at most
    // once per byte it consumes, and once more), the ends and starts of as
    // many chunks as may lie between two of its bytes. Each chunk boundary
    // is a CRC and a chunk's start: 12 bytes.
    constexpr std::size_t kData = core::Inflater::MostInputFor(kRowBytesPerStep);
    constexpr std::size_t kRow = kData + ((kData + 1) * kChunkSeam * (kMaxEmptyChunksInARow + 1));
    // A call that reads a chunk: a signature, a chunk's start, its bytes and
    // its CRC.
    constexpr std::size_t kChunk = kSignatureBytes + kChunkStartBytes + kChunkBytes + kChecksumBytes;
    return kRow > kChunk ? kRow : kChunk;
  }

  // `window` and `rows` are where the PNG reader decompresses a picture's data
  // and keeps its rows. The caller supplies both, and they must last as long as
  // the PNG reader is in use. Either may be empty, or too small, if the PNG
  // reader will read only headers: if the caller requests a picture's rows and
  // they do not fit, the PNG reader rejects the picture with kNoRoom once it
  // has read the header.
  PngReader(std::span<std::uint8_t> window, std::span<std::uint8_t> rows) noexcept;

  // The PNG reader holds pointers into itself, so it cannot be copied.
  PngReader(const PngReader&) = delete;
  PngReader& operator=(const PngReader&) = delete;
  ~PngReader() = default;

  // Prepares to read a picture from `source`, which must last until the
  // reading finishes. With a sink, Step() continues through the picture's rows
  // and passes each row to the sink. Without one, Step() stops once it has
  // read and checked the header, and Header() then returns the header's
  // fields. Begin() reads nothing.
  void Begin(core::ByteSource& source, RowSink* sink) noexcept;

  // Does the next piece of the reading, a bounded amount (see above). Returns
  // true if there is more to do, and false once the PNG reader has read the
  // header (without a sink), has passed on every row, or has failed: Status()
  // reports which.
  [[nodiscard]] bool Step() noexcept;

  // Calls Begin(), and then Step() until it returns false.
  PngStatus Read(core::ByteSource& source, RowSink* sink) noexcept;

  PngStatus Status() const noexcept { return status_; }

  // Whether the PNG reader has read and checked the header, and the header's
  // fields.
  bool HeaderKnown() const noexcept { return headerKnown_; }
  const PngHeader& Header() const noexcept { return header_; }

  // Whether the picture has transparency that the PNG reader uses: an alpha
  // sample, or a `tRNS` chunk that the PNG reader accepted.
  bool Transparent() const noexcept;

  // How many rows the PNG reader has passed to the sink.
  std::uint32_t RowsGiven() const noexcept { return rowsGiven_; }
  // How many chunks the PNG reader skipped because it does not use them, and
  // how many chunks that the picture does not need it skipped because their CRC
  // was wrong.
  std::uint32_t ChunksPassedOver() const noexcept { return passedOver_; }
  std::uint32_t BadChecksumsPassedOver() const noexcept { return badPassedOver_; }

 private:
  static constexpr std::size_t kSignatureBytes = 8;
  static constexpr std::size_t kChunkStartBytes = 8;  // The chunk's length and name.
  static constexpr std::size_t kChecksumBytes = 4;
  static constexpr std::size_t kChunkSeam = kChecksumBytes + kChunkStartBytes;
  static constexpr std::size_t kHeaderBytes = 13;  // What `IHDR` holds.

  // The compressed data of a picture, which is stored in consecutive `IDAT`
  // chunks: their data in sequence, as a source that ends where the last of
  // them ends. Checks each chunk's CRC.
  class DataSource final : public core::ByteSource {
   public:
    // `length` is the length of the first `IDAT` chunk, whose start the PNG
    // reader has already read from `source`.
    void Start(core::ByteSource& source, std::uint32_t length) noexcept;
    [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override;

    // kOk unless a chunk was invalid, and the error if one was. The end of
    // the file is not a chunk error: the data ends there, and the inflater
    // reports whether that was too soon.
    PngStatus Status() const noexcept { return status_; }

   private:
    // Ends one chunk and starts the next. Returns false once there is no more
    // data.
    bool NextChunk() noexcept;
    bool Fail(PngStatus status) noexcept;

    core::ByteSource* source_ = nullptr;
    PngStatus status_ = PngStatus::kOk;
    bool ended_ = false;
    std::uint32_t left_ = 0;  // Bytes of the chunk being read that remain.
    std::uint32_t crc_ = 0;
    unsigned emptyInARow_ = 0;
  };

  enum class Stage : std::uint8_t {
    kSignature,   // Nothing has been read yet.
    kChunkStart,  // A chunk begins next.
    kChunkData,   // In the middle of a chunk other than `IDAT`.
    kDataStart,   // The first two bytes of the compressed data come next.
    kRows,        // In the rows.
    kDone,        // Finished, one way or another.
  };

  // What the PNG reader does with a chunk once it has read all of it.
  enum class Chunk : std::uint8_t { kHeader, kPalette, kTransparency, kOther };

  bool ReadSignature() noexcept;
  bool StartChunk() noexcept;
  bool ReadChunkData() noexcept;
  bool StartData() noexcept;
  bool ReadRow() noexcept;
  // Fills all of `dst` from the source, or as much of it as the source holds.
  // Returns false, with the status set, if the source failed or ended first.
  bool Fill(std::span<std::uint8_t> dst) noexcept;
  // Handles a chunk that the PNG reader has read completely, whether its CRC is
  // correct or not. `bytes` is the chunk's data, if the PNG reader keeps chunks
  // of that kind.
  bool TakeChunk(bool sound, std::span<const std::uint8_t> bytes) noexcept;
  bool TakeHeader() noexcept;
  void TakePalette(std::span<const std::uint8_t> bytes) noexcept;
  void TakeTransparency(std::span<const std::uint8_t> bytes) noexcept;
  // The row in current_ is complete: reverses its filter and passes it on.
  bool FinishRow() noexcept;
  void Unfilter(std::uint8_t filter) noexcept;
  void ToGray(std::span<const std::uint8_t> row, std::span<std::uint8_t> gray) const noexcept;
  // Why the inflater stopped, as a status of the picture.
  PngStatus DataFailure() const noexcept;
  bool Fail(PngStatus status) noexcept;
  bool Finish() noexcept;

  std::span<std::uint8_t> window_;
  std::span<std::uint8_t> rowMemory_;
  DataSource data_;
  core::Inflater inflater_;

  core::ByteSource* source_ = nullptr;
  RowSink* sink_ = nullptr;
  PngStatus status_ = PngStatus::kOk;
  Stage stage_ = Stage::kDone;

  PngHeader header_;
  bool headerKnown_ = false;
  bool seenPalette_ = false;
  bool seenTransparency_ = false;
  std::uint16_t paletteEntries_ = 0;
  // The gray or color value that marks transparent pixels, in the file's
  // samples, if `tRNS` gave one.
  bool hasKey_ = false;
  std::array<std::uint16_t, 3> key_{};
  // The palette as the grays that its entries look on white paper, with
  // their alpha values applied. Black past the end of the palette.
  std::array<std::uint8_t, 256> paletteGray_{};

  // The chunk being read: its kind, how much of it remains, and its CRC so
  // far.
  Chunk chunk_ = Chunk::kOther;
  std::uint32_t chunkLeft_ = 0;
  std::uint32_t chunkLength_ = 0;
  std::uint32_t crc_ = 0;
  std::array<std::uint8_t, kHeaderBytes> headerBytes_{};

  // The two rows, each rowLength_ bytes: the row being read and the row above
  // it. A row is its filter byte followed by its pixels' bytes. Once the PNG
  // reader has reversed a row's filter, it no longer needs the row above, and
  // the row above's memory receives this row's gray.
  std::span<std::uint8_t> current_;
  std::span<std::uint8_t> previous_;
  std::size_t rowLength_ = 0;
  std::size_t stride_ = 0;  // Bytes of a row's pixels.
  std::size_t filled_ = 0;  // Bytes of the current row read so far, including its filter byte.
  std::uint32_t rowsGiven_ = 0;

  std::uint32_t passedOver_ = 0;
  std::uint32_t badPassedOver_ = 0;
};

}  // namespace bn::draw
