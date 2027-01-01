#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_source.h"
#include "core/inflate.h"
#include "draw/row_sink.h"

namespace bn::draw {

// The status of reading a picture.
enum class PngStatus : std::uint8_t {
  kOk = 0,        // No error so far, or the reading finished.
  kNotPng,        // The file does not begin with PNG's signature.
  kBadHeader,     // The first chunk is not a header, or is a header that PNG does not allow.
  kBadChecksum,   // A chunk that the picture needs has a wrong CRC.
  kBadChunk,      // PNG does not allow a chunk: it is too long, its name is not four letters, it is a second header
                  // or palette, or it is a palette of the wrong length.
  kUnknownChunk,  // The file has a critical chunk, which a decoder must understand, that this reader does not know.
  kNoPalette,     // An indexed-color picture has no palette before its data.
  kBadData,       // The compressed data is not valid, a row has a filter that PNG does not have, or too many
                  // consecutive `IDAT` chunks are empty.
  kTruncated,     // The file or its compressed data ended before the last row. The sink has every complete row.
  kInterlaced,    // The caller requested the rows of an interlaced picture. Header() is valid.
  kNoRoom,        // The caller's window or memory for rows is too small for this picture. Header() is valid.
  kSourceFailed,  // The source reported an error.
};

// Returns the name of a status, for diagnostics: "ok", "not png", ...
const char* PngStatusName(PngStatus status) noexcept;

// The kind of picture, by the number that PNG assigns it.
enum class PngColour : std::uint8_t {
  kGray = 0,
  kRgb = 2,
  kPalette = 3,
  kGrayAlpha = 4,
  kRgba = 6,
};

// Returns the name of a kind of picture: "gray", "rgb", "palette",
// "gray+alpha", or "rgba".
const char* PngColourName(PngColour colour) noexcept;

// The fields of a picture's header.
struct PngHeader {
  std::uint32_t width = 0;  // In pixels: from 1 to kMaxSide.
  std::uint32_t height = 0;
  std::uint8_t depth = 0;  // Bits per sample: 1, 2, 4, 8, or 16, as the kind of picture allows.
  PngColour colour = PngColour::kGray;
  bool interlaced = false;

  // Returns how many samples a pixel has: 1 to 4.
  std::uint32_t Samples() const noexcept;
  // Returns how many bytes the pixels of a row have, without the filter byte.
  std::uint64_t Stride() const noexcept;
};

// Reads PNG pictures, one at a time: first the header, and then, if the caller
// provides a sink, the rows from the top. It never holds a whole picture in
// memory. docs/pictures.md explains the design.
//
// Call Begin(), and then Step() until it returns false. Status() then returns
// kOk, or the reason for the failure.
//
// The rows are 8-bit gray, as the picture looks on white paper (draw/gray.h).
// The reader decodes every kind and depth of PNG, and applies transparency. It
// rejects the rows of an interlaced picture (kInterlaced), and ignores color
// profiles and the background color. Of an animated picture, it reads only the
// image in the `IDAT` chunks.
//
// The reader accepts any bytes, and always ends in a status. A chunk's CRC
// follows the chunk's data, so the reader may detect damage after it has passed
// some or all of the rows to the sink. Use the picture only if the status is
// kOk.
//
// Used by one task.
class PngReader final {
 public:
  // The smallest window with which the reader can read rows.
  static constexpr std::size_t kWindowBytes = core::Inflater::kWindowBytes;
  // The most bytes of a chunk that one Step() reads.
  static constexpr std::size_t kChunkBytes = 1024;
  // The most bytes of a row that one Step() requests from the inflater.
  static constexpr std::size_t kRowBytesPerStep = 1024;
  // The most consecutive empty `IDAT` chunks that the reader accepts. PNG
  // allows any number, but this limit bounds what one Step() reads.
  static constexpr unsigned kMaxEmptyChunksInARow = 2;
  // The largest width and height that PNG allows.
  static constexpr std::uint32_t kMaxSide = 0x7FFFFFFF;

  // Returns how much memory the rows of a picture need: one row, and one piece
  // of a row (kRowBytesPerStep, or a whole row if it is shorter). Returns 0 for
  // a header that PNG does not allow.
  static std::uint64_t RowBytesFor(const PngHeader& header) noexcept;

