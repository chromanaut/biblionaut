#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_source.h"
#include "draw/row_sink.h"

// Reads a GIF picture, as CompuServe's specification of GIF89a defines it
// (which also covers GIF87a's files).
//
// The GIF reader reads a picture from a ByteSource a piece at a time and never
// holds the whole picture in memory. It reads the header first, the logical
// screen descriptor, which holds the picture's size, and then, if the caller
// wants them, the rows, top first, passing each row to a RowSink as soon as the
// row is complete. It keeps only the row being decoded and the tables that
// decompress the picture's data.
//
// Supported pictures:
//
//   - The first image of the file, with its own local color table or the
//     file's global one, at any LZW minimum code size that GIF has (2 to 8,
//     so codes start at 3 to 9 bits and grow to 12).
//   - Transparency, from the last Graphic Control Extension before the
//     image, which names the color that marks transparent pixels.
//   - An image that does not fill the screen, or that extends past it: the GIF
//     reader places it where it lies on the screen and clips the rest.
//
// The output is 8-bit gray, one byte per pixel, as the picture looks on
// white paper: a color becomes the gray it looks (GrayOf() in draw/gray.h),
// the transparent color becomes white, and so does the part of the screen
// that the image does not cover. An index past the end of the color table,
// or any index when there is no table, decodes as black.
//
// Not supported:
//
//   - Interlaced images. The GIF reader reads the header, and rejects the rows
//     (kInterlaced) once the image's own descriptor states that the image is
//     interlaced. Its rows come in four passes over the whole image, so the GIF
//     reader cannot pass them on a row at a time.
//   - Every image after the first: the GIF reader reads an animated picture as
//     its first image, and does not read the rest of the file.
//   - The screen's background color and its aspect ratio: the picture is
//     laid on the page.
//   - Comments, plain text extensions (text drawn over the picture) and
//     application extensions: the GIF reader skips and counts them.
//
// The file is not trusted. Whatever bytes the file holds, reading ends in a
// status. A file whose compressed data ends before the image's last pixel, at
// its end code or at its last sub-block, is truncated (kTruncated), just as a
// file that ends early is; the GIF reader has already passed on the rows before
// that point. The GIF reader does not read the data after the image's last
// pixel.
//
// Memory. The caller supplies the LZW tables, kTableBytes, and room for one row
// (RowBytesFor()) when it constructs the GIF reader. Reading only the header
// needs neither, and either may then be empty. The object itself holds the
// color table converted to grays and one sub-block of the data: about 0.6 KB.
//
// Work per call. Each call of Step() does one of the following things and
// returns. It reads GIF's signature and the logical screen descriptor. Or it
// reads a color table. Or it reads the start of a block, with an extension's
// label or an image descriptor. Or it reads one sub-block of an extension's
// data. Or it reads the image's LZW code size. Or it passes on a row of the
// screen above or below the image, which is white. Or it decodes up to
// kPixelsPerStep of the image's pixels from up to kDataBytesPerStep of its
// compressed data, and passes on the row if that completes one. The data is
// stored in sub-blocks of 1 to 255 bytes, each preceded by its length. So,
// whatever the file, one call consumes at most MostInputPerStep() bytes from
// its source, 2,304 bytes, for data in one-byte sub-blocks.
//
// Used by one task.

namespace bn::draw {

// The status of reading a picture.
enum class GifStatus : std::uint8_t {
  kOk = 0,        // No error so far, or the reading finished.
  kNotGif,        // The file does not begin with GIF's signature, `GIF87a` or `GIF89a`.
  kBadHeader,     // The screen's width or height is zero.
  kBadBlock,      // Where a block begins, a byte that begins no block that GIF has.
  kNoImage,       // The file ends, at its trailer, before its first image.
  kBadData,       // The compressed data is not valid GIF data, or its code size is not one that GIF has.
  kTruncated,     // The file ended before its last row. The GIF reader passed on the rows before that point.
  kInterlaced,    // The first image is interlaced. The GIF reader read the header and outputs no rows.
  kNoRoom,        // The tables or the room for rows that the caller supplied are too small for this picture.
  kSourceFailed,  // The source reported an error.
};

// The name of a status, for diagnostics: "ok", "not gif", ...
const char* GifStatusName(GifStatus status) noexcept;

// The fields of a picture's header, the logical screen descriptor.
struct GifHeader {
  std::uint32_t width = 0;  // In pixels: from 1 to 65,535.
  std::uint32_t height = 0;
  bool version89 = false;     // `GIF89a`, where false is `GIF87a`.
  std::uint16_t colours = 0;  // Entries of the global color table: 2 to 256, or 0 where there is none.
};

// Reads one GIF picture after another. The rows it passes to a RowSink stay
// unchanged until the next call of Step().
class GifReader final {
 public:
  // The tables that the GIF reader needs for reading rows: exactly this much,
  // or more.
  static constexpr std::size_t kTableBytes = 16384;
  // The most pixels that one Step() decodes, and the most bytes of
  // compressed data that it consumes for them.
  static constexpr std::size_t kPixelsPerStep = 1024;
  static constexpr std::size_t kDataBytesPerStep = 1024;
  // The longest that a sub-block of data or of an extension may be.
  static constexpr std::size_t kBlockBytes = 255;

