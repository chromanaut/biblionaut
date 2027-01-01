#include "draw/picture_maker.h"

#include <algorithm>

namespace bn::draw {

// The GIF reader's tables must fit in the memory for PNG's window.
static_assert(GifReader::kTableBytes <= PngReader::kWindowBytes);

const char* PictureMakeStatusName(PictureMakeStatus status) noexcept {
  switch (status) {
    case PictureMakeStatus::kOk:
      return "ok";
    case PictureMakeStatus::kNotBegun:
      return "not begun";
    case PictureMakeStatus::kNotMade:
      return "not made";
    case PictureMakeStatus::kUnreadable:
      return "unreadable";
    case PictureMakeStatus::kInterlaced:
      return "interlaced";
    case PictureMakeStatus::kNoRoom:
      return "no room";
    case PictureMakeStatus::kBadSize:
      return "bad size";
    case PictureMakeStatus::kTooLarge:
      return "too large";
  }
  return "?";
}

PictureMaker::PictureMaker(const Memory& memory, core::Clock* clock) noexcept
    : memory_(memory),
      clock_(clock),
      png_(memory.window, memory.rows),
      jpeg_(memory.rows, memory.window),
      gif_(memory.window, memory.rows),
      scaler_(memory.sums, memory.scaled),
      taken_(*this),
      dithered_(*this) {}

#ifdef BN_PICTURE_JOBS
void PictureMaker::UseJobs(DitherJobs& jobs) noexcept {
  if (phase_ == Phase::kMaking && !jobs_ && scaler_.RowsGiven() == 0 && jobs.Begin(ditherer_, newWidth_, newHeight_)) {
    jobs_ = &jobs;
  }
}
#endif

void PictureMaker::Stop() noexcept {
#ifdef BN_PICTURE_JOBS
  if (jobs_) {
    jobs_->Cancel();
    jobs_ = nullptr;
  }
#endif
  phase_ = Phase::kIdle;
}

void PictureMaker::BeginHeader(core::ByteSource& source, core::PictureKind kind) noexcept {
  Stop();
  headerKnown_ = false;
  width_ = 0;
  height_ = 0;
  readWidth_ = 0;
  readHeight_ = 0;
  times_ = {};
  sink_ = nullptr;
  kind_ = kind;
  status_ = PictureMakeStatus::kOk;
  // Without a sink, a decoder stops after the header.
  switch (kind_) {
    case core::PictureKind::kPng:
      png_.Begin(source, nullptr);
      break;
    case core::PictureKind::kJpeg:
      jpeg_.Begin(source, nullptr);
      break;
    case core::PictureKind::kGif:
      gif_.Begin(source, nullptr);
      break;
    default:
      kind_ = core::PictureKind::kOther;
      status_ = PictureMakeStatus::kNotMade;
      return;
  }
  phase_ = Phase::kHeader;
}

const char* PictureMaker::KindName() const noexcept {
  if (!headerKnown_) {
    return "?";
  }
  switch (kind_) {
    case core::PictureKind::kJpeg:
      return JpegKindName(jpegHeader_);
    case core::PictureKind::kGif:
      return gifHeader_.version89 ? "89a" : "87a";
    default:
      return PngColourName(pngHeader_.colour);
  }
}

bool PictureMaker::WantsFile() const noexcept {
  return headerKnown_ && kind_ == core::PictureKind::kJpeg && jpegHeader_.progressive &&
         JpegReader::ScanBytesFor(jpegHeader_) <= memory_.window.size();
}

bool PictureMaker::Make(core::ByteSource& source, std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                        RowSink& sink) noexcept {
  return Make(&source, nullptr, width, height, levels, sink);
}

bool PictureMaker::Make(core::ByteStore& file, std::uint32_t width, std::uint32_t height, std::uint32_t levels,
                        RowSink& sink) noexcept {
  return Make(nullptr, &file, width, height, levels, sink);
}

bool PictureMaker::Make(core::ByteSource* source, core::ByteStore* file, std::uint32_t width, std::uint32_t height,
                        std::uint32_t levels, RowSink& sink) noexcept {
  Stop();
  if (!headerKnown_ || status_ != PictureMakeStatus::kOk) {
    if (status_ == PictureMakeStatus::kOk) {
      status_ = PictureMakeStatus::kNotBegun;
    }
    return false;
  }
  if (width == 0 || height == 0 || width > memory_.row.size()) {
    status_ = PictureMakeStatus::kBadSize;
    return false;
  }
  std::uint64_t room = 0;
  JpegReduction reduction = JpegReduction::kNone;
  const JpegScans scans = file != nullptr && WantsFile() ? JpegScans::kAll : JpegScans::kFirst;
  switch (kind_) {
    case core::PictureKind::kJpeg:
      reduction = JpegReader::ReductionThatFits(jpegHeader_, width, height, memory_.rows.size(), scans);
      readWidth_ = JpegReader::WidthAt(jpegHeader_, reduction, scans);
      readHeight_ = JpegReader::HeightAt(jpegHeader_, reduction, scans);
      room = JpegReader::RowBytesFor(jpegHeader_, reduction, scans);
      break;
    case core::PictureKind::kGif:
      readWidth_ = gifHeader_.width;
      readHeight_ = gifHeader_.height;
      room = GifReader::RowBytesFor(gifHeader_);
      break;
    default:
      readWidth_ = pngHeader_.width;
      readHeight_ = pngHeader_.height;
      room = PngReader::RowBytesFor(pngHeader_);
      break;
  }
  rowRoom_ = room;
  if (room > memory_.rows.size()) {
    status_ = PictureMakeStatus::kNoRoom;
    return false;
  }
  if (scaler_.Begin(readWidth_, readHeight_, width, height, dithered_) != ScaleStatus::kOk ||
      !ditherer_.Begin(width, levels, memory_.errors)) {
    status_ = PictureMakeStatus::kBadSize;
    return false;
  }
  newWidth_ = width;
#ifdef BN_PICTURE_JOBS
  newHeight_ = height;
  delivered_ = 0;
#endif
  sink_ = &sink;
  times_ = {};
  if (file != nullptr) {
    fileSource_.Begin(*file);
    source = &fileSource_;
  }
  switch (kind_) {
    case core::PictureKind::kJpeg:
      if (file != nullptr) {
        jpeg_.Begin(*file, &taken_, reduction, scans);
      } else {
        jpeg_.Begin(*source, &taken_, reduction);
      }
      break;
    case core::PictureKind::kGif:
      gif_.Begin(*source, &taken_);
      break;
    default:
      png_.Begin(*source, &taken_);
      break;
  }
  phase_ = Phase::kMaking;
  return true;
}

bool PictureMaker::ReaderStep() noexcept {
  switch (kind_) {
    case core::PictureKind::kJpeg:
      return jpeg_.Step();
    case core::PictureKind::kGif:
      return gif_.Step();
    default:
      return png_.Step();
  }
}

bool PictureMaker::ReaderOk() const noexcept {
  switch (kind_) {
    case core::PictureKind::kJpeg:
      return jpeg_.Status() == JpegStatus::kOk;
    case core::PictureKind::kGif:
      return gif_.Status() == GifStatus::kOk;
    default:
      return png_.Status() == PngStatus::kOk;
  }
}

bool PictureMaker::ReaderHeaderKnown() const noexcept {
  switch (kind_) {
    case core::PictureKind::kJpeg:
      return jpeg_.HeaderKnown();
    case core::PictureKind::kGif:
      return gif_.HeaderKnown();
    default:
      return png_.HeaderKnown();
  }
}

const char* PictureMaker::ReaderStatusName() const noexcept {
  switch (kind_) {
    case core::PictureKind::kJpeg:
      return JpegStatusName(jpeg_.Status());
    case core::PictureKind::kGif:
      return GifStatusName(gif_.Status());
    default:
      return PngStatusName(png_.Status());
  }
}

bool PictureMaker::Finished() const noexcept { return phase_ == Phase::kFinished; }

bool PictureMaker::Step() noexcept {
  switch (phase_) {
    case Phase::kIdle:
    case Phase::kFinished:
      return false;

    case Phase::kHeader: {
      const bool more = ReaderStep();
      if (more) {
        return true;
      }
      phase_ = Phase::kIdle;
      if (!ReaderHeaderKnown() || !ReaderOk()) {
        status_ = PictureMakeStatus::kUnreadable;
        return false;
      }
      switch (kind_) {
        case core::PictureKind::kJpeg:
          jpegHeader_ = jpeg_.Header();
          width_ = jpegHeader_.width;
          height_ = jpegHeader_.height;
          break;
        case core::PictureKind::kGif:
          gifHeader_ = gif_.Header();
          width_ = gifHeader_.width;
          height_ = gifHeader_.height;
          break;
        default:
          pngHeader_ = png_.Header();
          width_ = pngHeader_.width;
          height_ = pngHeader_.height;
          if (pngHeader_.interlaced) {
            status_ = PictureMakeStatus::kInterlaced;
          }
          break;
      }
      if (status_ == PictureMakeStatus::kOk && (std::uint64_t{width_} * height_ > kMostPixels || height_ > kMostRows)) {
        status_ = PictureMakeStatus::kTooLarge;
      }
      headerKnown_ = true;
      return false;
    }

    case Phase::kMaking: {
#ifdef BN_PICTURE_JOBS
      // Once the scaler has every row, pass on all the dithered rows before the
      // decoder's last steps.
      if (jobs_) {
        const bool used = jobs_->Advance(scaler_.Finished(), *sink_);
        delivered_ = jobs_->RowsMade();
        times_.dithering = jobs_->DitheringUs();
        if (used) {
          return true;
        }
      }
#endif
      const std::uint64_t started = Now();
      sinkUs_ = 0;
      if (scaler_.Ready()) {
        // This step scales, dithers, and outputs one row. Subtract the time of
        // the ditherer and the sink from the scaling time.
        const std::uint64_t dithering = times_.dithering;
        static_cast<void>(scaler_.Step());
        times_.scaling += (Now() - started) - sinkUs_ - (times_.dithering - dithering);
      } else {
        // The decoder passes its rows to the scaler within this step. Subtract
        // the scaler's time from the reading time.
        const std::uint64_t scaling = times_.scaling;
        const bool more = ReaderStep();
        times_.reading += (Now() - started) - (times_.scaling - scaling);
        // A GIF's image can be much wider than its screen. The image
        // descriptor, which comes before the first row, states the image's
        // size, and the header does not.
        if (more && kind_ == core::PictureKind::kGif && gif_.ImageKnown() && gif_.ImagePixels() > kMostPixels) {
          Stop();
          status_ = PictureMakeStatus::kTooLarge;
          return false;
        }
        // Wait for the decoder to end, even after the last row. The PNG reader
        // then still checks the CRCs of the last chunks.
        if (!more && !scaler_.Ready()) {
          Stop();
          if (!ReaderOk()) {
            // The GIF reader finds an interlaced image only after the header.
            const bool interlaced = kind_ == core::PictureKind::kGif && gif_.Status() == GifStatus::kInterlaced;
            status_ = interlaced ? PictureMakeStatus::kInterlaced : PictureMakeStatus::kUnreadable;
          } else if (scaler_.Finished()) {
            phase_ = Phase::kFinished;
          }
          return false;
        }
      }
      if (scaler_.Status() != ScaleStatus::kOk) {
        Stop();
        status_ = PictureMakeStatus::kBadSize;
        return false;
      }
      return true;
    }
  }
  return false;
}

void PictureMaker::Taken::Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept {
  const std::uint64_t started = maker_.Now();
  maker_.scaler_.Row(y, gray);
  maker_.times_.scaling += maker_.Now() - started;
}

void PictureMaker::Taken::RowPiece(std::uint32_t y, std::uint32_t x, std::span<const std::uint8_t> gray) noexcept {
  const std::uint64_t started = maker_.Now();
  maker_.scaler_.RowPiece(y, x, gray);
  maker_.times_.scaling += maker_.Now() - started;
}

void PictureMaker::Dithered::Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept {
#ifdef BN_PICTURE_JOBS
  if (maker_.jobs_) {
    maker_.jobs_->Push(gray);
    return;
  }
#endif
  const std::uint64_t started = maker_.Now();
  // The ditherer changes the row in place, and the scaler's row is constant.
  const std::span<std::uint8_t> row = maker_.memory_.row.first(gray.size());
  std::ranges::copy(gray, row.begin());
  if (!maker_.ditherer_.Row(row)) {
    return;
  }
  const std::uint64_t dithered = maker_.Now();
  maker_.times_.dithering += dithered - started;
  maker_.sink_->Row(y, row);
#ifdef BN_PICTURE_JOBS
  ++maker_.delivered_;
#endif
  maker_.sinkUs_ += maker_.Now() - dithered;
}

}  // namespace bn::draw
