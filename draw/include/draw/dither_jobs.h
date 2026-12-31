#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/clock.h"
#include "core/job.h"
#include "core/job_run.h"
#include "core/trace.h"
#include "draw/dither.h"
#include "draw/row_sink.h"

namespace bn::draw {

// Scratch for one picture at a time. The producer fills one buffer with
// scaled rows while a job dithers the other. Only the producer touches
// the sink, one row per visit. The worker owns the ditherer (including its
// error rows) and its batch from submission until collection. It never
// follows a pointer into the decoder, the file or the cache.
//
// The executor and optional worker clock outlive this object. That clock
// must be safe to read on the worker. No clock means no worker timing.
class DitherJobs {
 public:
  explicit DitherJobs(core::JobExecutor& executor, core::Clock* workerClock = nullptr) noexcept
      : batch_(workerClock), run_(executor, batch_) {}
  DitherJobs(const DitherJobs&) = delete;
  DitherJobs& operator=(const DitherJobs&) = delete;
  ~DitherJobs() = default;

  // Decline very small pictures and rows too large for a batch.
  bool Begin(Ditherer& ditherer, std::uint32_t width, std::uint32_t height) noexcept;
  void Cancel() noexcept;
  // Before decoding or scaling, call once. True if this visit was used
  // waiting for space or returning a row. After the last input, pass
  // finished until this returns false. Only Push when this returns false.
  bool Advance(bool finished, RowSink& sink) noexcept;
  // A full second buffer or the end of the image leaves no work for
  // the producer until the submitted job finishes.
  bool Waiting() const noexcept { return run_.Waiting(); }
  bool WillWake() const noexcept { return Waiting() && run_.WillWake(); }
  void Push(std::span<const std::uint8_t> row) noexcept;
  std::uint32_t RowsMade() const noexcept { return sent_; }
  std::uint64_t DitheringUs() const noexcept { return ditheringUs_; }

 private:
  static constexpr std::size_t kBytes = 8192;
  using Buffer = std::array<std::uint8_t, kBytes>;

  struct Batch final : core::Job {
    explicit Batch(core::Clock* timer) noexcept : Job(core::TracePart::kDraw), clock(timer) {}
    bool Step() noexcept override;
    core::Clock* clock;
    Ditherer* ditherer = nullptr;
    std::span<std::uint8_t> left;
    std::size_t width = 0;
    std::uint64_t timeUs = 0;
  };

  void Submit() noexcept;
  Batch batch_;
  std::array<Buffer, 2> buffers_{};
  std::size_t filling_ = 0;
  std::size_t width_ = 0;
  std::size_t limit_ = 0;
  std::size_t filled_ = 0;
  std::span<std::uint8_t> output_;
  core::JobRun run_;
  std::uint32_t sent_ = 0;
  std::uint64_t ditheringUs_ = 0;
};

}  // namespace bn::draw
