#include "draw/drawing_maker.h"

#include <algorithm>
#include <memory>
#include <new>  // IWYU pragma: keep (placement new)
#include <type_traits>

#include "core/text.h"
#include "draw/stroke.h"

namespace bn::draw {

const char* DrawingMakeStatusName(DrawingMakeStatus status) noexcept {
  switch (status) {
    case DrawingMakeStatus::kOk:
      return "ok";
    case DrawingMakeStatus::kNotBegun:
      return "not begun";
    case DrawingMakeStatus::kNotSvg:
      return "not svg";
    case DrawingMakeStatus::kSourceFailed:
      return "source failed";
    case DrawingMakeStatus::kBadSize:
      return "bad size";
    case DrawingMakeStatus::kNoRoom:
      return "no room";
    case DrawingMakeStatus::kTooLarge:
      return "too large";
    case DrawingMakeStatus::kStoreFailed:
      return "store failed";
  }
  return "?";
}

DrawingMaker::DrawingMaker(const Memory& memory, core::Clock* clock) noexcept : memory_(memory), clock_(clock) {
  renderer_.SetThinnestStroke(kThinnestStroke);
}

bool DrawingMaker::NeedsStore(std::uint32_t width, std::uint32_t height) const noexcept {
  return std::uint64_t{width} * height > kMostWhole || CellRows(memory_.rows.size(), width) < height;
}

void DrawingMaker::Fail(DrawingMakeStatus status) noexcept {
  status_ = status;
  phase_ = Phase::kIdle;
}

bool DrawingMaker::BeginFiller(std::span<std::uint8_t> gray, std::span<std::uint8_t> cells) noexcept {
  gray_ = gray;
  constexpr std::uint8_t kWhite = 255;
  std::fill(gray_.begin(), gray_.end(), kWhite);
  const std::size_t count = Filler::CellsFor(width_, gray_.size() / width_);
  void* at = cells.data();
  std::size_t room = cells.size();
  if (std::align(alignof(std::int16_t), count * sizeof(std::int16_t), at, room) == nullptr) {
    return false;
  }
  return filler_.Begin(gray_, width_, static_cast<std::int32_t>(row_), {::new (at) std::int16_t[count], count});
}

bool DrawingMaker::Make(core::ByteSource& source, std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                        RowSink& sink, SpoolStore* store) noexcept {
  phase_ = Phase::kIdle;
  times_ = {};
  row_ = 0;
  if (width == 0 || height == 0 || width > Filler::kMostWidth || height > Filler::kMostRows ||
      !ditherer_.Begin(width, levels, memory_.errors)) {
    status_ = DrawingMakeStatus::kBadSize;
    return false;
  }
  status_ = DrawingMakeStatus::kNoRoom;
  whole_ = !NeedsStore(width, height);
  if (memory_.window.size() < kWindowBytes || memory_.input.empty() || (!whole_ && store == nullptr)) {
    return false;
  }
  width_ = width;
  height_ = height;
  Canvas* canvas = nullptr;
  batch_ = nullptr;
  const std::span<std::uint8_t> besideDefinitions = memory_.window.subspan(kDefinitionBytes);
  if (whole_) {
    bandRows_ = height;
    if (!BeginFiller(besideDefinitions.first(std::size_t{width} * height), memory_.rows)) {
      return false;
    }
    canvas = &filler_;
  } else {
    // As many rows as have their cells and their grays in the memory that is
    // free once the drawing has been read.
    bandRows_ = static_cast<std::uint32_t>(
        std::min<std::size_t>({CellRows(memory_.afterSource.size(), width), kDefinitionBytes / width, height}));
    if (!spool_.Begin(static_cast<std::int32_t>(width), static_cast<std::int32_t>(height),
                      static_cast<std::int32_t>(bandRows_), memory_.rows, besideDefinitions.first(kMostChunks),
                      *store)) {
      return false;
    }
    // The rest of the window, after the chunk index, is free until replay.
    using Batch = SpoolWriter::Batch;
    static_assert(sizeof(Batch) + alignof(Batch) - 1 <= kWindowBytes - kDefinitionBytes - kMostChunks);
    static_assert(std::is_trivially_destructible_v<Batch>);
    void* at = besideDefinitions.data() + kMostChunks;
    std::size_t room = besideDefinitions.size() - kMostChunks;
    batch_ = ::new (std::align(alignof(Batch), sizeof(Batch), at, room)) Batch();
    spool_.StageIn(*batch_);
    canvas = &spool_;
  }
  renderer_.KeepDefinitionsIn(memory_.window.first(kDefinitionBytes));
  renderer_.Begin(canvas, static_cast<Fixed>(width) * kFixedOne, static_cast<Fixed>(height) * kFixedOne,
                  SvgRenderer::kDefaultTolerance, &steps_);
  source_ = &source;
  sink_ = &sink;
  inputAt_ = 0;
  inputSize_ = 0;
  status_ = DrawingMakeStatus::kOk;
  phase_ = Phase::kReading;
  return true;
}

bool DrawingMaker::Step() noexcept {
  switch (phase_) {
    case Phase::kIdle:
    case Phase::kFinished:
      return false;
    case Phase::kReading:
      ReadingStep();
      break;
    case Phase::kOutline:
    case Phase::kFinishing: {
      const std::uint64_t started = Now();
      if (phase_ == Phase::kOutline) {
        OutlineStep();
      } else {
        FinishStep();
      }
      times_.drawing += Now() - started;
      break;
    }
    case Phase::kDrawing:
      DrawingStep();
      break;
    case Phase::kRows:
      RowStep();
      break;
  }
  return phase_ != Phase::kIdle && phase_ != Phase::kFinished;
}

void DrawingMaker::ReadingStep() noexcept {
  const std::uint64_t started = Now();
  // The renderer can still have work to do from the last bytes it consumed,
  // even at the file's end.
  if (inputAt_ < inputSize_ || renderer_.Pending()) {
    inputAt_ += renderer_.Step(core::TextOf(memory_.input.subspan(inputAt_, inputSize_ - inputAt_)));
    phase_ = Phase::kOutline;
    OutlineStep();
    times_.drawing += Now() - started;
    return;
  }
  const std::ptrdiff_t read = source_->Read(memory_.input);
  times_.reading += Now() - started;
  if (read < 0) {
    Fail(DrawingMakeStatus::kSourceFailed);
    return;
  }
  inputAt_ = 0;
  inputSize_ = static_cast<std::size_t>(read);
  if (read == 0) {
    const std::uint64_t ended = Now();
    SourceEnded();
    times_.drawing += Now() - ended;
  }
}

void DrawingMaker::OutlineStep() noexcept {
  // A line that ends a closed subpath can also emit its join and caps.
  // Leave that much space before asking for the next piece of the stroke.
  constexpr std::size_t kLines = 32;
  static_assert(kLines + Stroker::kMostLinesPerLine + Stroker::kMostLinesPerEnd <= SpoolWriter::Batch::kLines);
  if (steps_.path.Overflowed()) {
    Fail(DrawingMakeStatus::kNoRoom);
    return;
  }
  if (renderer_.Report().lines >= kMostLines) {
    Fail(DrawingMakeStatus::kTooLarge);
    return;
  }
  bool more = true;
  if (!batch_ || batch_->Empty()) {
    for (unsigned i = 0; i < 32 && more && (!batch_ || batch_->Lines() < kLines); ++i) {
      more = renderer_.Continue();
    }
  }
  if (batch_) {
    const bool pending = spool_.DrainStep(kChunksPerStep);
    if (spool_.Status() != SpoolStatus::kOk) {
      RecordingFailed();
      return;
    }
    more = more || pending;
  }
  if (!more) {
    phase_ = Phase::kReading;
  }
}

void DrawingMaker::RecordingFailed() noexcept {
  Fail(spool_.Status() == SpoolStatus::kNoRoom ? DrawingMakeStatus::kTooLarge : DrawingMakeStatus::kStoreFailed);
}

void DrawingMaker::SourceEnded() noexcept {
  if (renderer_.Finish() == SvgStatus::kNotSvg) {
    Fail(DrawingMakeStatus::kNotSvg);
    return;
  }
  if (whole_) {
    phase_ = Phase::kRows;
    return;
  }
  phase_ = Phase::kFinishing;
}

void DrawingMaker::FinishStep() noexcept {
  if (spool_.FinishStep(kChunksPerStep)) {
    return;
  }
  if (spool_.Status() != SpoolStatus::kOk) {
    RecordingFailed();
    return;
  }
  batch_ = nullptr;
  if (!BeginBand()) {
    Fail(DrawingMakeStatus::kNoRoom);
  }
}

bool DrawingMaker::BeginBand() noexcept {
  // The band's grays replace the definitions, which the renderer has finished
  // with, and its chunks come back after the record of which band each is in.
  const std::size_t rows = std::min<std::uint32_t>(bandRows_, height_ - row_);
  phase_ = Phase::kDrawing;
  return BeginFiller(memory_.window.first(rows * width_), memory_.afterSource) &&
         spool_.BeginBand(row_ / bandRows_,
                          memory_.window.subspan(kDefinitionBytes + kMostChunks, SpoolWriter::kChunkBytes));
}

void DrawingMaker::DrawingStep() noexcept {
  const std::uint64_t started = Now();
  const bool more = spool_.ReplayStep(filler_);
  times_.drawing += Now() - started;
  if (more) {
    return;
  }
  if (spool_.Status() != SpoolStatus::kOk) {
    RecordingFailed();
    return;
  }
  phase_ = Phase::kRows;
}

void DrawingMaker::RowStep() noexcept {
  const std::uint64_t started = Now();
  // The ditherer works in place.
  const std::span<std::uint8_t> row = gray_.subspan(std::size_t{row_ % bandRows_} * width_, width_);
  if (!ditherer_.Row(row)) {
    Fail(DrawingMakeStatus::kBadSize);
    return;
  }
  times_.dithering += Now() - started;
  sink_->Row(row_, row);
  ++row_;
  if (row_ == height_) {
    phase_ = Phase::kFinished;
  } else if (row_ % bandRows_ == 0 && !BeginBand()) {
    Fail(DrawingMakeStatus::kNoRoom);
  }
}

}  // namespace bn::draw
