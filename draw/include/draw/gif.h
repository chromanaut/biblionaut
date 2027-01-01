#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_source.h"
#include "draw/row_sink.h"

namespace bn::draw {

// The status of reading a picture.
enum class GifStatus : std::uint8_t {
  kOk = 0,        // No error so far, or the reading finished.
  kNotGif,        // The file does not begin with GIF's signature, `GIF87a` or `GIF89a`.
  kBadHeader,     // The screen's width or height is zero.
  kBadBlock,      // A block begins with a byte that GIF does not define.
  kNoImage,       // The trailer, the byte that ends a GIF, comes before any image.
  kBadData,       // The compressed data or its code size is not valid.
  kTruncated,     // The file or the image's data ended before the last row. The sink has every complete row.
  kInterlaced,    // The first image is interlaced. Header() is valid, and the sink has received no rows.
  kNoRoom,        // The caller's memory for the tables or the row is too small. Header() is valid.
  kSourceFailed,  // The source reported an error.
};

// Returns the name of a status, for diagnostics: "ok", "not gif", ...
const char* GifStatusName(GifStatus status) noexcept;

// The fields of a file's header, the logical screen descriptor. The screen is
// the area on which the file places its images.
struct GifHeader {
  std::uint32_t width = 0;  // In pixels: from 1 to 65,535.
  std::uint32_t height = 0;
  bool version89 = false;     // Whether the file is `GIF89a` instead of `GIF87a`.
  std::uint16_t colours = 0;  // Entries of the global color table: 2 to 256, or 0 if the file has none.
};

// Reads GIF87a and GIF89a pictures, one at a time: first the header, and then,
// if the caller provides a sink, the rows from the top. It never holds a whole
// picture in memory. docs/pictures.md explains the design.
//
// Call Begin(), and then Step() until it returns false. Status() then returns
// kOk, or the reason for the failure.
//
// The rows show the logical screen with the file's first image on it. The
// reader ignores any other images, so it shows only the first frame of an
// animation. The rows are 8-bit gray (draw/gray.h). Transparent pixels and the
// screen around the image are white. The reader rejects an interlaced image
// (kInterlaced).
//
// The reader accepts any bytes, and always ends in a status. It may detect
// damage after it has passed rows to the sink. It reads nothing after the last
// row.
//
// Used by one task.
class GifReader final {
 public:
  // The memory for the LZW tables, which the reader needs to read rows.
  static constexpr std::size_t kTableBytes = 16384;
  // The most pixels that one Step() decodes, and the most bytes of
  // compressed data that it consumes for them.
  static constexpr std::size_t kPixelsPerStep = 1024;
  static constexpr std::size_t kDataBytesPerStep = 1024;
  // The longest sub-block. GIF stores the data of an image or an extension in
  // sub-blocks, each after a byte with its length.
  static constexpr std::size_t kBlockBytes = 255;

  // Returns how much memory the rows of a picture need: one row, with one byte
  // per pixel.
  static std::uint64_t RowBytesFor(const GifHeader& header) noexcept { return header.width; }

  // Returns the most bytes that one Step() reads from its source, for any file.
  static constexpr std::size_t MostInputPerStep() noexcept {
    // The limit for a step that decodes pixels. Each byte of data may be in its
    // own sub-block, after a length byte. The last sub-block may be long, and
    // the reader reads all of it although the step uses only the first byte. A
    // length byte of zero may follow.
    constexpr std::size_t kData = (2 * kDataBytesPerStep) + kBlockBytes + 1;
    // The limit for a step that reads a color table: 256 entries of 3 bytes.
    constexpr std::size_t kTable = 768;
    return kData > kTable ? kData : kTable;
  }

  // `tables` is the memory for the LZW tables (kTableBytes), and `rows` is the
  // memory for a row (RowBytesFor()). Both must outlast the reader. Both may be
  // empty if the caller needs only headers. If a picture does not fit, the
  // reading ends with kNoRoom after the header.
  GifReader(std::span<std::uint8_t> tables, std::span<std::uint8_t> rows) noexcept;

  GifReader(const GifReader&) = delete;
  GifReader& operator=(const GifReader&) = delete;
  ~GifReader() = default;

  // Prepares to read a picture from `source`, and reads nothing yet. With a
  // sink, the reader passes it every row. Without one, the reading ends after
  // the header. `source` and `sink` must last until the reading ends.
  void Begin(core::ByteSource& source, RowSink* sink) noexcept;

  // Does a bounded part of the reading: reads at most MostInputPerStep() bytes,
  // and passes at most one row to the sink. Returns true if there is more to
  // do, and false once the reading has finished or failed.
  [[nodiscard]] bool Step() noexcept;

  // Calls Begin(), and then Step() until it returns false.
  GifStatus Read(core::ByteSource& source, RowSink* sink) noexcept;

  GifStatus Status() const noexcept { return status_; }

  // Returns whether the reader has accepted the header, so that Header() is
  // valid.
  bool HeaderKnown() const noexcept { return headerKnown_; }
  const GifHeader& Header() const noexcept { return header_; }

