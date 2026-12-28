#include "draw/spool.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>
#include <utility>

namespace bn::draw {

namespace {

// A record's type, in its first byte.
//
// Nearly all of what a drawing records is lines that continue from where the
// band's previous line ended, and in an engraving most of them are shorter than
// a pixel. So the most common records have no type byte: the top bits of a
// record's first byte mark it as such a line and select the size of its steps,
// and its other bits hold the start of the steps.
//
//   0xxxxxxx yyyyyyyy            a continuing line of (dx, dy): 7 bits and 8
//   10xxxxxx xxxxxyyy yyyyyyyy   a continuing line of (dx, dy): 11 bits each
//   11......                     one of the tags below, and its data
//
// A step is signed, in 256ths of a pixel: up to a quarter of a pixel across and
// half a pixel down in two bytes, and four pixels each way in three. The writer
// records a line that begins somewhere else as a move to its start, followed by
// a continuing line. A chunk ends at its last byte or at kEnd.
constexpr std::uint8_t kShortLine = 0x00;   // In the top bit.
constexpr std::uint8_t kMiddleLine = 0x80;  // In the top two.
enum Tag : std::uint8_t {
  kEnd = 0xC0,
  kMoveOn = 0xC1,      // To (dx, dy) from where the previous line ended: 12 bits each, in three bytes.
  kMove = 0xC2,        // To (x, y): two numbers of three bytes.
  kMoveFar = 0xC3,     // To (x, y): two of four bytes.
  kLineOn = 0xC4,      // A continuing line of (dx, dy), two numbers of two bytes.
  kLineOnFar = 0xC5,   // A continuing line to (x, y), two numbers of four bytes.
  kFill = 0xC6,        // The rule, the gray and the opacity.
  kFillBox = 0xC7,     // And the box, four numbers of four bytes.
  kFillRamp = 0xC8,    // The rule, the opacity, a zero byte and the ramp.
  kFillRampBox = 0xC9  // And the box.
};

// How far a step of each kind of line, and of each kind of move, can go.
constexpr std::int64_t kShortAcross = 64;  // -64 to 63,
constexpr std::int64_t kShortDown = 128;   // and -128 to 127.
constexpr std::int64_t kMiddleStep = 1024;
constexpr std::int64_t kMoveOnStep = 2048;
constexpr std::int64_t kMovePlace = 8388608;  // What three bytes hold.

constexpr bool Within(std::int64_t value, std::int64_t limit) noexcept { return value >= -limit && value < limit; }
// Whether a place is one that the writer can have recorded.
constexpr bool IsRecordable(Filler::Place place) noexcept {
  constexpr std::int32_t kMost = Filler::kFurthestPlace;
  return place.x >= -kMost && place.x <= kMost && place.y >= -kMost && place.y <= kMost;
}
// A number of `bits` bits, as the signed number that it represents.
constexpr std::int32_t Signed(std::uint32_t value, unsigned bits) noexcept {
  const std::uint32_t top = std::uint32_t{1} << (bits - 1);
  return static_cast<std::int32_t>(value ^ top) - static_cast<std::int32_t>(top);
}

// A ramp: three numbers of eight bytes, the number of stops, the spread, and
// for each stop its offset in four bytes, its gray and its alpha.
constexpr std::size_t kRampBytes = 24 + 2 + (GrayRamp::kMostStops * 6);
constexpr std::size_t kMostRecord = 4 + kRampBytes + 16;
static_assert(kMostRecord < SpoolWriter::kChunkBytes);

// A record, built a number at a time, the low byte first.
class Built {
 public:
  explicit Built(std::uint8_t first) noexcept { Byte(first); }
  void Byte(std::uint8_t value) noexcept { bytes_[size_++] = value; }
  void Number(std::uint64_t value, std::size_t width) noexcept {
    for (std::size_t i = 0; i < width; ++i) {
      Byte(static_cast<std::uint8_t>(value >> (8 * i)));
    }
  }
  void Four(std::int32_t value) noexcept { Number(static_cast<std::uint32_t>(value), 4); }
  void Box(Point from, Point to) noexcept {
    Four(from.x);
    Four(from.y);
    Four(to.x);
    Four(to.y);
  }
  void Ramp(const GrayRamp& ramp) noexcept {
    Number(static_cast<std::uint64_t>(ramp.at), 8);
    Number(static_cast<std::uint64_t>(ramp.across), 8);
    Number(static_cast<std::uint64_t>(ramp.down), 8);
    Byte(static_cast<std::uint8_t>(std::min(ramp.stops, GrayRamp::kMostStops)));
    Byte(std::to_underlying(ramp.spread));
    for (std::size_t i = 0; i < GrayRamp::kMostStops; ++i) {
      Four(ramp.offsets[i]);
      Byte(ramp.grays[i]);
      Byte(ramp.alphas[i]);
    }
  }
  std::span<const std::uint8_t> Bytes() const noexcept { return {bytes_.data(), size_}; }

