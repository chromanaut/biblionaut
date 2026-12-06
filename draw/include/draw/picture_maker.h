#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_source.h"
#include "core/clock.h"
#include "core/picture_size.h"
#include "draw/dither.h"
#include "draw/gif.h"
#include "draw/jpeg.h"
#include "draw/png.h"
#include "draw/row_sink.h"
#include "draw/scale.h"

namespace bn::draw {

// How making a picture has gone.
enum class PictureMakeStatus : std::uint8_t {
  kOk = 0,      // Well so far, or to the end.
  kNotBegun,    // Nothing has been begun, or Make() was asked for before the header was known.
  kNotMade,     // A kind of file that is not read here: not a PNG, a JPEG or a GIF.
  kUnreadable,  // The reader of its kind stopped: ReaderStatusName() says why.
  kInterlaced,  // A PNG or a GIF whose rows are interlaced, which are not read here.
  kNoRoom,      // Its rows, as they are read, need more than the room given for them.
  kBadSize,     // Asked for a size of nothing, wider than the memory given, or that the scaler will not make.
  kTooLarge,    // More pixels than kMostPixels, as its header says.
};

// The name of a status, for diagnostics: "ok", "not begun", "not made",
// "unreadable", "interlaced", "no room", "bad size", "too large".
const char* PictureMakeStatusName(PictureMakeStatus status) noexcept;

// A picture's file made a size and a panel's levels: read (draw/png.h,
// draw/jpeg.h, draw/gif.h), made the size asked (draw/scale.h) and dithered
// (draw/dither.h), its rows given out from the top, each as it is made.
//
//   BeginHeader(source, kind); while (Step()) {}  // its header: how large it is
//   Make(source, width, height, levels, sink); while (Step()) {}
//
// The source is read from its start each time: the header is read alone,
// so that the size it is made can depend on it, and then the file is read
// through again from its start (a source that cannot go back is opened
// again). A JPEG is read as small as it can be and still be as large as
// it is made (JpegReader::ReductionFor()). A GIF is read as its first
// image, and a GIF's header does not say whether its rows are interlaced,
// as a PNG's does: Make() takes an interlaced GIF, and Step() ends with
// kInterlaced once the image's own descriptor says so, before any row.
//
// A row given out is a byte a pixel, each the gray of its level as the
// ditherer has it: 0 for black and 255 for white, and between them the
// levels evenly spaced. The sink may change it; it stays the sink's until
// the next Step().
//
// Memory is the caller's (Memory below), and nothing is taken besides. The
// object is about 13 KB, its readers inside it: keep it off a stack.
//
// One call's work. Step() does one of these and returns: a step of the
// reader of the picture's kind, which gives at most one row and takes at
// most MostInputPerStep() from its source; or one row of the picture at
// its new size made, dithered and given out, which is as much work as the
// row is wide. A row the reader gives is taken by the scaler as it comes,
// which is a pass over it and over the new width. How many steps there are
// is the picture's to decide: about one for each of its rows and each of
// the new ones, and the steps of reading what lies between.
//
// All of it together grows with the picture's pixels, which a few bytes of
// a file can make many: a GIF's screen is white where its image is not, and
// a PNG's rows of one gray compress a thousand to a byte. So a picture of
// more pixels than kMostPixels, as its header says, is refused once the
// header is read (kTooLarge): a JPEG's too, read smaller or not, since every
// block of it is decoded.
//
// With a clock, the time spent in each part is added up (Times()): the
// sink's own time is not counted in any of them.
//
// Used by one task.
class PictureMaker {
 public:
  // The caller's memory. `widest` is the widest picture that will be made.
  struct Memory {
    std::span<std::uint8_t> window;  // PngReader::kWindowBytes: PNG's inflater, or GIF's tables.
    std::span<std::uint8_t> rows;    // The reader's rows: the most a picture's rows may need as they are read.
    std::span<std::uint32_t> sums;   // Scaler::SumsFor(widest).
    std::span<std::uint8_t> scaled;  // `widest` bytes: the scaler's row.
    std::span<std::uint8_t> row;     // `widest` bytes: a row being dithered.
    std::span<std::int16_t> errors;  // Ditherer::ErrorsFor(widest).
  };

  // Where the time of making a picture went, in microseconds.
  struct Times {
    std::uint64_t reading = 0;  // Reading the file, and turning it into rows of gray.
    std::uint64_t scaling = 0;
    std::uint64_t dithering = 0;
  };

  // The most pixels a picture may have, its width times its height.
  static constexpr std::uint64_t kMostPixels = 16777216;

