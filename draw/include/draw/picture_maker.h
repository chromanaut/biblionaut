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
  kNotBegun,    // The caller has not begun a picture, or called Make() before the header was known.
  kNotMade,     // The kind of the file is not PNG, JPEG, or GIF.
  kUnreadable,  // The decoder failed. ReaderStatusName() returns the reason.
  kInterlaced,  // The PNG or GIF is interlaced.
  kNoRoom,      // The decoded rows do not fit in Memory::rows. For a JPEG, they do not fit even at an eighth.
  kBadSize,     // The scaler or the ditherer rejects the requested size or levels, or the width exceeds Memory::row.
  kTooLarge,    // The picture has more than kMostPixels pixels or kMostRows rows, or a GIF has more than
                // kMostPixels pixels to decode.
};

// Returns the name of a status, for diagnostics: "ok", "not begun", "not made",
// "unreadable", "interlaced", "no room", "bad size", "too large".
const char* PictureMakeStatusName(PictureMakeStatus status) noexcept;

// Makes a PNG, JPEG, or GIF at a given size and in a given number of gray
// levels. It decodes the file, scales the rows, and dithers them, and outputs
// the finished rows from the top. docs/pictures.md (Making a picture) explains
// how it works, and why it rejects very large pictures.
//
//   BeginHeader(source, kind); while (Step()) {}
//   Make(source, width, height, levels, sink); while (Step()) {}
//
// The first line reads the picture's size, and the second outputs the rows.
// Both lines read the source from its start, so the caller must reopen a source
// that it cannot rewind. From a ByteStore, PictureMaker can decode a
// progressive JPEG at full detail (WantsFile()).
//
// Each step outputs at most one row. A row has one byte per pixel: the gray of
// the pixel's level, from 0 (black) to 255 (white). The sink may change the
// row, and can use it until the next Step().
//
// Make() can accept a GIF that Step() then rejects before the first row, with
// kInterlaced or kTooLarge.
//
// The caller supplies the memory (Memory). The object itself is more than 13
// KB, so keep it off the stack.
//
// Used by one task.
class PictureMaker {
 public:
  // The memory that the caller supplies, which must outlast the PictureMaker.
  // `widest` is the largest width that the caller will pass to Make().
  struct Memory {
    // PngReader::kWindowBytes, for PNG's inflater, GIF's tables, or the scans
    // of a progressive JPEG.
    std::span<std::uint8_t> window;
    std::span<std::uint8_t> rows;    // The decoder's rows. The size limits which pictures fit (kNoRoom).
    std::span<std::uint32_t> sums;   // Scaler::SumsFor(widest).
    std::span<std::uint8_t> scaled;  // `widest` bytes, for a scaled row.
    std::span<std::uint8_t> row;     // `widest` bytes, for a dithered row.
    std::span<std::int16_t> errors;  // Ditherer::ErrorsFor(widest).
  };

  // The time spent on each part of the work, in microseconds, without the
  // sink's time.
  struct Times {
    std::uint64_t reading = 0;  // Reading and decoding the file.
    std::uint64_t scaling = 0;
    std::uint64_t dithering = 0;
  };

  // The most pixels in a picture, before scaling.
  static constexpr std::uint64_t kMostPixels = 16777216;
  // The most rows in a picture, which is the most that a JPEG or a GIF can
  // have.
  static constexpr std::uint32_t kMostRows = 65535;

  // Returns the most bytes that one Step() consumes from a ByteSource.
  static constexpr std::size_t MostInputPerStep() noexcept {
    return std::max({PngReader::MostInputPerStep(), JpegReader::MostInputPerStep(), GifReader::MostInputPerStep()});
  }
  // Returns the most bytes that one Step() reads from a ByteStore.
  static constexpr std::size_t MostFilePerStep() noexcept {
    return std::max(MostInputPerStep(), JpegReader::MostFilePerStep());
  }

  // If `clock` is null, Timing() stays 0.
  PictureMaker(const Memory& memory, core::Clock* clock) noexcept;

  PictureMaker(const PictureMaker&) = delete;
  PictureMaker& operator=(const PictureMaker&) = delete;
#ifdef BN_PICTURE_JOBS
  ~PictureMaker() { Stop(); }
  // Dithers the picture on a worker, if it is large enough and a row fits in
  // the buffers of `jobs`. Call this after Make() succeeds and before the first
  // Step(). Nothing else may use `jobs` until the picture ends or Stop()
  // returns, and `jobs` must outlast the PictureMaker.
  void UseJobs(DitherJobs& jobs) noexcept;
#else
  ~PictureMaker() = default;
#endif