 private:
  std::array<std::uint8_t, kMostRecord> bytes_{};
  std::size_t size_ = 0;
};

// A record being read back. Fits() reports whether a read would pass the
// chunk's end.
class Reading {
 public:
  Reading(std::span<const std::uint8_t> bytes, std::size_t at) noexcept : bytes_(bytes), at_(at) {}
  bool Fits(std::size_t count) const noexcept { return at_ + count <= bytes_.size(); }
  std::uint8_t Byte() noexcept { return bytes_[at_++]; }
  std::uint64_t Number(std::size_t width) noexcept {
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < width; ++i) {
      value |= std::uint64_t{Byte()} << (8 * i);
    }
    return value;
  }
  std::int32_t Four() noexcept { return static_cast<std::int32_t>(static_cast<std::uint32_t>(Number(4))); }
  std::int16_t Two() noexcept { return static_cast<std::int16_t>(static_cast<std::uint16_t>(Number(2))); }
  Point Place() noexcept {
    const std::int32_t x = Four();
    return {.x = x, .y = Four()};
  }
  bool Ramp(GrayRamp& ramp) noexcept {
    ramp.at = static_cast<std::int64_t>(Number(8));
    ramp.across = static_cast<std::int64_t>(Number(8));
    ramp.down = static_cast<std::int64_t>(Number(8));
    ramp.stops = Byte();
    const std::uint8_t spread = Byte();
    if (ramp.stops > GrayRamp::kMostStops || spread > std::to_underlying(GrayRamp::Spread::kRepeat)) {
      return false;
    }
    ramp.spread = static_cast<GrayRamp::Spread>(spread);
    for (std::size_t i = 0; i < GrayRamp::kMostStops; ++i) {
      ramp.offsets[i] = Four();
      ramp.grays[i] = Byte();
      ramp.alphas[i] = Byte();
    }
    ramp.Begin();
    return true;
  }

 private:
  std::span<const std::uint8_t> bytes_;
  std::size_t at_ = 0;
};

// The length of each record, by its first byte; 0 for a first byte that begins
// no record.
constexpr std::size_t RecordBytes(std::uint8_t first) noexcept {
  if ((first & 0x80U) == kShortLine) {
    return 2;
  }
  if ((first & 0xC0U) == kMiddleLine) {
    return 3;
  }
  switch (first) {
    case kMoveOn:
      return 4;
    case kMove:
      return 7;
    case kMoveFar:
      return 9;
    case kLineOn:
      return 5;
    case kLineOnFar:
      return 9;
    case kFill:
      return 4;
    case kFillBox:
      return 20;
    case kFillRamp:
      return 4 + kRampBytes;
    case kFillRampBox:
      return 4 + kRampBytes + 16;
    default:
      return 0;
  }
}

}  // namespace

const char* SpoolStatusName(SpoolStatus status) noexcept {
  switch (status) {
    case SpoolStatus::kOk:
      return "ok";
    case SpoolStatus::kNoRoom:
      return "no room";
    case SpoolStatus::kStoreFailed:
      return "store failed";
    case SpoolStatus::kBadRecord:
      return "bad record";
  }
  return "?";
}