  // Returns the most bytes that one Step() reads from its source, for any file.
  static constexpr std::size_t MostInputPerStep() noexcept {
    // The limit for a step that reads a row. An encoder may split the data into
    // chunks of any length, so the inflater may have to cross chunk boundaries
    // before each byte, and once more after the last. Each boundary is the CRC
    // of one chunk and the start of the next, and empty chunks add boundaries.
    constexpr std::size_t kData = core::Inflater::MostInputFor(kRowBytesPerStep);
    constexpr std::size_t kRow = kData + ((kData + 1) * kChunkSeam * (kMaxEmptyChunksInARow + 1));
    // A limit for a step that reads the signature or a chunk other than `IDAT`.
    constexpr std::size_t kChunk = kSignatureBytes + kChunkStartBytes + kChunkBytes + kChecksumBytes;
    // The limit for a step that reads the data after the last row: the
    // boundaries before the next chunk that is not empty, and bytes of that
    // chunk.
    constexpr std::size_t kRest = (kChunkSeam * (kMaxEmptyChunksInARow + 1)) + kChunkBytes;
    constexpr std::size_t kMost = kRow > kChunk ? kRow : kChunk;
    return kMost > kRest ? kMost : kRest;
  }

  // `window` is the inflater's memory (kWindowBytes), and `rows` is the memory
  // for a row (RowBytesFor()). Both must outlast the reader. Both may be empty
  // if the caller needs only headers. If a picture's rows do not fit, the
  // reading ends with kNoRoom after the header.
  PngReader(std::span<std::uint8_t> window, std::span<std::uint8_t> rows) noexcept;

  // The reader holds pointers into itself, so it cannot be copied.
  PngReader(const PngReader&) = delete;
  PngReader& operator=(const PngReader&) = delete;
  ~PngReader() = default;

  // Prepares to read a picture from `source`, and reads nothing yet. With a
  // sink, the reader passes it every row. Without one, the reading ends after
  // the header. `source` and `sink` must last until the reading ends.
  void Begin(core::ByteSource& source, RowPieceSink* sink) noexcept;

  // Does a bounded part of the reading: reads at most MostInputPerStep() bytes,
  // and passes at most one row to the sink. Returns true if there is more to
  // do, and false once the reading has finished or failed.
  [[nodiscard]] bool Step() noexcept;

  // Calls Begin(), and then Step() until it returns false.
  PngStatus Read(core::ByteSource& source, RowPieceSink* sink) noexcept;

  PngStatus Status() const noexcept { return status_; }

  // Returns whether the reader has accepted the header, so that Header() is
  // valid.
  bool HeaderKnown() const noexcept { return headerKnown_; }
  const PngHeader& Header() const noexcept { return header_; }

  // Returns whether the picture has alpha samples, or a `tRNS` chunk that the
  // reader has accepted so far.
  bool Transparent() const noexcept;

  // Returns how many rows the sink has received.
  std::uint32_t RowsGiven() const noexcept { return rowsGiven_; }
  // Return how many chunks the reader has skipped, and how many of those had a
  // wrong CRC.
  std::uint32_t ChunksPassedOver() const noexcept { return passedOver_; }
  std::uint32_t BadChecksumsPassedOver() const noexcept { return badPassedOver_; }

 private:
  static constexpr std::size_t kSignatureBytes = 8;
  static constexpr std::size_t kChunkStartBytes = 8;  // The chunk's length and name.
  static constexpr std::size_t kChecksumBytes = 4;
  static constexpr std::size_t kChunkSeam = kChecksumBytes + kChunkStartBytes;
  static constexpr std::size_t kHeaderBytes = 13;    // The data of `IHDR`.
  static constexpr std::size_t kMostPixelBytes = 8;  // An RGBA pixel with 16 bits per sample.

  // The compressed data of a picture: the data of its consecutive `IDAT`
  // chunks, joined into one source. Checks the CRC of each chunk.
  class DataSource final : public core::ByteSource {
   public:
    // Begins with an `IDAT` chunk of `length` bytes. The caller has already
    // read the start of the chunk from `source`.
    void Start(core::ByteSource& source, std::uint32_t length) noexcept;
    [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override;

    // Returns kOk, or the error if a chunk was invalid or the source failed.
    // The end of the file is not an error here: the data ends, and the inflater
    // reports whether it is incomplete.
    PngStatus Status() const noexcept { return status_; }

   private:
    // Checks the CRC of the current chunk, and starts the next. Returns false
    // if the data has ended, a chunk is invalid, or the source failed.
    bool NextChunk() noexcept;
    bool Fail(PngStatus status) noexcept;

    core::ByteSource* source_ = nullptr;
    PngStatus status_ = PngStatus::kOk;
    bool ended_ = false;
    std::uint32_t left_ = 0;  // The bytes of the current chunk that are not read yet.
    std::uint32_t crc_ = 0;
    unsigned emptyInARow_ = 0;
  };

