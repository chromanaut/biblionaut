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

// The status of making a drawing.
enum class DrawingMakeStatus : std::uint8_t {
  kOk = 0,        // No error so far, or the drawing is finished.
  kNotBegun,      // Nothing has been begun.
  kNotSvg,        // The file is not an SVG.
  kSourceFailed,  // The source failed before its end.
  kBadSize,       // The requested size is zero, or the ditherer rejects its width or its levels.
  kNoRoom,        // The picture is too large for the memory supplied, or it needs a store and there is none.
  kTooLarge,      // The recording needs more than kMostRecorded bytes, or the drawing more than kMostLines lines.
  kStoreFailed,   // The store failed to keep the recording, or to return what it kept.
};

// The name of a status, for diagnostics: "ok", "not begun", "not svg",
// "source failed", "bad size", "no room", "too large", "store failed".
const char* DrawingMakeStatusName(DrawingMakeStatus status) noexcept;

// Makes an SVG file at a size and in a panel's levels, as PictureMaker
// (draw/picture_maker.h) makes a PNG, a JPEG or a GIF: renders it
// (draw/svg_render.h), dithers it (draw/dither.h), and outputs its rows from
// the top, on white.
//
//   Make(source, width, height, levels, sink, store); while (Step()) {}
//
// The maker reads the source once, from its start to its end, and outputs no
// row before the end. So a caller whose source checks its bytes, as an EPUB's
// entry does, learns of a wrong checksum before any row: the source then
// fails, and the maker stops with kSourceFailed.
//
// A picture of at most kMostWhole pixels, whose cells fit in `rows`, fits in
// the memory whole, and the maker renders it there. It renders a larger one into a recording in `store`
// (draw/spool.h), and then draws each band of the picture from the recording.
// NeedsStore() reports which pictures need the store.
//
// A file whose tags contain an error, or that ends early, comes out as far as
// the renderer drew it. Report() lists what the file contains that the
// renderer does not draw, such as text. The maker draws no stroke thinner than
// a pixel, since a thinner one would come out as a broken line in a panel's
// few levels.
//
// The caller supplies the memory (Memory below), and the maker allocates
// nothing else. The object is about 13 KB, with the renderer inside it, so
// keep it off the stack.
//
// Step() reads the source once, advances the renderer, draws part of a band
// from at most one recorded chunk, or dithers and outputs one row. Rendering
// can pause inside a curve, a dashed line or a line that crosses many bands.
// A step appends at most kChunksPerStep chunks, including when it finishes
// the last chunk of each band after the source ends.
//
// With a clock, the maker adds up the time spent in each part (Timing()), and
// counts none of the sink's own time in any of them.
//
// Used by one task.
class DrawingMaker {
 public:
  // The memory for what a drawing defines. The drawings in books define less.
  static constexpr std::size_t kDefinitionBytes = 24576;
  // The most chunks a recording may have, and its most bytes: 2 MB. An
  // engraving of 3.5 MB records 0.86 MB.
  static constexpr std::size_t kMostChunks = 4096;
  // One 4 KB write at most for a store that gathers chunks as PagePictures does.
  static constexpr std::uint32_t kChunksPerStep = 8;
  static constexpr std::size_t kMostRecorded = kMostChunks * SpoolWriter::kChunkBytes;
  // The most lines that the maker draws. A drawing's curves, and the edges of
  // its strokes, become short straight lines, and twenty bytes can become a
  // hundred thousand of them, which record nothing if they lie off the picture.
  // Without a limit, a file of a few kilobytes could take hours. An engraving of
  // 3.5 MB makes fewer than 600,000, even 1,600 pixels wide.
  static constexpr std::uint32_t kMostLines = 4'000'000;
  static constexpr std::size_t kWindowBytes = 32768;
  // The most pixels of a picture that the maker renders whole.
  static constexpr std::size_t kMostWhole = kWindowBytes - kDefinitionBytes;

