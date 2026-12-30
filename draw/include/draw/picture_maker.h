#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_source.h"
#include "core/byte_store.h"
#include "core/clock.h"
#include "core/picture_size.h"
#include "draw/dither.h"
#ifdef BN_PICTURE_JOBS
#include "draw/dither_jobs.h"
#endif
#include "draw/gif.h"
#include "draw/jpeg.h"
#include "draw/png.h"
#include "draw/row_sink.h"
#include "draw/scale.h"

namespace bn::draw {

// The status of making a picture.
enum class PictureMakeStatus : std::uint8_t {
  kOk = 0,      // No error so far, or the picture is finished.
  kNotBegun,    // Nothing has been begun, or the caller called Make() before the header was known.
  kNotMade,     // A kind of file that the maker does not read: not a PNG, a JPEG or a GIF.
  kUnreadable,  // The PNG, JPEG or GIF reader stopped: ReaderStatusName() reports why.
  kInterlaced,  // A PNG or a GIF whose rows are interlaced, which the maker does not read.
  kNoRoom,      // The picture's rows, as decoded, need more than the room supplied for them: a JPEG's at an eighth.
  kBadSize,     // The requested size is zero, wider than the memory supplied, or one that the scaler rejects;
                // or the ditherer rejects the request, as it does one for a single level.
  kTooLarge,    // More pixels than kMostPixels, according to the header or to a GIF's image descriptor, or more
                // rows than kMostRows.
};

// The name of a status, for diagnostics: "ok", "not begun", "not made",
// "unreadable", "interlaced", "no room", "bad size", "too large".
const char* PictureMakeStatusName(PictureMakeStatus status) noexcept;

// Makes a picture file at a size and in a panel's levels: reads it
// (draw/png.h, draw/jpeg.h, draw/gif.h), scales it to the requested size
// (draw/scale.h) and dithers it (draw/dither.h), and outputs its rows from
// the top, each as soon as it is made.
//
//   BeginHeader(source, kind); while (Step()) {}  // its header: how large it is
//   Make(source, width, height, levels, sink); while (Step()) {}
//
// The maker reads the source from its start each time. It reads the header
// alone, so that the size at which it makes the picture can depend on the
// header, and then reads the file again from its start (the caller reopens a
// source that cannot go back). It decodes a JPEG as small as it can while
// the result is still at least as large as the size it makes, or smaller
// where the JPEG's rows do not fit in the memory otherwise, and then
// enlarges it (JpegReader::ReductionThatFits()). It decodes a GIF as its
// first image. Unlike a PNG's header, a GIF's header does not record whether
// its rows are interlaced: Make() accepts an interlaced GIF, and Step() ends
// with kInterlaced as soon as the image's own descriptor states that the
// image is interlaced, before any row.
//
// A progressive JPEG has every block of the picture in each of its scans.
// From a source, which yields its bytes once, the maker makes one from its
// first scan, an eighth of its size enlarged. From a file that it can read at
// any place (a core::ByteStore), it makes one from every scan that holds Y,
// as sharp as any other JPEG (draw/jpeg.h). WantsFile() reports a picture
// for which the file makes that difference.
//
// An output row has one byte per pixel, each the gray of its level as the
// ditherer defines it: 0 for black, 255 for white, and the levels evenly
// spaced between them. The sink may change the row; the sink owns it until
// the next Step().
//
// The caller supplies the memory (Memory below), and the maker allocates
// nothing else. The object is about 13 KB, with its readers inside it, so
// keep it off the stack.
//
// Work per call. Each call of Step() does one of the following things and
// returns. It does one step of the picture's reader (PNG, JPEG or GIF), which
// outputs at most one row and consumes at most MostInputPerStep() from its
// source. Or it makes one row of the picture at its new size, dithers it and
// outputs it, which is work in proportion to the row's width. The scaler
// accepts each row that the picture's reader outputs as it comes, with one pass
// over the row and one over the new width. The number of steps depends on the
// picture: about one for each of its rows and each new row, plus the steps that
// read what lies between.
//
// The total work grows with the picture's number of pixels, and a few bytes
// of a file can produce very many: a GIF's screen is white where its image
// is not, and a PNG's rows of one gray compress a thousand to one. So the
// maker rejects a picture of more than kMostPixels pixels, according to its
// header, as soon as it has read the header (kTooLarge). That includes a
// JPEG, whether or not the maker decodes it smaller, because the JPEG reader
// decodes every block of it. A GIF's image can be far wider than its screen,
// and the GIF reader decodes every pixel of the image's rows, so the maker
// also rejects a GIF once the GIF reader has read the image's descriptor,
// before any row, if the GIF reader would decode more than kMostPixels pixels
// for the image (GifReader::ImagePixels()).
//
// The work also grows with the picture's number of rows, each of which takes
// a step however narrow it is, and a PNG's header can specify 16,777,216 rows
// of one pixel. So the maker also rejects a picture of more than kMostRows
// rows, with the same status.
//
// With a clock, the maker adds up the time spent in each part (Times()), and
// counts none of the sink's own time in any of them.
//
// Used by one task.
class PictureMaker {
 public:
  // Memory that the caller supplies. `widest` is the width of the widest
  // picture that the maker will make.
  struct Memory {
    // PngReader::kWindowBytes: PNG's inflater, GIF's tables, or what the JPEG
    // reader records of a progressive JPEG's scans.
    std::span<std::uint8_t> window;
    std::span<std::uint8_t> rows;    // The picture reader's rows: the most room a picture's rows may need as decoded.
    std::span<std::uint32_t> sums;   // Scaler::SumsFor(widest).
    std::span<std::uint8_t> scaled;  // `widest` bytes: the scaler's row.
    std::span<std::uint8_t> row;     // `widest` bytes: a row being dithered.
    std::span<std::int16_t> errors;  // Ditherer::ErrorsFor(widest).
  };

