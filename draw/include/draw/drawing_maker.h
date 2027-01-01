#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_source.h"
#include "core/clock.h"
#include "draw/dither.h"
#include "draw/fill.h"
#include "draw/fixed.h"
#include "draw/row_sink.h"
#include "draw/spool.h"
#include "draw/svg_render.h"

namespace bn::draw {

// The status of a drawing that DrawingMaker makes.
enum class DrawingMakeStatus : std::uint8_t {
  kOk = 0,        // The maker has found no error so far.
  kNotBegun,      // The caller has not called Make().
  kNotSvg,        // The file is not an SVG.
  kSourceFailed,  // The source failed before its end.
  kBadSize,       // The size is zero or too large for a Filler, or the ditherer rejects the levels or `errors`.
  kNoRoom,        // The picture needs more memory than the caller supplied, or needs a store and has none.
  kTooLarge,      // The recording would exceed kMostRecorded bytes, or the drawing has kMostLines lines or more.
  kStoreFailed,   // The store failed to write or read the recording.
};

// Returns the name of a status, for diagnostics: "ok", "not begun", "not svg",
// "source failed", "bad size", "no room", "too large", "store failed".
const char* DrawingMakeStatusName(DrawingMakeStatus status) noexcept;

// Makes the rows of a picture from an SVG file, at the size and in the gray
// levels that a page needs. It renders the file on white (draw/svg_render.h),
// dithers it, and outputs the rows from the top. docs/svg.md (Making a drawing)
// explains the design.
//
// Call Make(), and then Step() until it returns false. Finished() then returns
// whether the sink has received every row. If the file has an error or ends
// early, the picture shows what the renderer drew until then, and FileStatus()
// reports the error. Report() lists the features that the renderer does not
// draw, such as text.
//
// The maker outputs no row before it has read the whole source. So if the
// source checks its bytes, and fails at the end because of a wrong checksum,
// the sink receives nothing.
//
// The caller supplies the memory (Memory), and a store for the recording of a
// picture that is too large to render in one piece (NeedsStore()). The object
// is about 13 KB, so keep it off the stack.
//
// Used by one task.
class DrawingMaker {
 public:
  // The memory for the file's definitions (SvgRenderer::KeepDefinitionsIn()).
  static constexpr std::size_t kDefinitionBytes = 24576;
  // The most chunks in a recording. An engraving of 3.5 MB needs less than half
  // of this.
  static constexpr std::size_t kMostChunks = 4096;
  // The most chunks that a step appends to the store. They fill the 4 KB buffer
  // with which PagePictures writes to the card, so a step writes at most once.
  static constexpr std::uint32_t kChunksPerStep = 8;
  static constexpr std::size_t kMostRecorded = kMostChunks * SpoolWriter::kChunkBytes;
  // The maker stops at a drawing with this many lines. The renderer divides
  // curves and strokes into short lines, so a file of a few kilobytes could
  // otherwise take hours. The writer does not record lines above or below the
  // picture, so the limit on the recording does not stop every such file.
  static constexpr std::uint32_t kMostLines = 4'000'000;
  static constexpr std::size_t kWindowBytes = 32768;
  // The most pixels in a picture that the maker renders in one piece.
  static constexpr std::size_t kMostWhole = kWindowBytes - kDefinitionBytes;

  // The memory that the caller supplies. It must outlast the maker.
  struct Memory {
    // At least kWindowBytes. Until the end of the source, it holds the
    // definitions, and either the picture's grays or the numbers of the chunks'
    // bands and a batch of lines. For a recorded picture, a band's grays then
    // replace the definitions, and a chunk to replay replaces the batch.
    std::span<std::uint8_t> window;
    // RowBytesFor() bytes, for the chunk in progress of each band, or for the
    // filler's cells if the maker renders the picture in one piece.
    std::span<std::uint8_t> rows;
    // The buffer for reading the source. It may have any size above 0.
    std::span<std::uint8_t> input;
    // The filler's cells for a band. The maker uses this memory only after the
    // end of the source, so it may be memory that the source uses, such as an
    // inflater's window. More memory makes the bands higher.
    std::span<std::uint8_t> afterSource;
    // Ditherer::ErrorsFor() the widest picture.
    std::span<std::int16_t> errors;
  };

  // The time that each part of the work took, in microseconds. They exclude
  // the time that the sink takes.
  struct Times {
    std::uint64_t reading = 0;
    std::uint64_t drawing = 0;  // Rendering, and writing and replaying the recording.
    std::uint64_t dithering = 0;
  };

