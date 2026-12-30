#include "draw/dither_jobs.h"

#include <algorithm>

namespace bn::draw {

bool DitherJobs::Batch::Step() noexcept {
  const std::uint64_t start = clock ? clock->NowUs() : 0;
  // Begin checked the width and the error storage. Every row is that wide.
  (void)ditherer->Row(left.first(width));
  left = left.subspan(width);
  if (clock) {
    timeUs += clock->NowUs() - start;
  }
  return !left.empty();
}

bool DitherJobs::Begin(Ditherer& ditherer, std::uint32_t width, std::uint32_t height) noexcept {
  Cancel();
  if (width == 0 || width > kBytes || std::uint64_t{width} * height < kBytes) {
    return false;
  }
  batch_.ditherer = &ditherer;
  batch_.width = width;
  width_ = width;
  limit_ = std::min<std::size_t>(16, kBytes / width_) * width_;
  sent_ = 0;
  ditheringUs_ = 0;
  return true;
}

void DitherJobs::Cancel() noexcept {
  if (pending_) {
    executor_.Cancel();
    pending_ = false;
  }
  output_ = {};
  filled_ = 0;
}

void DitherJobs::Submit() noexcept {
  output_ = std::span(buffers_[filling_]).first(filled_);
  batch_.left = output_;
  batch_.timeUs = 0;
  pending_ = executor_.Submit(batch_);
  filling_ ^= 1U;
  filled_ = 0;
}

void DitherJobs::Push(std::span<const std::uint8_t> row) noexcept {
  std::ranges::copy(row, std::span(buffers_[filling_]).subspan(filled_).begin());
  filled_ += width_;
  if (filled_ == limit_ && output_.empty()) {
    Submit();
  }
}

bool DitherJobs::Advance(bool finished, RowSink& sink) noexcept {
  if (output_.empty() && filled_ != 0 && (finished || filled_ == limit_)) {
    Submit();
  }
  if (output_.empty()) {
    return false;
  }
  if (pending_) {
    if (executor_.Advance()) {
      return finished || filled_ == limit_;
    }
    pending_ = false;
    ditheringUs_ += batch_.timeUs;
  } else if (!batch_.left.empty()) {
    // The executor declined the job. Keep the same error history and
    // make progress locally, without collecting another client's job.
    if (batch_.Step()) {
      return true;
    }
    ditheringUs_ += batch_.timeUs;
  }
  sink.Row(sent_++, output_.first(width_));
  output_ = output_.subspan(width_);
  return true;
}

}  // namespace bn::draw