  // Abandons the picture, and cancels the worker's job. Call this before you
  // reuse the memory. It can wait for the worker to finish a row.
  void Stop() noexcept;

  // Prepares to read the header of a file of `kind`. `source` must last until
  // Step() returns false.
  void BeginHeader(core::ByteSource& source, core::PictureKind kind) noexcept;
  // Returns whether PictureMaker has read the header. It returns true even if
  // PictureMaker rejected the picture as too large or interlaced.
  bool HeaderKnown() const noexcept { return headerKnown_; }
  // Return the picture's size from the header.
  std::uint32_t Width() const noexcept { return width_; }
  std::uint32_t Height() const noexcept { return height_; }
  // Returns the decoder's name for the kind of picture, such as "palette" for a
  // PNG, "progressive 4:2:0" for a JPEG, or "89a" for a GIF.
  const char* KindName() const noexcept;

  // Prepares to make the picture whose header is known, at `width` by `height`
  // in `levels` levels. `source` must be at its start again. `source` and
  // `sink` must last until Step() returns false. Returns false, with the status
  // set, if PictureMaker cannot make the picture.
  [[nodiscard]] bool Make(core::ByteSource& source, std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                          RowSink& sink) noexcept;
  // Does the same for a file that PictureMaker can read at any offset. If
  // WantsFile() is true, it decodes every scan of the JPEG that holds Y, except
  // the scans that ScansLeftOut() counts.
  [[nodiscard]] bool Make(core::ByteStore& file, std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                          RowSink& sink) noexcept;
  // Returns whether the picture is sharper from a ByteStore than from a
  // ByteSource, once the header is known. This is true for a progressive JPEG
  // if Memory::window has the minimum size for its scans
  // (JpegReader::ScanBytesFor()).
  bool WantsFile() const noexcept;

  // Does the next small part of the work: one step of the decoder, or one
  // output row. Returns true if there is more to do.
  [[nodiscard]] bool Step() noexcept;

  PictureMakeStatus Status() const noexcept { return status_; }
  // Returns the name of the decoder's status.
  const char* ReaderStatusName() const noexcept;
  // Returns whether PictureMaker has output every row and the decoder ended
  // without an error. A PNG can still fail after its last row.
  bool Finished() const noexcept;
  // Return the size of the decoded picture before scaling, and the reduction of
  // a JPEG (kNone for a PNG or a GIF).
  std::uint32_t ReadWidth() const noexcept { return readWidth_; }
  std::uint32_t ReadHeight() const noexcept { return readHeight_; }
  JpegReduction Reduction() const noexcept {
    return kind_ == core::PictureKind::kJpeg ? jpeg_.Reduction() : JpegReduction::kNone;
  }
  // For a progressive JPEG from a ByteStore, return how many scans JpegReader
  // decodes, and how many scans of Y it left out. Return 0 for other pictures.
  std::uint32_t ScansDecoded() const noexcept { return kind_ == core::PictureKind::kJpeg ? jpeg_.ScansRecorded() : 0; }
  std::uint32_t ScansLeftOut() const noexcept { return kind_ == core::PictureKind::kJpeg ? jpeg_.ScansLeftOut() : 0; }
  // Returns how many bytes the decoded rows need, after Make() has returned
  // true or has failed with kNoRoom.
  std::uint64_t RowRoom() const noexcept { return rowRoom_; }
  // Returns how many rows PictureMaker has output.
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

  // Passes the decoder's rows to the scaler, and measures the scaler's time.
  // The PNG reader outputs a row in parts.
  class Taken final : public RowSink, public RowPieceSink {
   public:
    explicit Taken(PictureMaker& maker) noexcept : maker_(maker) {}
    void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override;
    void RowPiece(std::uint32_t y, std::uint32_t x, std::span<const std::uint8_t> gray) noexcept override;

   private:
    PictureMaker& maker_;
  };

  // Dithers the scaler's rows, and passes them to the sink or to the worker.
  class Dithered final : public RowSink {
   public:
    explicit Dithered(PictureMaker& maker) noexcept : maker_(maker) {}
    void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override;

   private:
    PictureMaker& maker_;
  };

  // Reads from `source`, or from `file` if `source` is null.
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
  std::uint32_t delivered_ = 0;  // Less than the number of scaled rows while a batch is in progress.
#endif
  Taken taken_;
  Dithered dithered_;
  RowSink* sink_ = nullptr;
  core::ByteStoreSource fileSource_;  // Reads a ByteStore as a ByteSource.

  Phase phase_ = Phase::kIdle;
  core::PictureKind kind_ = core::PictureKind::kOther;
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
