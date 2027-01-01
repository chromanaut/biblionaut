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

// Dithers the rows of one picture at a time in jobs, which a worker can run on
// the second core. docs/pictures.md explains the design.
//
// The producer, the task that decodes and scales the picture, fills one buffer
// with rows while a job dithers the other. Call Begin(), and then in each step:
//
//   1. Call Advance(). If it returns true, the step is done.
//   2. Otherwise, do a piece of the decoding or scaling. If that makes a row,
//      call Push().
//
// After the last row, call Advance(true, ...) until it returns false.
//
// From Begin() until Cancel() or that last call, only this object may use the
// ditherer and its errors. Apart from them and the clock, a job uses only its
// buffer, and never the decoder, the file, or the cache. Only the producer
// calls these functions, and Advance() calls the sink on the same task.
class DitherJobs {
 public:
  // `executor` and `workerClock` must outlast this object. The jobs read the
  // clock to time the dithering, so it must be safe to read on the worker.
  // Without a clock, DitheringUs() is 0.
  explicit DitherJobs(core::JobExecutor& executor, core::Clock* workerClock = nullptr) noexcept
      : batch_(workerClock), run_(executor, batch_) {}
  DitherJobs(const DitherJobs&) = delete;
  DitherJobs& operator=(const DitherJobs&) = delete;
  ~DitherJobs() = default;

  // Begins a picture of `width` by `height` pixels. `ditherer` must have begun
  // the same picture. Returns false if the picture is too small to be worth a
  // job, or if a row does not fit in a buffer. The caller then dithers the rows
  // itself.
  bool Begin(Ditherer& ditherer, std::uint32_t width, std::uint32_t height) noexcept;
  // Cancels the current job, and drops the rows that the sink has not received.
  void Cancel() noexcept;
  // Passes at most one dithered row to `sink`. `finished` is whether the
  // producer has pushed the picture's last row. Returns false if the producer
  // can push a row, or, if `finished`, once the sink has every row. Returns
  // true if it passed on a row, ran a part of a job that the executor did not
  // accept, or has to wait for the job.
  bool Advance(bool finished, RowSink& sink) noexcept;
  // Returns whether the producer has nothing to do until the job finishes: the
  // other buffer is full, or the picture has ended.
  bool Waiting() const noexcept { return run_.Waiting(); }
  // Returns whether Waiting() is true and the end of the job will wake the
  // application's loop.
  bool WillWake() const noexcept { return Waiting() && run_.WillWake(); }
  // Copies the picture's next row. Call it at most once after each Advance()
  // that returned false.
  void Push(std::span<const std::uint8_t> row) noexcept;
  // Returns how many rows the sink has received.
  std::uint32_t RowsMade() const noexcept { return sent_; }
  // Returns how long the finished jobs took, in microseconds.
  std::uint64_t DitheringUs() const noexcept { return ditheringUs_; }

 private:
  static constexpr std::size_t kBytes = 8192;
  using Buffer = std::array<std::uint8_t, kBytes>;

  // The job that dithers a buffer, one row in each step.
  struct Batch final : core::Job {
    explicit Batch(core::Clock* timer) noexcept : Job(core::TracePart::kDraw), clock(timer) {}
    bool Step() noexcept override;
    core::Clock* clock;
    Ditherer* ditherer = nullptr;
    std::span<std::uint8_t> left;  // The rows that are not dithered yet.
    std::size_t width = 0;
    std::uint64_t timeUs = 0;
  };

  void Submit() noexcept;
  Batch batch_;
  std::array<Buffer, 2> buffers_{};
  std::size_t filling_ = 0;  // The index of the buffer that the producer fills.
  std::size_t width_ = 0;
  std::size_t limit_ = 0;           // The most bytes of rows in one job.
  std::size_t filled_ = 0;          // The bytes pushed into the current buffer.
  std::span<std::uint8_t> output_;  // The rows of the last job that the sink has not received.
  core::JobRun run_;
  std::uint32_t sent_ = 0;
  std::uint64_t ditheringUs_ = 0;
};

}  // namespace bn::draw
