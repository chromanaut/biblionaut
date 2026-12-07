#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_source.h"
#include "draw/row_sink.h"

// Reading a GIF picture, as CompuServe's specification of GIF89a has it
// (which reads GIF87a's files too).
//
// A picture is read from a ByteSource a piece at a time and never held
// whole: first its header, the logical screen's descriptor, which says how
// large it is, and then, if they are wanted, its rows, top first, each
// given to a RowSink as soon as it is whole. All that is kept of the
// picture is the row being read and the tables its compressed data is
// undone with.
//
// What is read:
//
//   - The first image of the file, in its own colour table or the file's
//     global one, at any of the minimum code sizes GIF has (2 to 8, so
//     codes of 3 to 9 bits to begin with, up to 12).
//   - Transparency, by the Graphic Control Extension last before the
//     image, which names the colour that stands for "none".
//   - An image that does not fill the screen, or that reaches past it:
//     where it lies on the screen, and no further.
//
// What is given out is 8-bit gray, a byte a pixel, as the picture looks on
// white paper: a colour as the gray it looks (GrayOf() in draw/gray.h), the
// colour that stands for "none" white, and the screen where the image does
// not lie white. An index past the end of the colour table, or where there
// is no table, is black.
//
// What is not read:
//
//   - Interlaced images. The header is read, and the rows refused
//     (kInterlaced) once the image's own descriptor says so: its rows come
//     in four passes over the whole of it, and so cannot be given a row at
//     a time.
//   - Every image after the first: an animated picture is read as its
//     first, and the rest of the file is not read.
//   - The screen's background colour, and its aspect ratio: the picture is
//     laid on the page.
//   - Comments, text drawn over the picture, and the extensions of
//     applications: passed over, and counted.
//
// The file is not trusted. Whatever its bytes are, reading ends in a
// status. A file whose compressed data ends before the image's last pixel,
// by its end code or its last block, is cut short (kTruncated), as one
// whose bytes end is: the rows before were given. Data after the image's
// last pixel is not read.
//
// Memory. The tables the compressed data is undone with, kTableBytes, and
// room for one row (RowBytesFor()) are the caller's, and given when the
// reader is made. Reading only the header needs neither, and either may be
// empty for that. The object itself holds the colour table as grays and
// one block of the data: about 0.6 KB.
//
// One call's work. Step() does one of these and returns: it reads GIF's
// signature and the screen's descriptor; or a colour table; or the start
// of a block, an extension's label or an image's descriptor with it; or
// one block of an extension's data; or the image's code size; or gives a
// row of the screen above or below the image, which is white; or it undoes
// up to kPixelsPerStep of the image's pixels from up to kDataBytesPerStep
// of its compressed data, and if that completes a row, gives it. The data
// is in blocks of 1 to 255 bytes, each after its length: so the most a
// call takes from its source, whatever the file, is MostInputPerStep(),
// 2,304 bytes, for data in blocks of one byte.
//
// Used by one task.

namespace bn::draw {

// How reading a picture has gone.
enum class GifStatus : std::uint8_t {
  kOk = 0,        // Well so far, or to the end.
  kNotGif,        // It does not begin with GIF's signature, `GIF87a` or `GIF89a`.
  kBadHeader,     // Its screen is of no size.
  kBadBlock,      // Where a block begins, a byte that begins none GIF has.
  kNoImage,       // It ends, by its trailer, before its first image.
  kBadData,       // Its compressed data is not what GIF's makes, or its code size is not one GIF has.
  kTruncated,     // It ended before its last row. The rows before that were given.
  kInterlaced,    // Its first image is interlaced. The header was read; no rows are given.
  kNoRoom,        // The tables or the room for rows it was given are too small for this picture.
  kSourceFailed,  // The source reported an error.
};

// The name of a status, for diagnostics: "ok", "not gif", ...
const char* GifStatusName(GifStatus status) noexcept;

// What a picture's header, the logical screen's descriptor, says.
struct GifHeader {
  std::uint32_t width = 0;  // In pixels: from 1 to 65,535.
  std::uint32_t height = 0;
  bool version89 = false;     // `GIF89a`, where false is `GIF87a`.
  std::uint16_t colours = 0;  // Entries of the global colour table: 2 to 256, or 0 where there is none.
};

// Reads one GIF picture after another. The rows it gives a RowSink stay as
// they are until the next call of Step().
class GifReader final {
 public:
  // The tables it needs for reading rows: exactly this much, or more.
  static constexpr std::size_t kTableBytes = 16384;
  // The most pixels one Step() undoes, and the most bytes of compressed
  // data it takes for them.
  static constexpr std::size_t kPixelsPerStep = 1024;
  static constexpr std::size_t kDataBytesPerStep = 1024;
  // The longest a block of data or of an extension may be.
  static constexpr std::size_t kBlockBytes = 255;

  // How much room the rows of a picture need: one row, a byte a pixel.
  static std::uint64_t RowBytesFor(const GifHeader& header) noexcept { return header.width; }

  // The most bytes one Step() takes from its source, whatever the file.
  static constexpr std::size_t MostInputPerStep() noexcept {
    // Undoing pixels: each byte of data it takes may be a block of its
    // own, after its length; the last block it reads may be read whole
    // with only its first byte taken; and the end of the data, a block's
    // length of nothing, may follow.
    constexpr std::size_t kData = (2 * kDataBytesPerStep) + kBlockBytes + 1;
    // A colour table, with nothing before it in the same call.
    constexpr std::size_t kTable = 768;
    return kData > kTable ? kData : kTable;
  }