  // Returns how many bytes `rows` needs for a page `width` pixels wide, if
  // `afterSource` has kWindowBytes. Assumes a page height of 16/9 of the width,
  // the highest ratio of any device.
  static constexpr std::size_t RowBytesFor(std::uint16_t width) noexcept {
    const std::size_t rows = CellRows(kWindowBytes, width);
    const std::size_t height = ((std::size_t{width} * 16) + 8) / 9;
    return rows == 0 ? 0 : SpoolWriter::BufferBytesFor((height + rows - 1) / rows);
  }

  // `clock` may be null. Timing() then returns zeros.
  DrawingMaker(const Memory& memory, core::Clock* clock) noexcept;

  DrawingMaker(const DrawingMaker&) = delete;
  DrawingMaker& operator=(const DrawingMaker&) = delete;
  ~DrawingMaker() = default;

  // Returns whether the maker needs a store for a picture of this size.
  bool NeedsStore(std::uint32_t width, std::uint32_t height) const noexcept;
  // Begins to make a picture of `width` by `height` pixels in `levels` gray
  // levels. The file's `preserveAspectRatio` determines how the drawing fits
  // that size. Reads `source` from its current position. `store` must be empty,
  // and may be null if NeedsStore() returns false. `source`, `sink`, and
  // `store` must last until Step() returns false. Returns false if the maker
  // cannot make the picture, and Status() then returns the reason.
  [[nodiscard]] bool Make(core::ByteSource& source, std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                          RowSink& sink, SpoolStore* store) noexcept;
  // Does one step: reads the source once, advances the renderer, draws from one
  // chunk of the recording, or dithers and outputs one row. Appends at most
  // kChunksPerStep chunks. Returns true while there is more to do.
  [[nodiscard]] bool Step() noexcept;

  DrawingMakeStatus Status() const noexcept { return status_; }
  // Returns whether the maker has output every row.
  bool Finished() const noexcept { return phase_ == Phase::kFinished; }
  // The renderer's status and report for the file.
  SvgStatus FileStatus() const noexcept { return renderer_.Status(); }
  const SvgReport& Report() const noexcept { return renderer_.Report(); }
  std::uint32_t RowsMade() const noexcept { return row_; }
  const Times& Timing() const noexcept { return times_; }

 private:
  enum class Phase : std::uint8_t { kIdle, kReading, kOutline, kFinishing, kDrawing, kRows, kFinished };

  // A thinner stroke would look broken in a panel's few gray levels.
  static constexpr Fixed kThinnestStroke = kFixedOne;

  // Returns how many rows of cells fit in `bytes` bytes, even if aligning the
  // cells costs one byte.
  static constexpr std::size_t CellRows(std::size_t bytes, std::size_t width) noexcept {
    return bytes == 0 ? 0 : ((bytes - 1) / sizeof(std::int16_t)) / Filler::CellsFor(width, 1);
  }
  // Clears `gray` to white, and sets the filler to draw into it from row `row_`
  // on, with its cells in `cells`. Returns false if `cells` is too small.
  bool BeginFiller(std::span<std::uint8_t> gray, std::span<std::uint8_t> cells) noexcept;
  bool BeginBand() noexcept;
  void ReadingStep() noexcept;
  void OutlineStep() noexcept;
  void SourceEnded() noexcept;
  void FinishStep() noexcept;
  // Stops with the status that corresponds to the recording's.
  void RecordingFailed() noexcept;
  void DrawingStep() noexcept;
  void RowStep() noexcept;
  void Fail(DrawingMakeStatus status) noexcept;
  std::uint64_t Now() const noexcept { return clock_ != nullptr ? clock_->NowUs() : 0; }

  Memory memory_;
  core::Clock* clock_;
  SvgRenderer renderer_;
  SvgRenderer::Steps steps_;
  SpoolWriter::Batch* batch_ = nullptr;
  SpoolWriter spool_;
  Filler filler_;
  Ditherer ditherer_;
  core::ByteSource* source_ = nullptr;
  RowSink* sink_ = nullptr;

  Phase phase_ = Phase::kIdle;
  DrawingMakeStatus status_ = DrawingMakeStatus::kNotBegun;
  bool whole_ = false;            // Whether the maker renders the picture in one piece, without a recording.
  std::span<std::uint8_t> gray_;  // The band's grays, or the whole picture's.
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  std::uint32_t bandRows_ = 0;
  std::uint32_t row_ = 0;  // The next row to output.
  std::size_t inputAt_ = 0;
  std::size_t inputSize_ = 0;
  Times times_;
};

}  // namespace bn::draw
