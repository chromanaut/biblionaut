#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "draw/fill.h"
#include "draw/fixed.h"

namespace bn::draw {

// The store for a recording, such as a file on the card. The caller of
// SpoolWriter implements it. Each method returns false unless it appended or
// read all of `bytes`.
class SpoolStore {
 public:
  [[nodiscard]] virtual bool Append(std::span<const std::uint8_t> bytes) noexcept = 0;
  [[nodiscard]] virtual bool ReadAt(std::uint32_t offset, std::span<std::uint8_t> bytes) noexcept = 0;

 protected:
  ~SpoolStore() = default;  // Never destroyed through the interface.
};

// The status of a recording, or of its replay.
enum class SpoolStatus : std::uint8_t {
  kOk,
  kNoRoom,       // The recording needs more chunks than `chunkBands` has bytes, or a full Batch was not drained.
  kStoreFailed,  // The store failed to append or read a chunk.
  kBadRecord,    // A chunk from the store contains an invalid record.
};

// Returns the name of a status, for diagnostics: "ok", "no room", "store
// failed", "bad record".
const char* SpoolStatusName(SpoolStatus status) noexcept;

// Records a drawing, so that the caller can draw it into the picture one band
// at a time without rendering it again for each band. docs/drawing-spool.md
// explains the design.
//
// Call Begin(), let the renderer draw the whole picture into the writer, and
// call Finish(). Then, for each band, set a Filler to the band, call
// BeginBand(), and call ReplayStep() until it returns false. The Filler draws
// the same pixels as if the renderer had drawn into it directly. The bands may
// be replayed in any order, and more than once.
//
// The store and the memory passed to Begin() must last until the last replay.
// After a failure, the writer records and replays nothing more until the next
// Begin(). Check Status().
//
// The object is about a kilobyte. Used by one task.
class SpoolWriter final : public Canvas {
 public:
  static constexpr std::size_t kChunkBytes = 512;
  static constexpr std::size_t kMostBands = 64;
  // The highest count for which a chunk's number fits in two bytes, with one
  // value left for kNone.
  static constexpr std::size_t kMostChunks = 65535;

  // Returns the number of bands of `bandRows` rows in a picture `height` rows
  // high. The last band may have fewer rows.
  static constexpr std::size_t BandsFor(std::int32_t height, std::int32_t bandRows) noexcept {
    return height <= 0 || bandRows <= 0 ? 0 : static_cast<std::size_t>((height + bandRows - 1) / bandRows);
  }
  // Returns the size that `buffers` needs for this number of bands.
  static constexpr std::size_t BufferBytesFor(std::size_t bands) noexcept { return bands * kChunkBytes; }

  // Begins a recording of a picture `width` by `height` pixels, in bands of
  // `bandRows` rows. `buffers` holds the chunk in progress of each band, and
  // `chunkBands` has one byte for each chunk that the recording may have.
  // `store` must be empty. Returns false if the picture has no pixels or more
  // than kMostBands bands, if a band has more than Filler::kMostRows rows, or
  // if either piece of memory is too small.
  [[nodiscard]] bool Begin(std::int32_t width, std::int32_t height, std::int32_t bandRows,
                           std::span<std::uint8_t> buffers, std::span<std::uint8_t> chunkBands,
                           SpoolStore& store) noexcept;
  // Lines that the writer has received and not recorded yet: up to kLines
  // lines, and then at most one filling. With a batch, the caller can pause
  // between small groups of lines, even inside an outline. Without one, the
  // writer records each line and filling as it arrives.
  class Batch {
   public:
    static constexpr std::size_t kLines = 192;
    std::size_t Lines() const noexcept { return count_; }
    bool Empty() const noexcept { return count_ == 0 && fillSize_ == 0; }

   private:
    friend class SpoolWriter;
    struct Line {
      Filler::Place from;
      Filler::Place to;
    };
    std::array<Line, kLines> lines_{};
    std::size_t count_ = 0;
    std::size_t at_ = 0;
    std::size_t band_ = 0;
    std::array<std::uint8_t, 96> fill_{};
    std::size_t fillSize_ = 0;
  };

  // Collects the lines and fillings that follow in `batch`. Call this after
  // Begin(). `batch` must last until FinishStep() returns false. Before the
  // batch is full, and after each filling, call DrainStep() until it returns
  // false.
  void StageIn(Batch& batch) noexcept;
  // Records part of the batch, and appends at most `chunks` chunks. Returns
  // true while the batch holds more, and false after a failure.
  [[nodiscard]] bool DrainStep(std::uint32_t chunks) noexcept;
  // Does the same as DrainStep(), and then appends the last chunk of each band.
  // Returns true while there is more to do.
  [[nodiscard]] bool FinishStep(std::uint32_t chunks) noexcept;

