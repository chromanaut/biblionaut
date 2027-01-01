#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/byte_source.h"
#include "draw/row_sink.h"
#include "draw/scale.h"

// The code that bn-png, bn-gif, and bn-jpeg share (docs/pictures.md): their
// commands (`read`, `header`, and `book`), their common options, and the line
// that they print for a picture.
//
// Each tool implements PictureFormat for its format, and its main() calls
// RunPictureTool(). To read a picture, a format also uses NewSize(),
// RowMemory(), and PictureOutput.

namespace bn::tools {

// The size to which a tool scales a picture, in pixels. A side is 0 if the
// command line does not give it. If both are 0, the tool does not scale.
struct PictureSize {
  std::uint32_t width = 0;
  std::uint32_t height = 0;

  bool Asked() const noexcept { return width > 0 || height > 0; }
};

// The options that all three tools have for reading a picture.
struct PictureOptions {
  std::size_t rowBytes = 0;  // The memory for rows, or 0 for as much as the picture needs.
  PictureSize size;
};

// The result of reading a picture. RunPictureTool() prints it as a line:
//
//   STATUS CRC WIDTH HEIGHT FIELDS ROWS ROOM COUNTS
//
// FIELDS and COUNTS are text that each format defines and writes. The line ends
// with `scaled WIDTH HEIGHT` if the tool scaled the picture.
struct PictureReport {
  bool ok = false;           // Whether the reader read the picture to its end.
  std::string status;        // The name of the status with which the read ended, as one word (OneWord()).
  bool headerKnown = false;  // Whether the reader read the header.
  std::uint32_t width = 0;   // The width in the header.
  std::uint32_t height = 0;
  std::string fields;          // Other values from the header, or a hyphen for each value that is not known.
  std::uint32_t rowWidth = 0;  // The width of the reader's rows, before any scaling.
  std::uint32_t rows = 0;      // How many rows went to the PictureRows, after any scaling.
  std::uint64_t room = 0;      // How many bytes the reader needs for the picture's rows.
  std::string counts;
  PictureSize scaled;  // The size after scaling, or no size if the tool did not scale the picture.
};

// A picture that a PictureFormat can read more than once.
class PictureSource {
 public:
  // Returns a source that starts at the picture's first byte, or nullptr if the
  // picture cannot be opened. Each call invalidates the source that the
  // previous call returned.
  virtual core::ByteSource* Open() noexcept = 0;

 protected:
  ~PictureSource() = default;  // Never destroyed through the interface.
};

// Receives the final rows of a picture from its reader or from the scaler,
// either whole or in parts. Computes the CRC-32 of their pixels, and stores the
// pixels if `keep` is true.
class PictureRows final : public draw::RowSink, public draw::RowPieceSink {
 public:
  explicit PictureRows(bool keep) : keep_(keep) {}

  void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override { RowPiece(y, 0, gray); }
  void RowPiece(std::uint32_t y, std::uint32_t x, std::span<const std::uint8_t> gray) noexcept override;

  std::uint32_t Crc() const noexcept { return crc_; }
  const std::vector<std::uint8_t>& Pixels() const noexcept { return pixels_; }

 private:
  bool keep_;
  std::uint32_t crc_ = 0;
  std::vector<std::uint8_t> pixels_;
};

// Runs a reader to its end and passes its rows to a PictureRows. If the tool
// scales the picture, the rows go through the firmware's scaler first.
class PictureOutput {
 public:
  // `size` is the result of NewSize(). `rows` must outlast this object.
  PictureOutput(PictureSize size, PictureRows& rows);

  // Prepares for the rows of a picture of `width` by `height` pixels. If the
  // scaler cannot scale the picture, prints the reason to standard error and
  // returns false.
  [[nodiscard]] bool Begin(std::uint32_t width, std::uint32_t height);

  // The sink to pass to the reader: Whole() if the reader produces whole rows,
  // and Parts() if it produces parts of rows.
  draw::RowSink* Whole() noexcept;
  draw::RowPieceSink* Parts() noexcept;

  // Runs `reader` to its end. The caller must first call Begin() on this object
  // and on the reader. After each step of the reader, runs the scaler until it
  // has no more rows ready. Returns how many rows went to the PictureRows.
  template <typename Reader>
  std::uint32_t ReadToEnd(Reader& reader) {
    bool more = true;
    while (more) {
      more = reader.Step();
      while (scaler_.Step()) {
      }
    }
    return size_.Asked() ? scaler_.RowsGiven() : reader.RowsGiven();
  }

 private:
  PictureSize size_;
  PictureRows& rows_;
  std::vector<std::uint32_t> sums_;
  std::vector<std::uint8_t> row_;
  draw::Scaler scaler_;
};

// The part of a tool that depends on the picture format.
class PictureFormat {
 public:
  PictureFormat(const PictureFormat&) = delete;
  PictureFormat& operator=(const PictureFormat&) = delete;

  virtual void PrintUsage(const char* program) const = 0;
  // The format's name in the line of totals, such as "png".
  virtual const char* Name() const = 0;
  // Returns whether a file with this name in a book is a picture of this
  // format.
  virtual bool Has(std::string_view fileName) const = 0;
  // Sets an option that only this tool has. Returns false if the tool has no
  // such option for `command`, or if the value is invalid.
  virtual bool TakeOption(std::string_view /*command*/, std::string_view /*option*/, const char* /*value*/) {
    return false;
  }
  // Reads the picture to its end and passes its rows to `rows`. An
  // implementation opens the picture twice: first to read its header, which
  // determines how much memory the rows need, and then to read the rows.
  virtual PictureReport Read(PictureSource& picture, const PictureOptions& options, PictureRows& rows) = 0;
  // Reads only the header, without memory for rows. The `header` command prints
  // the status, the size, and the fields of the report.
  virtual PictureReport ReadHeader(core::ByteSource& source) = 0;

 protected:
  PictureFormat() = default;
  ~PictureFormat() = default;  // Never destroyed through the interface.
};

// Runs the command in the arguments, and returns the exit code: 0 if the reader
// read every picture to its end (for `header`, only the picture's header), 1 if
// it did not or if a file could not be read or written, and 2 if the command
// line is invalid.
int RunPictureTool(int argc, char** argv, PictureFormat& format);

// Returns `name` with a hyphen in place of each space.
std::string OneWord(std::string_view name);

// Returns whether `name` ends in `ending`, ignoring case, and has at least one
// character before the ending.
bool HasEnding(std::string_view name, std::string_view ending) noexcept;

// Parses a whole decimal number. Returns false if `text` does not begin with a
// number or has anything after the number.
bool ParseNumber(const char* text, std::size_t& value) noexcept;

// Returns the size to which to scale the picture of `report`. If `asked` gives
// only the width or only the height, NewSize() computes the other from the
// picture's aspect ratio: rounded to the nearest pixel, and at least one pixel.
// Returns {} if `asked` is {} or the header is not known.
PictureSize NewSize(const PictureReport& report, PictureSize asked) noexcept;

// Allocates a reader's memory for rows: as much as the options request, or else
// `room`, the amount that the picture needs. If the amount is above kMostRoom,
// returns an empty vector, and the reader then reports that it has no room.
std::vector<std::uint8_t> RowMemory(const PictureOptions& options, std::uint64_t room);

}  // namespace bn::tools