  // Returns whether the first image has a transparent color. Valid once
  // ImageKnown() is true.
  bool Transparent() const noexcept { return transparent_; }

  // Returns whether the reader has read the first image's descriptor. The sink
  // receives no row before that.
  bool ImageKnown() const noexcept { return imageKnown_; }
  // Returns how many pixels the reader decodes for the image, or 0 before
  // ImageKnown(). An image can be far wider than the screen, and the reader
  // must decode the full width of each row to reach the next row. To limit the
  // work for a picture, check this count as well as the size in the header.
  std::uint64_t ImagePixels() const noexcept;

  // Returns how many rows the sink has received.
  std::uint32_t RowsGiven() const noexcept { return rowsGiven_; }
  // Returns how many extensions before the first image the reader has skipped:
  // all except valid Graphic Control Extensions.
  std::uint32_t ExtensionsPassedOver() const noexcept { return passedOver_; }

 private:
  static constexpr std::size_t kScreenBytes = 13;  // The signature and the logical screen descriptor.
  static constexpr std::size_t kImageBytes = 9;    // An image descriptor without its first byte.
  static constexpr std::uint32_t kMostCodes = 4096;

  enum class Stage : std::uint8_t {
    kScreen,       // The signature and the logical screen descriptor come next.
    kGlobalTable,  // The global color table comes next.
    kBlock,        // A block begins next.
    kExtension,    // A sub-block of an extension, or the extension's end, comes next.
    kLocalTable,   // The image's color table comes next.
    kCodeSize,     // The image's code size comes next.
    kAbove,        // Passing the rows above the image to the sink.
    kImage,        // Decoding the image's pixels.
    kBelow,        // Passing the rows below the image to the sink.
    kDone,         // Finished or failed, or Begin() has not been called.
  };

  // The result of NextCode(). kPause means that this step may use no more data.
  enum class Code : std::uint8_t { kGot, kPause, kFailed };

  bool ReadScreen() noexcept;
  bool ReadTable(bool global) noexcept;
  bool StartBlock() noexcept;
  bool StartImage() noexcept;
  bool ReadExtension() noexcept;
  bool ReadCodeSize() noexcept;
  bool ReadImage() noexcept;
  // Reads the next code of the data into `code`. `taken` counts the bytes of
  // data that this step has used.
  Code NextCode(std::uint32_t& code, std::size_t& taken) noexcept;
  // Decodes one code: pushes its pixels onto the stack, last pixel first, and
  // adds an entry to the table. Returns false, and sets the status, if the code
  // is not valid here or ends the data.
  bool TakeCode(std::uint32_t code) noexcept;
  // Empties the table, as a clear code requires.
  void StartCodes() noexcept;
  // Moves `count` pixels from the stack into the row, and drops those that are
  // past the screen's right edge.
  void PlacePixels(std::size_t count) noexcept;
  // Passes the complete row to the sink, and then fills row_ with white.
  bool GiveRow() noexcept;
  // Fills `dst` from the source. Returns false, and sets the status, if the
  // source fails or ends first.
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
  // The gray of each entry of the image's color table. The entries past the end
  // of the table are black, and the transparent color is white.
  std::array<std::uint8_t, 256> gray_{};
  bool transparent_ = false;
  std::uint8_t transparentIndex_ = 0;
  std::uint16_t localColours_ = 0;  // Entries of the image's local table.

  // The current extension: whether it is a Graphic Control Extension, whether
  // its first sub-block comes next, and whether the reader has used it.
  bool control_ = false;
  bool firstBlock_ = false;
  bool taken_ = false;
  std::uint32_t passedOver_ = 0;

  // The image's position on the screen and its size, from its descriptor.
  bool imageKnown_ = false;
  std::uint32_t left_ = 0;
  std::uint32_t top_ = 0;
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  std::uint32_t x_ = 0;  // The next pixel to decode, in the image.
  std::uint32_t y_ = 0;

  // The current sub-block of an extension or of the data, and how many of its
  // bytes of data the reader has used.
  std::array<std::uint8_t, kBlockBytes> block_{};
  std::size_t blockLength_ = 0;
  std::size_t blockAt_ = 0;
  std::uint32_t bits_ = 0;  // The bits that no code has used yet, with the next bit lowest.
  unsigned bitCount_ = 0;

  // The state of the LZW decoder.
  unsigned minimumSize_ = 0;  // The code size at the start of the data, minus one.
  unsigned codeSize_ = 0;
  std::uint32_t clear_ = 0;
  std::uint32_t next_ = 0;      // The code of the next string that the reader adds to the table.
  std::uint32_t previous_ = 0;  // The previous code, or kMostCodes after a clear code.
  std::uint8_t previousFirst_ = 0;
  std::size_t stacked_ = 0;  // Pixels on the stack.

  std::span<std::uint8_t> row_;
  std::uint32_t rowsGiven_ = 0;
};

}  // namespace bn::draw