  // Calls FinishStep() until the recording is complete or has failed.
  SpoolStatus Finish() noexcept;
  SpoolStatus Status() const noexcept { return status_; }

  std::size_t Bands() const noexcept { return bands_; }
  // These return how many chunks the writer has appended, their size in bytes,
  // and how many lines and fillings it has recorded. A line or filling counts
  // once for each band that it is recorded for.
  std::uint32_t Chunks() const noexcept { return chunks_; }
  std::uint64_t Bytes() const noexcept { return std::uint64_t{chunks_} * kChunkBytes; }
  std::uint64_t Lines() const noexcept { return lines_; }
  std::uint64_t Fills() const noexcept { return fills_; }

  void MoveTo(Point to) noexcept override;
  void LineTo(Point to) noexcept override;
  void Close() noexcept override;
  void Fill(FillRule rule, std::uint8_t gray, std::uint8_t opacity) noexcept override;
  void Fill(FillRule rule, std::uint8_t gray, std::uint8_t opacity, Point from, Point to) noexcept override;
  void Fill(FillRule rule, const GrayRamp& ramp, std::uint8_t opacity) noexcept override;
  void Fill(FillRule rule, const GrayRamp& ramp, std::uint8_t opacity, Point from, Point to) noexcept override;
  // The size of the whole picture, because the writer records all its bands.
  std::int32_t Width() const noexcept override { return width_; }
  std::int32_t Top() const noexcept override { return 0; }
  std::int32_t Rows() const noexcept override { return height_; }

  // Begins to replay a band. ReplayStep() reads the band's chunks into `chunk`,
  // which must be kChunkBytes or more. Returns false if the recording is not
  // finished or has failed, or if there is no such band.
  [[nodiscard]] bool BeginBand(std::size_t band, std::span<std::uint8_t> chunk) noexcept;
  // Replays part of the band into `filler`, which the caller has set to that
  // band: the rest of a chunk, or the records up to and including the next
  // filling. Reads at most one chunk. Returns false at the end of the band, or
  // after a failure, which Status() reports.
  [[nodiscard]] bool ReplayStep(Filler& filler) noexcept;

 private:
  using Place = Filler::Place;
  static constexpr std::uint16_t kNone = 0xFFFF;

  struct Band {
    std::uint16_t head = kNone;  // Its first chunk in the store.
    std::uint16_t used = 0;      // Bytes used in its chunk in progress.
    bool pending = false;        // Whether it has lines that no filling has consumed.
    bool hasEnd = false;         // Whether `end` is set.
    Place end;                   // The end of its last line.
  };

  void CloseOutline() noexcept;
  void Line(Place from, Place to) noexcept;
  // These two record a line or a filling for each of its bands. They return
  // true if they stopped early because the writer had appended `limit` chunks
  // in all. To continue a line, pass the same `nextBand` again.
  bool WriteLine(Place from, Place to, std::size_t& nextBand, std::uint32_t limit) noexcept;
  bool WriteFilling(std::span<const std::uint8_t> record, std::uint32_t limit) noexcept;
  // Adds a record to the band's chunk in progress, and first appends the chunk
  // to the store if the record does not fit.
  void Record(std::size_t band, std::span<const std::uint8_t> record) noexcept;
  void Flush(std::size_t band) noexcept;
  void Filling(std::span<const std::uint8_t> record) noexcept;
  void Fail(SpoolStatus status) noexcept;

  Batch* batch_ = nullptr;
  std::size_t finishing_ = 0;  // The next band whose last chunk FinishStep() appends.
  SpoolStore* store_ = nullptr;
  std::span<std::uint8_t> buffers_;
  std::span<std::uint8_t> chunkBands_;
  std::int32_t width_ = 0;
  std::int32_t height_ = 0;
  std::int32_t bandHeight_ = 0;  // In 256ths of a pixel.
  std::size_t bands_ = 0;
  std::array<Band, kMostBands> band_{};
  std::uint32_t chunks_ = 0;
  std::uint64_t lines_ = 0;
  std::uint64_t fills_ = 0;
  SpoolStatus status_ = SpoolStatus::kOk;
  bool recording_ = false;
  bool finished_ = false;
  Place start_;    // The start of the current outline.
  Place current_;  // The last point of the current outline.

  // The replay of a band:
  std::span<std::uint8_t> chunk_;
  std::uint8_t replayBand_ = 0;
  std::uint16_t next_ = kNone;  // The number of the band's next chunk.
  std::size_t at_ = 0;          // The next record in `chunk_`.
  bool loaded_ = false;         // Whether `chunk_` holds the chunk being replayed.
  bool replayHasEnd_ = false;   // Whether `replayEnd_` is set.
  Place replayEnd_;             // The end of the last line or move.
};

}  // namespace bn::draw
