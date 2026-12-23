#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "draw/fill.h"
#include "draw/fixed.h"

namespace bn::draw {

// Where the writer stores a recording: it appends bytes at the end, and reads
// them back from anywhere. The caller supplies it: a file on a card, or memory.
// Each method returns whether it did everything that the call requested.
class SpoolStore {
 public:
  [[nodiscard]] virtual bool Append(std::span<const std::uint8_t> bytes) noexcept = 0;
  [[nodiscard]] virtual bool ReadAt(std::uint32_t offset, std::span<std::uint8_t> bytes) noexcept = 0;

 protected:
  ~SpoolStore() = default;  // Never destroyed through the interface.
};

// The result of recording, or of replaying a recording.
enum class SpoolStatus : std::uint8_t {
  kOk,
  kNoRoom,       // More chunks than `chunkBands` has bytes for: the writer recorded nothing after that.
  kStoreFailed,  // The store failed to append a chunk, or to read one back.
  kBadRecord,    // What the writer read back is not what it wrote.
};

// The name of a status, for diagnostics: "ok", "no room", "store failed",
// "bad record".
const char* SpoolStatusName(SpoolStatus status) noexcept;

// Records a drawing, so that the caller can draw it into one strip of the
// picture after another without rendering the drawing again for each strip.
//
// It is a Canvas, so a renderer can draw a whole picture into it once. The
// writer places each line as a Filler would place it, closes open outlines as a
// Filler would close them, and records each line for every band of the picture,
// `bandRows` rows high, whose rows the line crosses: a Filler set to a band
// ignores a line that lies wholly above or below it. The writer records each
// filling for every band that holds lines that the filling consumes. So
// BeginBand() and ReplayStep() replay a band's lines and fillings, in the order
// they arrived, and a Filler set to that band comes out the same, byte for
// byte, as if the renderer had drawn the drawing into it.
//
// The writer puts what it records for a band into the band's chunk of
// kChunkBytes in `buffers`. When a chunk is full, the writer appends it to the
// store and writes the chunk's band in `chunkBands`, one byte for each chunk
// the store may hold: a band's chunks are those with its number, in the order
// the writer appended them, which is the order in which it replays them. A line
// that continues from where the band's previous line ended occupies 2 bytes if
// it goes less than a quarter of a pixel across and half a pixel down, 3 if
// less than four pixels each way, and 5 or 9 beyond that. The writer precedes a
// line that does not continue with a move to its start, of 4 bytes if the start
// is within eight pixels of where the previous line ended and 7 or 9 if not. A
// filling occupies 4 to 94 bytes.
//
// Used by one task. The object is about a kilobyte; the caller provides the
// memory for chunks and for their bands. ReplayStep() reads at most one chunk,
// searches the chunks' band bytes for the band's next chunk, examining each
// byte once while it replays a band, and fills at most once.
class SpoolWriter final : public Canvas {
 public:
  static constexpr std::size_t kChunkBytes = 512;
  // The writer stores a band's number in a byte.
  static constexpr std::size_t kMostBands = 64;
  // Chunk numbers occupy two bytes, and one value means no chunk.
  static constexpr std::size_t kMostChunks = 65535;

  // How many bands a picture `height` rows high has, divided every `bandRows`
  // rows, and the bytes of `buffers` that they need.
  static constexpr std::size_t BandsFor(std::int32_t height, std::int32_t bandRows) noexcept {
    return height <= 0 || bandRows <= 0 ? 0 : static_cast<std::size_t>((height + bandRows - 1) / bandRows);
  }
  static constexpr std::size_t BufferBytesFor(std::size_t bands) noexcept { return bands * kChunkBytes; }

  // Begins a recording of a picture `width` by `height` pixels, in bands of
  // `bandRows` rows. False, and nothing is recorded, if there are no bands or
  // more than kMostBands, or `buffers` is too small, or `chunkBands` is empty.
  [[nodiscard]] bool Begin(std::int32_t width, std::int32_t height, std::int32_t bandRows,
                           std::span<std::uint8_t> buffers, std::span<std::uint8_t> chunkBands,
                           SpoolStore& store) noexcept;
  // Optional staging for a caller that can stop between small groups of
  // lines. A group holds up to kLines lines followed by at most one filling.
  // Drain it before passing the next group. A caller that does not stage
  // writes directly to the store as before.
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

  void StageIn(Batch& batch) noexcept;
  // Append up to the given number of chunks. True if more remain.
  [[nodiscard]] bool DrainStep(std::uint32_t chunks) noexcept;
  [[nodiscard]] bool FinishStep(std::uint32_t chunks) noexcept;

  // Appends each band's chunk in progress to the store. The caller can then
  // replay the recording.
  SpoolStatus Finish() noexcept;
  SpoolStatus Status() const noexcept { return status_; }

  std::size_t Bands() const noexcept { return bands_; }
  // The chunks appended to the store, their total bytes, and the lines and
  // fillings recorded, each counted once for every band it is recorded for.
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
  // The writer needs the whole picture.
  std::int32_t Width() const noexcept override { return width_; }
  std::int32_t Top() const noexcept override { return 0; }
  std::int32_t Rows() const noexcept override { return height_; }

  // Begins replaying a band, reading its chunks into `chunk`, which must be
  // kChunkBytes or more. False if the recording is not finished, or failed, or
  // there is no such band.
  [[nodiscard]] bool BeginBand(std::size_t band, std::span<std::uint8_t> chunk) noexcept;
  // Replays part of the band into `filler`, which is set to that band: the rest
  // of a chunk, or everything up to and including the next filling. True while
  // there is more; false when the whole band has been replayed, or when reading
  // it back failed, which Status() then reports.
  [[nodiscard]] bool ReplayStep(Filler& filler) noexcept;

 private:
  using Place = Filler::Place;
  static constexpr std::uint16_t kNone = 0xFFFF;

  // The state of each band while the writer records.
  struct Band {
    std::uint16_t head = kNone;  // Its first chunk in the store.
    std::uint16_t used = 0;      // Bytes used in its chunk in progress.
    bool pending = false;        // Lines recorded since its last filling.
    bool hasEnd = false;         // Where its last line ended:
    Place end;
  };

  void CloseOutline() noexcept;
  void Line(Place from, Place to) noexcept;
  bool WriteLine(Place from, Place to, std::size_t& nextBand, std::uint32_t limit) noexcept;
  bool WriteFilling(std::span<const std::uint8_t> record, std::uint32_t limit) noexcept;
  void Record(std::size_t band, std::span<const std::uint8_t> record) noexcept;
  void Flush(std::size_t band) noexcept;
  // Records a filling for each band with lines that the filling consumes.
  void Filling(std::span<const std::uint8_t> record) noexcept;
  void Fail(SpoolStatus status) noexcept;

  Batch* batch_ = nullptr;
  std::size_t finishing_ = 0;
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
  Place start_;
  Place current_;

  // Replaying a band: which band it is, its current chunk, the position in that
  // chunk, the next chunk, and where the last replayed line ended.
  std::span<std::uint8_t> chunk_;
  std::uint8_t replayBand_ = 0;
  std::uint16_t next_ = kNone;
  std::size_t at_ = 0;
  bool loaded_ = false;
  bool replayHasEnd_ = false;
  Place replayEnd_;
};

}  // namespace bn::draw