  enum class Stage : std::uint8_t {
    kSignature,   // The signature comes next.
    kChunkStart,  // The length and name of a chunk come next.
    kChunkData,   // Reading the data of a chunk other than `IDAT`.
    kDataStart,   // zlib's two header bytes come next.
    kRows,        // Reading rows.
    kRest,        // Reading the data after the last row.
    kDone,        // Finished or failed, or Begin() has not been called.
  };

  // How the reader uses the current chunk. It skips a chunk of kind kOther.
  enum class Chunk : std::uint8_t { kHeader, kPalette, kTransparency, kOther };

  bool ReadSignature() noexcept;
  bool StartChunk() noexcept;
  bool ReadChunkData() noexcept;
  bool StartData() noexcept;
  bool ReadRow() noexcept;
  // Reads the next bytes of the data after the last row, so that data_ checks
  // the CRC of every data chunk.
  bool ReadRest() noexcept;
  // Fills `dst` from the source. Returns false, and sets the status, if the
  // source fails or ends first.
  bool Fill(std::span<std::uint8_t> dst) noexcept;
  // Uses or skips a chunk that the reader has read completely. `sound` is
  // whether its CRC is correct. `bytes` is the chunk's data, unless the chunk
  // is of kind kOther.
  bool TakeChunk(bool sound, std::span<const std::uint8_t> bytes) noexcept;
  bool TakeHeader() noexcept;
  void TakePalette(std::span<const std::uint8_t> bytes) noexcept;
  void TakeTransparency(std::span<const std::uint8_t> bytes) noexcept;
  // Reverses the row's filter for `bytes`, the next bytes of the row, and
  // writes the result into row_.
  void Unfilter(std::span<const std::uint8_t> bytes) noexcept;
  // Converts the complete row in row_ to gray, and passes it to the sink.
  bool FinishRow() noexcept;
  // Fills `gray` with the grays of the row's pixels, from pixel `from` on. Uses
  // the high byte of a 16-bit sample.
  void ToGray(std::size_t from, std::span<std::uint8_t> gray) const noexcept;
  // Returns the status for a failure of the inflater or its source.
  PngStatus DataFailure() const noexcept;
  bool Fail(PngStatus status) noexcept;
  bool Finish() noexcept;

  std::span<std::uint8_t> window_;
  std::span<std::uint8_t> rowMemory_;
  DataSource data_;
  core::Inflater inflater_;

  core::ByteSource* source_ = nullptr;
  RowPieceSink* sink_ = nullptr;
  PngStatus status_ = PngStatus::kOk;
  Stage stage_ = Stage::kDone;

  PngHeader header_;
  bool headerKnown_ = false;
  bool seenPalette_ = false;
  bool seenTransparency_ = false;
  std::uint16_t paletteEntries_ = 0;
  // Whether a `tRNS` chunk named a gray or color as transparent, and the
  // samples of that gray or color.
  bool hasKey_ = false;
  std::array<std::uint16_t, 3> key_{};
  // The gray of each palette entry on white paper, with its alpha applied. The
  // entries past the end of the palette are black.
  std::array<std::uint8_t, 256> paletteGray_{};

  // The current chunk: its use, the bytes that are not read yet, its length,
  // and the CRC of the bytes read so far.
  Chunk chunk_ = Chunk::kOther;
  std::uint32_t chunkLeft_ = 0;
  std::uint32_t chunkLength_ = 0;
  std::uint32_t crc_ = 0;
  std::array<std::uint8_t, kHeaderBytes> headerBytes_{};

  // One row of bytes with the filter reversed. Each byte of the current row
  // replaces the byte above it. Of the row above, the filters need only the
  // bytes that are not replaced yet, and the bytes in corner_.
  std::span<std::uint8_t> row_;
  // The memory for the next bytes from the inflater, and, once the row is
  // complete, for its grays.
  std::span<std::uint8_t> piece_;
  std::size_t filled_ = 0;   // Bytes of the row read so far, including its filter byte.
  std::uint8_t filter_ = 0;  // The row's filter.
  // The bytes of the previous pixel in the current row (left_) and in the row
  // above (corner_), where the current row has already replaced them in row_.
  // They are zeros before a row's first pixel. A pixel smaller than a byte
  // counts as one byte. Each filter updates only the arrays that it uses.
  std::size_t pixelBytes_ = 1;
  std::array<std::uint8_t, kMostPixelBytes> left_{};
  std::array<std::uint8_t, kMostPixelBytes> corner_{};
  std::size_t pixelAt_ = 0;  // The next byte's position in its pixel.
  std::uint32_t rowsGiven_ = 0;

  std::uint32_t passedOver_ = 0;
  std::uint32_t badPassedOver_ = 0;
};

}  // namespace bn::draw