  // How much room the rows of a picture need: one row, at one byte per pixel.
  static std::uint64_t RowBytesFor(const GifHeader& header) noexcept { return header.width; }

  // The most bytes that one Step() consumes from its source, whatever the
  // file.
  static constexpr std::size_t MostInputPerStep() noexcept {
    // Decoding pixels: each byte of data that the call consumes may be a
    // sub-block by itself, after its length byte; the GIF reader may read the
    // last sub-block completely and consume only its first byte; and the end of
    // the data, a length byte of zero, may follow.
    constexpr std::size_t kData = (2 * kDataBytesPerStep) + kBlockBytes + 1;
    // A color table, with nothing before it in the same call.
    constexpr std::size_t kTable = 768;
    return kData > kTable ? kData : kTable;
  }

  // `tables` and `rows` are where the GIF reader decompresses a picture's data
  // and keeps its row. The caller supplies both, and they must last as long as
  // the GIF reader is in use. Either may be empty, or too small, if the GIF
  // reader will read only headers: if the caller requests a picture's rows and
  // they do not fit, the GIF reader rejects the picture with kNoRoom once it
  // has read the header.
  GifReader(std::span<std::uint8_t> tables, std::span<std::uint8_t> rows) noexcept;

  GifReader(const GifReader&) = delete;
  GifReader& operator=(const GifReader&) = delete;
  ~GifReader() = default;

  // Prepares to read a picture from `source`, which must last until the
  // reading finishes. With a sink, Step() continues through the picture's rows
  // and passes each row to the sink. Without one, Step() stops once it has
  // read and checked the header, and Header() then returns the header's
  // fields. Begin() reads nothing.
  void Begin(core::ByteSource& source, RowSink* sink) noexcept;

  // Does the next piece of the reading, a bounded amount (see above). Returns
  // true if there is more to do, and false once the GIF reader has read the
  // header (without a sink), has passed on every row, or has failed: Status()
  // reports which.
  [[nodiscard]] bool Step() noexcept;

  // Calls Begin(), and then Step() until it returns false.
  GifStatus Read(core::ByteSource& source, RowSink* sink) noexcept;

  GifStatus Status() const noexcept { return status_; }

  // Whether the GIF reader has read and checked the header, and the header's
  // fields.
  bool HeaderKnown() const noexcept { return headerKnown_; }
  const GifHeader& Header() const noexcept { return header_; }

  // Whether the first image has a transparent color, once the GIF reader has
  // read the image's descriptor.
  bool Transparent() const noexcept { return transparent_; }

  // Whether the GIF reader has read the first image's descriptor, and how many
  // pixels it decodes for that image: the image's width times the number of
  // its rows that lie on the screen. The GIF reader decodes the pixels of
  // those rows that lie past the screen's right edge too, because the data
  // stores a row's pixels in order. So an image up to 65,535 pixels wide can
  // cost far more work than the screen's size suggests, and a caller that
  // limits the work for a picture checks this count as well as the header. The
  // GIF reader outputs no row before it has read the descriptor.
  bool ImageKnown() const noexcept { return imageKnown_; }
  std::uint64_t ImagePixels() const noexcept;

  // How many rows the GIF reader has passed to the sink.
  std::uint32_t RowsGiven() const noexcept { return rowsGiven_; }
  // How many extensions before the first image the GIF reader skipped: every
  // one except a Graphic Control Extension that it accepted.
  std::uint32_t ExtensionsPassedOver() const noexcept { return passedOver_; }

 private:
  static constexpr std::size_t kScreenBytes = 13;  // The signature and the logical screen descriptor.
  static constexpr std::size_t kImageBytes = 9;    // An image descriptor, after its first byte.
  static constexpr std::uint32_t kMostCodes = 4096;