  // Memory that the caller supplies. The maker uses each piece for different
  // things before and after the source's end.
  struct Memory {
    // kWindowBytes: what the drawing defines and which band each chunk belongs
    // to and a batch of lines, then a band of grays and a replay buffer.
    std::span<std::uint8_t> window;
    // RowBytesFor(): each band's chunk in progress, or the filler's cells for a
    // picture rendered whole.
    std::span<std::uint8_t> rows;
    // The part of the file that the maker reads at a time: at least a byte.
    std::span<std::uint8_t> input;
    // The filler's cells for a band, which the maker uses only after the
    // source's end. So it can be memory that the source itself works in, such
    // as an inflater's window. The larger it is, the higher the bands are.
    std::span<std::uint8_t> afterSource;
    std::span<std::int16_t> errors;  // Ditherer::ErrorsFor() the widest picture.
  };

  // The time spent on each part of making a drawing, in microseconds.
  struct Times {
    std::uint64_t reading = 0;  // Reading the file.
    std::uint64_t drawing = 0;  // Rendering it, with writing the recording and drawing the bands from it.
    std::uint64_t dithering = 0;
  };

  // The bytes that `rows` needs for a picture as wide as a page `width` pixels
  // wide and sixteen ninths of that high, the longest page of any device,
  // where `afterSource` has kWindowBytes.
  static constexpr std::size_t RowBytesFor(std::uint16_t width) noexcept {
    const std::size_t rows = CellRows(kWindowBytes, width);
    const std::size_t height = ((std::size_t{width} * 16) + 8) / 9;
    return rows == 0 ? 0 : SpoolWriter::BufferBytesFor((height + rows - 1) / rows);
  }

  // `clock` may be null, and then the maker times nothing.
  DrawingMaker(const Memory& memory, core::Clock* clock) noexcept;

  DrawingMaker(const DrawingMaker&) = delete;
  DrawingMaker& operator=(const DrawingMaker&) = delete;
  ~DrawingMaker() = default;

  // Whether the maker needs a store to make a picture `width` by `height`.
  bool NeedsStore(std::uint32_t width, std::uint32_t height) const noexcept;
  // Begins making the drawing at `width` by `height` in `levels` levels,
  // reading `source` from where it stands and passing the rows to `sink`. The
  // drawing's own `preserveAspectRatio` fits it to that size. `store` is empty,
  // and may be null for a picture that does not need it. All of them must last
  // until Step() returns false. Returns false, with the status set to the
  // reason, if the maker cannot make the picture.
  [[nodiscard]] bool Make(core::ByteSource& source, std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                          RowSink& sink, SpoolStore* store) noexcept;
  // Does one step. Returns true while there is more to do.
  [[nodiscard]] bool Step() noexcept;

  DrawingMakeStatus Status() const noexcept { return status_; }
  // Whether the maker has made and output every row.
  bool Finished() const noexcept { return phase_ == Phase::kFinished; }
  // How reading the file ended, and what the renderer did with it.
  SvgStatus FileStatus() const noexcept { return renderer_.Status(); }
  const SvgReport& Report() const noexcept { return renderer_.Report(); }
  std::uint32_t RowsMade() const noexcept { return row_; }
  const Times& Timing() const noexcept { return times_; }

 private:
  enum class Phase : std::uint8_t { kIdle, kReading, kOutline, kFinishing, kDrawing, kRows, kFinished };

  // The thinnest stroke that the renderer draws: a pixel.
  static constexpr Fixed kThinnestStroke = kFixedOne;

  // How many rows of cells fit in `bytes`, less a byte to align them.
  static constexpr std::size_t CellRows(std::size_t bytes, std::size_t width) noexcept {
    return bytes == 0 ? 0 : ((bytes - 1) / sizeof(std::int16_t)) / Filler::CellsFor(width, 1);
  }
  // Sets the filler to draw the band that begins at row `row_` in `gray`,
  // which it clears to white, with its cells in `cells`.
  bool BeginFiller(std::span<std::uint8_t> gray, std::span<std::uint8_t> cells) noexcept;
  bool BeginBand() noexcept;
  void ReadingStep() noexcept;
  void OutlineStep() noexcept;
  void SourceEnded() noexcept;
  void FinishStep() noexcept;
  // Stops for the reason that the recording did.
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
  bool whole_ = false;            // The picture is rendered whole, with no recording.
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
