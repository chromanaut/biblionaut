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

// What bn-png, bn-gif and bn-jpeg share: their commands (`read`, `header` and
// `book`), the options that all three have, the line they print for a
// picture, and what a picture's reader needs around it: a source for the
// file, memory for its rows, the scaler, and a place for the rows it produces.
//
// Each tool describes its own format in a PictureFormat, and its main() calls
// RunPictureTool().

namespace bn::tools {

// A size in pixels to scale a picture to; 0 for a side that was not requested.
struct PictureSize {
  std::uint32_t width = 0;
  std::uint32_t height = 0;

  bool Asked() const noexcept { return width > 0 || height > 0; }
};

// How a command reads its pictures, as far as all three tools have the option.
struct PictureOptions {
  std::size_t rowBytes = 0;  // The memory for rows; 0 for as much as the picture needs.
  PictureSize size;
};

// What a reading found, from which RunPictureTool() prints the picture's line:
//
//   STATUS CRC WIDTH HEIGHT FIELDS ROWS ROOM COUNTS
//
// FIELDS and COUNTS are the format's own, already as text.
struct PictureReport {
  bool ok = false;     // Whether the reader read the picture to its end.
  std::string status;  // The name of the status that the reading ended with, as one word.
  bool headerKnown = false;
  std::uint32_t width = 0;  // As the header states it.
  std::uint32_t height = 0;
  std::string fields;          // What else the header states: a hyphen for each field if it was not read.
  std::uint32_t rowWidth = 0;  // The width of the rows that the reader produced, before any scaling.
  std::uint32_t rows = 0;      // How many rows it produced, or the scaler did.
  std::uint64_t room = 0;      // How much memory the picture's rows need.
  std::string counts;
  PictureSize scaled;  // The size that the picture was scaled to, if it was.
};

// A picture that a format's reader can read more than once.
class PictureSource {
 public:
  // Returns the picture's bytes from the first on, or nullptr if they cannot
  // be read. What an earlier call returned is no longer valid.
  virtual core::ByteSource* Open() noexcept = 0;

 protected:
  ~PictureSource() = default;  // Never destroyed through the interface.
};

// Receives the rows that a reader produces, whole or a part at a time, or
// that the scaler produces from them. Computes their checksum, and keeps
// their pixels if asked to.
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

// Runs a reader to its end and passes its rows to a PictureRows, through the
// firmware's scaler where the picture is scaled.
class PictureOutput {
 public:
  // `size` is what NewSize() returned.
  PictureOutput(PictureSize size, PictureRows& rows);

  // Prepares for rows of a picture of `width` by `height` pixels. If the
  // scaler cannot scale it, prints why and returns false.
  [[nodiscard]] bool Begin(std::uint32_t width, std::uint32_t height);

  // Where the reader puts its rows: whole ones, or parts of them.
  draw::RowSink* Whole() noexcept;
  draw::RowPieceSink* Parts() noexcept;

  // Runs `reader`, which has begun, to its end. After each of its steps, the
  // last one included, has the scaler output the rows that the step made
  // ready. Returns how many rows went to the PictureRows.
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

// What one picture format's tool adds to the commands.
class PictureFormat {
 public:
  PictureFormat(const PictureFormat&) = delete;
  PictureFormat& operator=(const PictureFormat&) = delete;

  virtual void PrintUsage(const char* program) const = 0;
  // The format's name as the line of totals has it: "png".
  virtual const char* Name() const = 0;
  // Whether a file of this name in a book is a picture of this format.
  virtual bool Has(std::string_view fileName) const = 0;
  // Accepts an option that only this tool has, with its value. Returns false
  // if the tool has no such option for `command`, or rejects the value.
  virtual bool TakeOption(std::string_view /*command*/, std::string_view /*option*/, const char* /*value*/) {
    return false;
  }
  // Reads the picture to its end: once for its header, to learn what its rows
  // need, and once more for its rows.
  virtual PictureReport Read(PictureSource& picture, const PictureOptions& options, PictureRows& rows) = 0;
  // Reads only the header, with no memory for rows. `header` uses the status,
  // the size and the fields of the report.
  virtual PictureReport ReadHeader(core::ByteSource& source) = 0;

 protected:
  PictureFormat() = default;
  ~PictureFormat() = default;  // Never destroyed through the interface.
};

// Runs the command that the arguments give, and returns what main() returns:
// 0 if the reader read every picture to its end; 1 if it did not, or if a file
// cannot be read or written; 2 if the command line is invalid.
int RunPictureTool(int argc, char** argv, PictureFormat& format);

// A name as one word: with a hyphen for each space.
std::string OneWord(std::string_view name);

// Whether `name` ends in `ending`, in any case, after at least one character.
bool HasEnding(std::string_view name, std::string_view ending) noexcept;

// Reads a whole number in decimal. Returns false if `text` is anything else.
bool ParseNumber(const char* text, std::size_t& value) noexcept;

// The size to scale the picture of `report` to: the requested size, where a
// side that was not requested keeps the picture's shape, rounded to the
// nearest pixel and at least one pixel. Returns no size if none was requested
// or the header was not read.
PictureSize NewSize(const PictureReport& report, PictureSize asked) noexcept;

// The memory to give a reader for its rows: as much as the options say, or
// `room`, what the picture needs. Empty if that is more than 256 MB; the
// reader then reports that it has no room.
std::vector<std::uint8_t> RowMemory(const PictureOptions& options, std::uint64_t room);

}  // namespace bn::tools