  enum class Stage : std::uint8_t {
    kScreen,       // Nothing has been read yet.
    kGlobalTable,  // The global color table comes next.
    kBlock,        // A block begins next.
    kExtension,    // In an extension: a sub-block of its data, or its end, comes next.
    kLocalTable,   // The image's color table comes next.
    kCodeSize,     // The image's code size comes next.
    kAbove,        // Passing on the rows of the screen above the image.
    kImage,        // Decoding the image's pixels.
    kBelow,        // Passing on the rows of the screen below the image.
    kDone,         // Finished, one way or another.
  };

  // The result of reading the next code.
  enum class Code : std::uint8_t { kGot, kPause, kFailed };

  bool ReadScreen() noexcept;
  bool ReadTable(bool global) noexcept;
  bool StartBlock() noexcept;
  bool StartImage() noexcept;
  bool ReadExtension() noexcept;
  bool ReadCodeSize() noexcept;
  bool GiveWhiteRow() noexcept;
  bool ReadImage() noexcept;
  // Reads the next code of the data into `code`, consuming no more of the
  // data than this call of Step() may (`taken` so far).
  Code NextCode(std::uint32_t& code, std::size_t& taken) noexcept;
  // Decodes one code: pushes its pixels onto the stack, last pixel first,
  // and adds an entry to the table. Returns false, with the status set, if
  // the code cannot appear at this point.
  bool TakeCode(std::uint32_t code) noexcept;
  void StartCodes() noexcept;
  // Moves `count` pixels from the stack into the row, where the image lies.
  void PlacePixels(std::size_t count) noexcept;
  // The current row of the screen is complete: passes it on, and fills the
  // next row with white.
  bool GiveRow() noexcept;
  // Fills all of `dst` from the source, or as much of it as the source holds.
  // Returns false, with the status set, if the source failed or ended first.
  bool Fill(std::span<std::uint8_t> dst) noexcept;
  bool Fail(GifStatus status) noexcept;
  bool Finish() noexcept;

  std::uint16_t Prefix(std::uint32_t code) const noexcept;
  void SetPrefix(std::uint32_t code, std::uint32_t prefix) noexcept;

  std::span<std::uint8_t> tables_;
  std::span<std::uint8_t> rowMemory_;

  core::ByteSource* source_ = nullptr;
  RowSink* sink_ = nullptr;
  GifStatus status_ = GifStatus::kOk;
  Stage stage_ = Stage::kDone;

  GifHeader header_;
  bool headerKnown_ = false;
  // The color table that the image uses, as the grays of its entries; black
  // past its end, and white for the transparent color.
  std::array<std::uint8_t, 256> gray_{};
  bool transparent_ = false;
  std::uint8_t transparentIndex_ = 0;
  std::uint16_t localColours_ = 0;  // Entries of the image's local table, while the GIF reader reads it.

  // The extension being read: whether it is a Graphic Control Extension,
  // whether its first sub-block of data comes next, and whether the GIF reader
  // accepted it.
  bool control_ = false;
  bool firstBlock_ = false;
  bool taken_ = false;
  std::uint32_t passedOver_ = 0;

  // The image: whether the GIF reader has read its descriptor, where it lies on
  // the screen, and how far the GIF reader has decoded its pixels.
  bool imageKnown_ = false;
  std::uint32_t left_ = 0;
  std::uint32_t top_ = 0;
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  std::uint32_t x_ = 0;  // The next pixel's column in the image, and its row.
  std::uint32_t y_ = 0;

  // The compressed data: the current sub-block, and how much of it the GIF
  // reader has consumed.
  std::array<std::uint8_t, kBlockBytes> block_{};
  std::size_t blockLength_ = 0;
  std::size_t blockAt_ = 0;
  std::uint32_t bits_ = 0;  // Bits of the data read and not yet consumed, the next bit lowest.
  unsigned bitCount_ = 0;

  // Decoding the codes, as GIF's variant of LZW defines it.
  unsigned minimumSize_ = 0;  // The code size at which the data begins, minus one.
  unsigned codeSize_ = 0;
  std::uint32_t clear_ = 0;
  std::uint32_t next_ = 0;      // The code that the next string will receive.
  std::uint32_t previous_ = 0;  // The previous code, or kMostCodes where there is none since a clear.
  std::uint8_t previousFirst_ = 0;
  std::size_t stacked_ = 0;  // Pixels waiting on the stack.

  std::span<std::uint8_t> row_;
  std::uint32_t rowsGiven_ = 0;
};

}  // namespace bn::draw