  // The time spent on each part of making a picture, in microseconds.
  struct Times {
    std::uint64_t reading = 0;  // Reading the file and decoding it into rows of gray.
    std::uint64_t scaling = 0;
    std::uint64_t dithering = 0;
  };

  // The most pixels a picture may have, its width times its height.
  static constexpr std::uint64_t kMostPixels = 16777216;
  // The most rows a picture may have: as many as a JPEG or a GIF can specify.
  static constexpr std::uint32_t kMostRows = 65535;

  // The most bytes that one Step() consumes from its source, whatever the
  // file.
  static constexpr std::size_t MostInputPerStep() noexcept {
    return std::max({PngReader::MostInputPerStep(), JpegReader::MostInputPerStep(), GifReader::MostInputPerStep()});
  }
  // The most bytes that one Step() reads from a file, whatever the file.
  static constexpr std::size_t MostFilePerStep() noexcept {
    return std::max(MostInputPerStep(), JpegReader::MostFilePerStep());
  }

  // `clock` may be null, and then the maker times nothing.
  PictureMaker(const Memory& memory, core::Clock* clock) noexcept;

  PictureMaker(const PictureMaker&) = delete;
  PictureMaker& operator=(const PictureMaker&) = delete;
#ifdef BN_PICTURE_JOBS
  ~PictureMaker() { Stop(); }
  // After Make succeeds and before the first Step, lend the maker
  // exclusive scratch that outlives it. The worker only dithers. A Step
  // can now buffer a scaled row, check a batch or deliver one output row.
  void UseJobs(DitherJobs& jobs) noexcept;
#else
  ~PictureMaker() = default;
#endif

  // Stop processing and release any outstanding batch before reusing
  // the caller's scratch. This can wait for a row already being dithered.
  void Stop() noexcept;

  // Begins reading the header of a file of `kind` from the start of
  // `source`, which must last until Step() returns false. The maker at once
  // rejects a kind of file that it does not read (kNotMade).
  void BeginHeader(core::ByteSource& source, core::PictureKind kind) noexcept;
  // Whether the header is known, and the picture's size as the header
  // records it. The header is also known for a picture that the maker
  // rejected as too large or as interlaced.
  bool HeaderKnown() const noexcept { return headerKnown_; }
  std::uint32_t Width() const noexcept { return width_; }
  std::uint32_t Height() const noexcept { return height_; }
  // The file's kind, as its reader names it: "palette", "baseline 4:2:0",
  // and for a GIF its version, "89a" or "87a".
  const char* KindName() const noexcept;