bool SpoolWriter::Begin(std::int32_t width, std::int32_t height, std::int32_t bandRows, std::span<std::uint8_t> buffers,
                        std::span<std::uint8_t> chunkBands, SpoolStore& store) noexcept {
  const std::size_t bands = BandsFor(height, bandRows);
  recording_ = false;
  finished_ = false;
  if (width <= 0 || bands == 0 || bands > kMostBands || buffers.size() < BufferBytesFor(bands) || chunkBands.empty() ||
      static_cast<std::size_t>(bandRows) > Filler::kMostRows) {
    return false;
  }
  batch_ = nullptr;
  finishing_ = 0;
  store_ = &store;
  buffers_ = buffers.first(BufferBytesFor(bands));
  chunkBands_ = chunkBands.first(std::min(chunkBands.size(), kMostChunks));
  width_ = width;
  height_ = height;
  bandHeight_ = bandRows * 256;
  bands_ = bands;
  band_ = {};
  chunks_ = 0;
  lines_ = 0;
  fills_ = 0;
  status_ = SpoolStatus::kOk;
  start_ = {};
  current_ = {};
  recording_ = true;
  return true;
}

void SpoolWriter::StageIn(Batch& batch) noexcept {
  batch_ = &batch;
  batch.count_ = 0;
  batch.at_ = 0;
  batch.band_ = 0;
  batch.fillSize_ = 0;
}

bool SpoolWriter::DrainStep(std::uint32_t chunks) noexcept {
  if (!recording_ || batch_ == nullptr) {
    return false;
  }
  const auto limit = chunks_ + std::min<std::uint32_t>(chunks, kMostChunks);
  Batch& batch = *batch_;
  const auto before = lines_;
  while (batch.at_ < batch.count_ && recording_) {
    // A single line can cross all the bands. Limit how many band records
    // one call produces even when none of the chunks fills up.
    if (lines_ - before >= 128) {
      return true;
    }
    const auto& line = batch.lines_[batch.at_];
    if (WriteLine(line.from, line.to, batch.band_, limit)) {
      return true;
    }
    ++batch.at_;
    batch.band_ = 0;
  }
  if (batch.fillSize_ != 0 && WriteFilling(std::span(batch.fill_).first(batch.fillSize_), limit)) {
    return true;
  }
  batch.at_ = 0;
  batch.count_ = 0;
  batch.fillSize_ = 0;
  return false;
}

bool SpoolWriter::FinishStep(std::uint32_t chunks) noexcept {
  const auto limit = chunks_ + std::min<std::uint32_t>(chunks, kMostChunks);
  if (DrainStep(chunks)) {
    return true;
  }
  while (recording_ && finishing_ < bands_) {
    if (chunks_ >= limit) {
      return true;
    }
    Flush(finishing_++);
  }
  if (recording_) {
    recording_ = false;
    finished_ = true;
  }
  batch_ = nullptr;
  return false;
}

SpoolStatus SpoolWriter::Finish() noexcept {
  while (FinishStep(kMostChunks)) {
  }
  return status_;
}

void SpoolWriter::Fail(SpoolStatus status) noexcept {
  if (status_ == SpoolStatus::kOk) {
    status_ = status;
  }
  recording_ = false;
}

void SpoolWriter::MoveTo(Point to) noexcept {
  CloseOutline();
  start_ = Filler::PlaceOf(to);
  current_ = start_;
}

void SpoolWriter::LineTo(Point to) noexcept {
  const Place place = Filler::PlaceOf(to);
  Line(current_, place);
  current_ = place;
}

void SpoolWriter::Close() noexcept { CloseOutline(); }

void SpoolWriter::CloseOutline() noexcept {
  if (current_ != start_) {
    Line(current_, start_);
    current_ = start_;
  }
}

void SpoolWriter::Line(Place from, Place to) noexcept {
  // A Filler adds nothing for a line along a row, nor for one that lies
  // wholly above or below its strip.
  if (!recording_ || from.y == to.y) {
    return;
  }
  if (batch_ != nullptr) {
    if (batch_->count_ == Batch::kLines) {
      Fail(SpoolStatus::kNoRoom);
      return;
    }
    batch_->lines_[batch_->count_++] = {.from = from, .to = to};
    return;
  }
  std::size_t first = 0;
  WriteLine(from, to, first, UINT32_MAX);
}