  // `tables` and `rows` are where the reader undoes a picture's compressed
  // data and keeps its row. Both are the caller's and have to last as long
  // as the reader is used. Either may be empty, or too small, if only
  // headers will be read: a picture whose rows are asked for and do not fit
  // is refused with kNoRoom once its header has been read.
  GifReader(std::span<std::uint8_t> tables, std::span<std::uint8_t> rows) noexcept;

  GifReader(const GifReader&) = delete;
  GifReader& operator=(const GifReader&) = delete;
  ~GifReader() = default;

  // Gets ready to read a picture from `source`, which has to last until
  // the reading is done. With a sink, Step() reads on through the
  // picture's rows and gives each to it. Without one it stops once the
  // header has been read and checked: Header() then says what it says.
  // Reads nothing yet.
  void Begin(core::ByteSource& source, RowSink* sink) noexcept;

  // Does the next piece of the reading, a bounded amount (see above).
  // Returns true if there is more to do, false once the header has been
  // read (without a sink), every row has been given, or the reading has
  // failed: Status() says which.
  [[nodiscard]] bool Step() noexcept;

  // Begin(), and Step() until there is no more.
  GifStatus Read(core::ByteSource& source, RowSink* sink) noexcept;

  GifStatus Status() const noexcept { return status_; }

  // Whether the header has been read and checked, and what it says.
  bool HeaderKnown() const noexcept { return headerKnown_; }
  const GifHeader& Header() const noexcept { return header_; }

  // Whether the first image has a colour that stands for "none", once its
  // descriptor has been read.
  bool Transparent() const noexcept { return transparent_; }

  // How many rows have been given to the sink.
  std::uint32_t RowsGiven() const noexcept { return rowsGiven_; }
  // How many extensions before the first image were passed over: every one
  // but a Graphic Control Extension that was taken.
  std::uint32_t ExtensionsPassedOver() const noexcept { return passedOver_; }

 private:
  static constexpr std::size_t kScreenBytes = 13;  // The signature and the screen's descriptor.
  static constexpr std::size_t kImageBytes = 9;    // An image's descriptor, after its first byte.
  static constexpr std::uint32_t kMostCodes = 4096;

  enum class Stage : std::uint8_t {
    kScreen,       // Nothing is read yet.
    kGlobalTable,  // The global colour table is next.
    kBlock,        // A block begins next.
    kExtension,    // In an extension: a block of its data, or its end, is next.
    kLocalTable,   // The image's colour table is next.
    kCodeSize,     // The image's code size is next.
    kAbove,        // Giving the rows of the screen above the image.
    kImage,        // Undoing the image's pixels.
    kBelow,        // Giving the rows of the screen below the image.
    kDone,         // Finished, one way or another.
  };

  // What came of asking for the next code.
  enum class Code : std::uint8_t { kGot, kPause, kFailed };

  bool ReadScreen() noexcept;
  bool ReadTable(bool global) noexcept;
  bool StartBlock() noexcept;
  bool StartImage() noexcept;
  bool ReadExtension() noexcept;
  bool ReadCodeSize() noexcept;
  bool GiveWhiteRow() noexcept;
  bool ReadImage() noexcept;
  // The next code of the data into `code`, taking no more of it than this
  // call of Step() may (`taken` so far).
  Code NextCode(std::uint32_t& code, std::size_t& taken) noexcept;
  // Undoes one code: puts its pixels on the stack, last first, and adds to
  // the table. False, with the status set, if it is not one that can come.
  bool TakeCode(std::uint32_t code) noexcept;
  void StartCodes() noexcept;
  // Puts `count` pixels from the stack in the row, where the image lies.
  void PlacePixels(std::size_t count) noexcept;
  // The screen's row in hand is whole: gives it, and makes the next white.
  bool GiveRow() noexcept;
  // Reads `dst` whole from the source, or as much of it as there is.
  // False, with the status set, if the source failed or ended first.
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
  // The colour table the image is drawn in, as the grays its entries are;
  // black past its end, and white for the colour that stands for "none".
  std::array<std::uint8_t, 256> gray_{};
  bool transparent_ = false;
  std::uint8_t transparentIndex_ = 0;
  std::uint16_t localColours_ = 0;  // Entries of the image's own table, while it is read.

  // The extension being read: whether it is a Graphic Control Extension,
  // whether its first block of data is next, and whether it was taken.
  bool control_ = false;
  bool firstBlock_ = false;
  bool taken_ = false;
  std::uint32_t passedOver_ = 0;

  // The image: where it lies on the screen, and how far its pixels have
  // come.
  std::uint32_t left_ = 0;
  std::uint32_t top_ = 0;
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  std::uint32_t x_ = 0;  // The next pixel's column in the image, and its row.
  std::uint32_t y_ = 0;

  // The compressed data: the block in hand, and how much of it is taken.
  std::array<std::uint8_t, kBlockBytes> block_{};
  std::size_t blockLength_ = 0;
  std::size_t blockAt_ = 0;
  std::uint32_t bits_ = 0;  // Bits of the data read and not yet taken, the next lowest.
  unsigned bitCount_ = 0;

  // Undoing the codes, as GIF's variant of LZW has it.
  unsigned minimumSize_ = 0;  // The code size the data begins with, less one.
  unsigned codeSize_ = 0;
  std::uint32_t clear_ = 0;
  std::uint32_t next_ = 0;      // The code the next string will be given.
  std::uint32_t previous_ = 0;  // The code before, or kMostCodes where there is none since a clear.
  std::uint8_t previousFirst_ = 0;
  std::size_t stacked_ = 0;  // Pixels waiting on the stack.

  std::span<std::uint8_t> row_;
  std::uint32_t rowsGiven_ = 0;
};

}  // namespace bn::draw