  // Once the header is known: begins making the picture at `width` by
  // `height` in `levels` levels, reading `source` from its start again and
  // passing the rows to `sink`. Both must last until Step() returns false.
  // Returns false, with the status set to the reason, if the maker cannot
  // make the picture.
  [[nodiscard]] bool Make(core::ByteSource& source, std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                          RowSink& sink) noexcept;
  // The same, from a file that the maker reads at any place. It reads a
  // progressive JPEG by every scan that holds Y, and so makes it from its
  // real size, if the memory has room for what the JPEG reader records of
  // its scans; and every other file from its start to its end, as from a
  // source.
  [[nodiscard]] bool Make(core::ByteStore& file, std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                          RowSink& sink) noexcept;
  // Once the header is known: whether the maker makes the picture sharper
  // from a file than from a source. True for a progressive JPEG whose scans
  // the memory has room for.
  bool WantsFile() const noexcept;

  // Does one step. Returns true while there is more to do.
  [[nodiscard]] bool Step() noexcept;

  PictureMakeStatus Status() const noexcept { return status_; }
  // The status of the picture's reader (PNG, JPEG or GIF): "ok" while that
  // reader has no error.
  const char* ReaderStatusName() const noexcept;
  // Whether the maker has made and output every row, and the picture's reader
  // has stopped without an error: a PNG's after the rest of its data, which
  // the PNG reader reads to check the CRC of its last chunks.
  bool Finished() const noexcept;
  // The picture's size as decoded, before scaling, and for a JPEG the
  // reduction at which it is decoded (kNone for a PNG or a GIF).
  std::uint32_t ReadWidth() const noexcept { return readWidth_; }
  std::uint32_t ReadHeight() const noexcept { return readHeight_; }
  JpegReduction Reduction() const noexcept {
    return kind_ == core::PictureKind::kJpeg ? jpeg_.Reduction() : JpegReduction::kNone;
  }
  // Of a progressive JPEG that the maker is reading by every scan: how many
  // scans the JPEG reader decodes, and how many scans that hold Y it left
  // out for lack of room. 0 for any other picture.
  std::uint32_t ScansDecoded() const noexcept { return kind_ == core::PictureKind::kJpeg ? jpeg_.ScansRecorded() : 0; }
  std::uint32_t ScansLeftOut() const noexcept { return kind_ == core::PictureKind::kJpeg ? jpeg_.ScansLeftOut() : 0; }
  // The room that the picture's rows need as they are decoded, once the
  // caller has called Make(). If that is more than the memory holds, the
  // maker rejected the picture (kNoRoom): a JPEG only where its rows do not
  // fit even at an eighth of its size.
  std::uint64_t RowRoom() const noexcept { return rowRoom_; }
  // How many rows the maker has output.
  std::uint32_t RowsMade() const noexcept {
#ifdef BN_PICTURE_JOBS
    return delivered_;
#else
    return scaler_.RowsGiven();
#endif
  }
  const Times& Timing() const noexcept { return times_; }

 private:
  enum class Phase : std::uint8_t { kIdle, kHeader, kMaking, kFinished };

  // Between the picture's reader and the scaler: accepts each row that the
  // reader outputs, whole, or from the PNG reader a part at a time.
  class Taken final : public RowSink, public RowPieceSink {
   public:
    explicit Taken(PictureMaker& maker) noexcept : maker_(maker) {}
    void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override;
    void RowPiece(std::uint32_t y, std::uint32_t x, std::span<const std::uint8_t> gray) noexcept override;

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

  // Begins making the picture from `source`, or from `file` if `source` is
  // null.
  bool Make(core::ByteSource* source, core::ByteStore* file, std::uint32_t width, std::uint32_t height,
            std::uint32_t levels, RowSink& sink) noexcept;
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
#ifdef BN_PICTURE_JOBS
  DitherJobs* jobs_ = nullptr;
  std::uint32_t newHeight_ = 0;
  std::uint32_t delivered_ = 0;  // Scaled rows can still be in a batch on failure.
#endif
  Taken taken_;
  Dithered dithered_;
  RowSink* sink_ = nullptr;
  core::ByteStoreSource fileSource_;  // A file read from its start to its end.

  Phase phase_ = Phase::kIdle;
  core::PictureKind kind_ = core::PictureKind::kOther;  // A PNG, a JPEG or a GIF, once BeginHeader() accepts it.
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
  std::uint64_t sinkUs_ = 0;  // The sink's time within the current step.
};

}  // namespace bn::draw