bool SpoolWriter::WriteLine(Place from, Place to, std::size_t& nextBand, std::uint32_t limit) noexcept {
  // Which bands it crosses, computed in 32 bits, which hold a place and a
  // band's height: the device divides 32-bit numbers far more quickly than
  // 64-bit ones.
  const std::int32_t low = std::min(from.y, to.y);
  const std::int32_t high = std::max(from.y, to.y);
  if (high <= 0) {
    return false;
  }
  const std::size_t first = low <= 0 ? 0 : static_cast<std::size_t>(low / bandHeight_);
  const std::size_t last = std::min(static_cast<std::size_t>((high - 1) / bandHeight_), bands_ - 1);
  const std::int64_t dx = std::int64_t{to.x} - from.x;
  const std::int64_t dy = std::int64_t{to.y} - from.y;
  for (std::size_t band = std::max(first, nextBand); band <= last && recording_; ++band) {
    // A move and its line together fit in a fresh chunk, so this band can
    // flush at most once. Resume at the first band that has not seen it.
    if (chunks_ >= limit) {
      nextBand = band;
      return true;
    }
    Band& kept = band_[band];
    if (!kept.hasEnd || kept.end != from) {
      // It begins somewhere else: record a move to its start, in the shortest
      // form that holds it.
      const std::int64_t mx = std::int64_t{from.x} - kept.end.x;
      const std::int64_t my = std::int64_t{from.y} - kept.end.y;
      if (kept.hasEnd && Within(mx, kMoveOnStep) && Within(my, kMoveOnStep)) {
        Built record(kMoveOn);
        record.Number((static_cast<std::uint32_t>(mx) & 0xFFFU) | ((static_cast<std::uint32_t>(my) & 0xFFFU) << 12U),
                      3);
        Record(band, record.Bytes());
      } else if (Within(from.x, kMovePlace) && Within(from.y, kMovePlace)) {
        Built record(kMove);
        record.Number(static_cast<std::uint32_t>(from.x) & 0xFFFFFFU, 3);
        record.Number(static_cast<std::uint32_t>(from.y) & 0xFFFFFFU, 3);
        Record(band, record.Bytes());
      } else {
        Built record(kMoveFar);
        record.Four(from.x);
        record.Four(from.y);
        Record(band, record.Bytes());
      }
    }
    if (!recording_) {
      break;  // The move was not recorded.
    }
    // Then the continuing line, in the shortest form that holds it.
    if (Within(dx, kShortAcross) && Within(dy, kShortDown)) {
      Built record(static_cast<std::uint8_t>(kShortLine | (static_cast<std::uint32_t>(dx) & 0x7FU)));
      record.Byte(static_cast<std::uint8_t>(static_cast<std::uint32_t>(dy) & 0xFFU));
      Record(band, record.Bytes());
    } else if (Within(dx, kMiddleStep) && Within(dy, kMiddleStep)) {
      // Eleven bits each, with the top six bits of dx in the first byte.
      const std::uint32_t both =
          ((static_cast<std::uint32_t>(dx) & 0x7FFU) << 11U) | (static_cast<std::uint32_t>(dy) & 0x7FFU);
      Built record(static_cast<std::uint8_t>(kMiddleLine | (both >> 16U)));
      record.Byte(static_cast<std::uint8_t>((both >> 8U) & 0xFFU));
      record.Byte(static_cast<std::uint8_t>(both & 0xFFU));
      Record(band, record.Bytes());
    } else if (dx >= INT16_MIN && dx <= INT16_MAX && dy >= INT16_MIN && dy <= INT16_MAX) {
      Built record(kLineOn);
      record.Number(static_cast<std::uint16_t>(static_cast<std::int16_t>(dx)), 2);
      record.Number(static_cast<std::uint16_t>(static_cast<std::int16_t>(dy)), 2);
      Record(band, record.Bytes());
    } else {
      Built record(kLineOnFar);
      record.Four(to.x);
      record.Four(to.y);
      Record(band, record.Bytes());
    }
    kept.hasEnd = true;
    kept.end = to;
    kept.pending = true;
    ++lines_;
  }
  return false;
}

void SpoolWriter::Filling(std::span<const std::uint8_t> record) noexcept {
  CloseOutline();
  if (batch_ != nullptr) {
    static_assert(kMostRecord <= std::tuple_size_v<decltype(Batch::fill_)>);
    std::copy(record.begin(), record.end(), batch_->fill_.begin());
    batch_->fillSize_ = record.size();
    return;
  }
  WriteFilling(record, UINT32_MAX);
}

bool SpoolWriter::WriteFilling(std::span<const std::uint8_t> record, std::uint32_t limit) noexcept {
  for (std::size_t band = 0; band < bands_ && recording_; ++band) {
    if (band_[band].pending) {
      if (chunks_ >= limit) {
        return true;
      }
      Record(band, record);
      band_[band].pending = false;
      ++fills_;
    }
  }
  return false;
}