  // The most bytes one Step() takes from its source, whatever the file.
  static constexpr std::size_t MostInputPerStep() noexcept {
    return std::max({PngReader::MostInputPerStep(), JpegReader::MostInputPerStep(), GifReader::MostInputPerStep()});
  }

  // `clock` may be null, and then nothing is timed.
  PictureMaker(const Memory& memory, core::Clock* clock) noexcept;

  PictureMaker(const PictureMaker&) = delete;
  PictureMaker& operator=(const PictureMaker&) = delete;
  ~PictureMaker() = default;

  // Begins reading the header of a file of `kind` from the start of
  // `source`, which has to last until Step() says there is no more. A kind
  // that is not read here is refused at once (kNotMade).
  void BeginHeader(core::ByteSource& source, core::PictureKind kind) noexcept;
  // Whether the header is known, and the picture's size as it says: known
  // for a picture refused as too large, or interlaced, as well.
  bool HeaderKnown() const noexcept { return headerKnown_; }
  std::uint32_t Width() const noexcept { return width_; }
  std::uint32_t Height() const noexcept { return height_; }
  // What the file is, as its reader names it: "palette", "baseline 4:2:0",
  // and for a GIF its version, "89a" or "87a".
  const char* KindName() const noexcept;

  // Once the header is known: begins making the picture `width` by
  // `height` in `levels` levels, reading `source` from its start again,
  // the rows going to `sink`. Both have to last until Step() says there is
  // no more. False, with the status saying why, if it cannot be made.
  [[nodiscard]] bool Make(core::ByteSource& source, std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                          RowSink& sink) noexcept;

  // One step. True while there is more to do.
  [[nodiscard]] bool Step() noexcept;

  PictureMakeStatus Status() const noexcept { return status_; }
  // The status of the reader of the picture's kind: "ok" while it is well.
  const char* ReaderStatusName() const noexcept;
  // Whether every row has been made and given out from a file read whole.
  bool Finished() const noexcept;
  // How large the picture is read, before it is scaled, and for a JPEG how
  // much smaller than it is that is (kNone for a PNG or a GIF).
  std::uint32_t ReadWidth() const noexcept { return readWidth_; }
  std::uint32_t ReadHeight() const noexcept { return readHeight_; }
  JpegReduction Reduction() const noexcept {
    return kind_ == core::PictureKind::kJpeg ? jpeg_.Reduction() : JpegReduction::kNone;
  }
  // The room its rows need as they are read, once Make() has been asked:
  // more than the memory's, and it was refused (kNoRoom).
  std::uint64_t RowRoom() const noexcept { return rowRoom_; }
  // How many rows have been given out.
  std::uint32_t RowsMade() const noexcept { return scaler_.RowsGiven(); }
  const Times& Timing() const noexcept { return times_; }

 private:
  enum class Phase : std::uint8_t { kIdle, kHeader, kMaking };

  // Between the reader and the scaler: takes each row the reader gives.
  class Taken final : public RowSink {
   public:
    explicit Taken(PictureMaker& maker) noexcept : maker_(maker) {}
    void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override;

   private:
    PictureMaker& maker_;
  };

  // Between the scaler and the sink: dithers each new row.
  class Dithered final : public RowSink {
   public:
    explicit Dithered(PictureMaker& maker) noexcept : maker_(maker) {}
    void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override;

   private:
    PictureMaker& maker_;
  };

  bool ReaderStep() noexcept;
  bool ReaderOk() const noexcept;
  bool ReaderHeaderKnown() const noexcept;
  std::uint64_t Now() const noexcept { return clock_ != nullptr ? clock_->NowUs() : 0; }

  Memory memory_;
  core::Clock* clock_;
  PngReader png_;
  JpegReader jpeg_;
  GifReader gif_;
  Scaler scaler_;
  Ditherer ditherer_;
  Taken taken_;
  Dithered dithered_;
  RowSink* sink_ = nullptr;

  Phase phase_ = Phase::kIdle;
  core::PictureKind kind_ = core::PictureKind::kOther;  // A PNG, a JPEG or a GIF, once BeginHeader() takes it.
  bool headerKnown_ = false;
  PictureMakeStatus status_ = PictureMakeStatus::kNotBegun;
  PngHeader pngHeader_;
  JpegHeader jpegHeader_;
  GifHeader gifHeader_;
  std::uint32_t width_ = 0;
  std::uint32_t height_ = 0;
  std::uint32_t readWidth_ = 0;
  std::uint32_t readHeight_ = 0;
  std::uint32_t newWidth_ = 0;
  std::uint64_t rowRoom_ = 0;
  Times times_;
  std::uint64_t sinkUs_ = 0;  // The sink's time, within the step under way.
};

}  // namespace bn::draw
