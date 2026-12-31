#include "desktop/job_worker.h"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <span>
#include <thread>
#include <vector>

#include "clock_fakes.h"
#include "core/cooperative_jobs.h"
#include "core/job.h"
#include "core/job_run.h"
#include "core/work_slice.h"
#include "draw/dither_jobs.h"

namespace {

TEST(WorkSlice, YieldsOnDeadlineWaitOrCountAndAlwaysMakesProgress) {
  enum class Result : std::uint8_t { kMore, kWaiting };
  bn::test::SteppingClock clock(10);
  std::size_t steps = 0;
  const auto work = [&] {
    ++steps;
    return Result::kMore;
  };
  EXPECT_EQ(bn::core::RunSlice({clock, 25}, Result::kMore, work), Result::kMore);
  EXPECT_EQ(steps, 3U);
  EXPECT_EQ(bn::core::RunSlice({clock, 25}, Result::kMore, work), Result::kMore);
  EXPECT_EQ(steps, 4U);
  clock.step = 0;
  steps = 0;
  EXPECT_EQ(bn::core::RunSlice({clock, 100}, Result::kMore, work), Result::kMore);
  EXPECT_EQ(steps, bn::core::kMostStepsPerSlice);
  steps = 0;
  EXPECT_EQ(bn::core::RunSlice<16>({clock, 100}, Result::kMore, work), Result::kMore);
  EXPECT_EQ(steps, 16U);
  EXPECT_EQ(bn::core::RunSlice<1>({clock, 100}, Result::kMore, work), Result::kMore);
  EXPECT_EQ(steps, 17U);
  steps = 0;
  EXPECT_EQ(bn::core::RunSlice({clock, 100}, Result::kMore,
                               [&] {
                                 ++steps;
                                 return Result::kWaiting;
                               }),
            Result::kWaiting);
  EXPECT_EQ(steps, 1U);
}

struct Count final : bn::core::Job {
  bool Step() noexcept override { return ++count < 5; }
  unsigned count = 0;
};

TEST(JobRun, RefusalStepsLocallyAndLeavesTheSlotAlone) {
  bn::core::CooperativeJobs worker;
  Count other;
  ASSERT_TRUE(worker.Submit(other));
  Count own;
  bn::core::JobRun run(worker, own);
  run.Start();
  EXPECT_FALSE(run.Submitted());
  EXPECT_EQ(own.count, 0U);
  EXPECT_TRUE(run.Advance());
  EXPECT_EQ(own.count, 1U);
  run.Cancel();
  EXPECT_FALSE(run.Advance());
  EXPECT_EQ(other.count, 0U);
  EXPECT_TRUE(worker.Advance());
  EXPECT_EQ(other.count, 1U);
  worker.Cancel();
}

TEST(JobRun, RepeatedStartDoesNotStealOrRestartAnOutstandingJob) {
  bn::core::CooperativeJobs worker;
  Count count;
  {
    bn::core::JobRun run(worker, count);
    run.Start();
    run.Start();
    EXPECT_TRUE(run.Submitted());
    EXPECT_FALSE(run.WillWake());
    EXPECT_TRUE(run.Advance());
    EXPECT_EQ(count.count, 1U);
  }
  EXPECT_FALSE(worker.Advance());
  EXPECT_EQ(count.count, 1U);
}

TEST(JobWorker, CooperativeStepsAndCancellation) {
  bn::core::CooperativeJobs jobs;
  Count count;
  EXPECT_FALSE(jobs.Advance());
  ASSERT_TRUE(jobs.Submit(count));
  EXPECT_TRUE(jobs.Advance());
  EXPECT_EQ(count.count, 1U);
  jobs.Cancel();
  EXPECT_FALSE(jobs.Advance());
  EXPECT_EQ(count.count, 1U);
  ASSERT_TRUE(jobs.Submit(count));
  while (jobs.Advance()) {
  }
  EXPECT_EQ(count.count, 5U);
}

TEST(JobWorker, ResultsRemainReservedUntilCollected) {
  bn::hw::DesktopJobWorker jobs;
  for (unsigned round = 0; round < 2000; ++round) {
    Count count;
    Count other;
    ASSERT_TRUE(jobs.Submit(count));
    EXPECT_FALSE(jobs.Submit(other));
    while (jobs.Advance()) {
      std::this_thread::yield();
    }
    EXPECT_EQ(count.count, 5U);
    EXPECT_EQ(other.count, 0U);
  }
}

TEST(JobWorker, ShutsDownWithAJobStillRunning) {
  struct Loop final : bn::core::Job {
    bool Step() noexcept override {
      started.store(true);
      return true;
    }
    std::atomic<bool> started{false};
  } job;
  {
    bn::hw::DesktopJobWorker worker;
    ASSERT_TRUE(worker.Submit(job));
    while (!job.started.load()) {
      std::this_thread::yield();
    }
  }
  EXPECT_TRUE(job.started.load());
}

TEST(JobWorker, CancelsARunningJobBeforeReturningItsMemory) {
  struct Endless final : bn::core::Job {
    bool Step() noexcept override {
      ++steps;
      started.store(true);
      return true;
    }
    unsigned steps = 0;
    std::atomic<bool> started{false};
  };
  bn::hw::DesktopJobWorker jobs;
  for (unsigned i = 0; i < 100; ++i) {
    Endless job;
    ASSERT_TRUE(jobs.Submit(job));
    while (!job.started.load()) {
      std::this_thread::yield();
    }
    jobs.Cancel();
    EXPECT_NE(job.steps, 0U);
    EXPECT_FALSE(jobs.Advance());
  }
}

class Output final : public bn::draw::RowSink {
 public:
  void Row(std::uint32_t y, std::span<const std::uint8_t> gray) noexcept override {
    EXPECT_EQ(y, rows++);
    bytes.insert(bytes.end(), gray.begin(), gray.end());
  }
  std::uint32_t rows = 0;
  std::vector<std::uint8_t> bytes;
};

TEST(JobWorker, OverlapsRowsWithoutChangingPixelsAcrossBatchesOrRestarts) {
  constexpr std::uint32_t kWidth = 523;
  constexpr std::uint32_t kHeight = 111;
  bn::hw::DesktopJobWorker worker;
  bn::draw::DitherJobs jobs(worker);
  for (unsigned i = 0; i < 50; ++i) {
    bn::draw::Ditherer reference;
    bn::draw::Ditherer parallel;
    std::array<std::int16_t, bn::draw::Ditherer::ErrorsFor(kWidth)> a{};
    auto b = a;
    ASSERT_TRUE(reference.Begin(kWidth, 4, a));
    ASSERT_TRUE(parallel.Begin(kWidth, 4, b));
    ASSERT_TRUE(jobs.Begin(parallel, kWidth, kHeight));
    Output expected;
    Output actual;
    std::array<std::uint8_t, kWidth> row{};
    const bool abandon = i % 2 == 0;
    for (std::uint32_t y = 0; y < (abandon ? 15U : kHeight); ++y) {
      while (jobs.Advance(false, actual)) {
        std::this_thread::yield();
      }
      for (std::size_t x = 0; x < row.size(); ++x) {
        row[x] = static_cast<std::uint8_t>(x * 97 + std::size_t{y} * 31 + i);
      }
      jobs.Push(row);
      ASSERT_TRUE(reference.Row(row));
      expected.Row(y, row);
    }
    if (abandon) {
      jobs.Cancel();
      continue;
    }
    while (jobs.Advance(true, actual)) {
      std::this_thread::yield();
    }
    EXPECT_EQ(actual.bytes, expected.bytes);
    EXPECT_EQ(jobs.RowsMade(), kHeight);
  }
}

}  // namespace