void SpoolWriter::Fill(FillRule rule, std::uint8_t gray, std::uint8_t opacity) noexcept {
  Built record(kFill);
  record.Byte(std::to_underlying(rule));
  record.Byte(gray);
  record.Byte(opacity);
  Filling(record.Bytes());
}

void SpoolWriter::Fill(FillRule rule, std::uint8_t gray, std::uint8_t opacity, Point from, Point to) noexcept {
  Built record(kFillBox);
  record.Byte(std::to_underlying(rule));
  record.Byte(gray);
  record.Byte(opacity);
  record.Box(from, to);
  Filling(record.Bytes());
}

void SpoolWriter::Fill(FillRule rule, const GrayRamp& ramp, std::uint8_t opacity) noexcept {
  Built record(kFillRamp);
  record.Byte(std::to_underlying(rule));
  record.Byte(opacity);
  record.Byte(0);
  record.Ramp(ramp);
  Filling(record.Bytes());
}

void SpoolWriter::Fill(FillRule rule, const GrayRamp& ramp, std::uint8_t opacity, Point from, Point to) noexcept {
  Built record(kFillRampBox);
  record.Byte(std::to_underlying(rule));
  record.Byte(opacity);
  record.Byte(0);
  record.Ramp(ramp);
  record.Box(from, to);
  Filling(record.Bytes());
}

void SpoolWriter::Record(std::size_t band, std::span<const std::uint8_t> record) noexcept {
  if (band_[band].used + record.size() > kChunkBytes) {
    Flush(band);
    if (!recording_) {
      return;
    }
  }
  Band& kept = band_[band];
  std::copy(record.begin(), record.end(), buffers_.subspan((band * kChunkBytes) + kept.used, record.size()).begin());
  kept.used = static_cast<std::uint16_t>(kept.used + record.size());
}

void SpoolWriter::Flush(std::size_t band) noexcept {
  Band& kept = band_[band];
  if (kept.used == 0 || status_ != SpoolStatus::kOk) {
    return;
  }
  if (chunks_ >= chunkBands_.size()) {
    Fail(SpoolStatus::kNoRoom);
    return;
  }
  const std::span<std::uint8_t> chunk = buffers_.subspan(band * kChunkBytes, kChunkBytes);
  std::fill(chunk.begin() + kept.used, chunk.end(), std::uint8_t{kEnd});
  if (!store_->Append(chunk)) {
    Fail(SpoolStatus::kStoreFailed);
    return;
  }
  const auto number = static_cast<std::uint16_t>(chunks_);
  chunkBands_[number] = static_cast<std::uint8_t>(band);
  if (kept.head == kNone) {
    kept.head = number;
  }
  kept.used = 0;
  ++chunks_;
}

bool SpoolWriter::BeginBand(std::size_t band, std::span<std::uint8_t> chunk) noexcept {
  if (!finished_ || status_ != SpoolStatus::kOk || band >= bands_ || chunk.size() < kChunkBytes) {
    return false;
  }
  chunk_ = chunk.first(kChunkBytes);
  replayBand_ = static_cast<std::uint8_t>(band);
  next_ = band_[band].head;
  at_ = 0;
  loaded_ = false;
  replayHasEnd_ = false;
  replayEnd_ = {};
  return true;
}

bool SpoolWriter::ReplayStep(Filler& filler) noexcept {
  if (status_ != SpoolStatus::kOk) {
    return false;
  }
  if (!loaded_) {
    if (next_ == kNone) {
      return false;
    }
    if (next_ >= chunks_ || !store_->ReadAt(std::uint32_t{next_} * kChunkBytes, chunk_)) {
      Fail(next_ >= chunks_ ? SpoolStatus::kBadRecord : SpoolStatus::kStoreFailed);
      return false;
    }
    // The band's next chunk is the first chunk after this one that belongs to
    // the band.
    const std::size_t from = std::size_t{next_} + 1;
    const std::span<const std::uint8_t> after = chunkBands_.first(chunks_).subspan(from);
    const auto found = std::find(after.begin(), after.end(), replayBand_);
    next_ = found == after.end() ? kNone
                                 : static_cast<std::uint16_t>(from + static_cast<std::size_t>(found - after.begin()));
    at_ = 0;
    loaded_ = true;
  }
  while (at_ < chunk_.size() && chunk_[at_] != kEnd) {
    const std::uint8_t tag = chunk_[at_];
    const std::size_t size = RecordBytes(tag);
    Reading reading(chunk_, at_ + 1);
    if (size == 0 || !reading.Fits(size - 1)) {
      Fail(SpoolStatus::kBadRecord);
      return false;
    }
    at_ += size;
    const bool shortLine = (tag & 0x80U) == kShortLine;
    const bool middleLine = (tag & 0xC0U) == kMiddleLine;
    if (tag == kMoveOn || tag == kMove || tag == kMoveFar) {
      if (tag == kMoveOn) {
        if (!replayHasEnd_) {
          Fail(SpoolStatus::kBadRecord);
          return false;
        }
        const auto both = static_cast<std::uint32_t>(reading.Number(3));
        replayEnd_ = {.x = static_cast<std::int32_t>(std::int64_t{replayEnd_.x} + Signed(both & 0xFFFU, 12)),
                      .y = static_cast<std::int32_t>(std::int64_t{replayEnd_.y} + Signed(both >> 12U, 12))};
      } else if (tag == kMove) {
        const std::int32_t x = Signed(static_cast<std::uint32_t>(reading.Number(3)), 24);
        replayEnd_ = {.x = x, .y = Signed(static_cast<std::uint32_t>(reading.Number(3)), 24)};
      } else {
        const Point there = reading.Place();
        replayEnd_ = {.x = there.x, .y = there.y};
      }
      if (!IsRecordable(replayEnd_)) {
        Fail(SpoolStatus::kBadRecord);
        return false;
      }
      replayHasEnd_ = true;
      continue;
    }
    if (shortLine || middleLine || tag == kLineOn || tag == kLineOnFar) {
      if (!replayHasEnd_) {
        Fail(SpoolStatus::kBadRecord);
        return false;
      }
      const Place from = replayEnd_;
      Place to;
      if (tag == kLineOnFar) {
        const Point there = reading.Place();
        to = {.x = there.x, .y = there.y};
      } else {
        std::int32_t dx = 0;
        std::int32_t dy = 0;
        if (shortLine) {
          dx = Signed(tag & 0x7FU, 7);
          dy = Signed(reading.Byte(), 8);
        } else if (middleLine) {
          const std::uint32_t second = reading.Byte();
          const std::uint32_t both = (std::uint32_t{tag & 0x3FU} << 16U) | (second << 8U) | reading.Byte();
          dx = Signed(both >> 11U, 11);
          dy = Signed(both & 0x7FFU, 11);
        } else {
          dx = reading.Two();
          dy = reading.Two();
        }
        to = {.x = static_cast<std::int32_t>(std::int64_t{from.x} + dx),
              .y = static_cast<std::int32_t>(std::int64_t{from.y} + dy)};
      }
      if (!IsRecordable(to)) {
        Fail(SpoolStatus::kBadRecord);
        return false;
      }
      filler.AddPlaced(from, to);
      replayEnd_ = to;
      continue;
    }
    // A filling: the last thing this call does.
    const auto rule = static_cast<FillRule>(reading.Byte());
    if (rule != FillRule::kNonZero && rule != FillRule::kEvenOdd) {
      Fail(SpoolStatus::kBadRecord);
      return false;
    }
    if (tag == kFill || tag == kFillBox) {
      const std::uint8_t gray = reading.Byte();
      const std::uint8_t opacity = reading.Byte();
      if (tag == kFill) {
        filler.Fill(rule, gray, opacity);
      } else {
        const Point from = reading.Place();
        filler.Fill(rule, gray, opacity, from, reading.Place());
      }
    } else {
      const std::uint8_t opacity = reading.Byte();
      static_cast<void>(reading.Byte());
      GrayRamp ramp;
      if (!reading.Ramp(ramp)) {
        Fail(SpoolStatus::kBadRecord);
        return false;
      }
      if (tag == kFillRamp) {
        filler.Fill(rule, ramp, opacity);
      } else {
        const Point from = reading.Place();
        filler.Fill(rule, ramp, opacity, from, reading.Place());
      }
    }
    return true;
  }
  // The whole chunk has been replayed.
  loaded_ = false;
  return next_ != kNone;
}

}  // namespace bn::draw
