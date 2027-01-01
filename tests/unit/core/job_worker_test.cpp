#include "desktop/job_worker.h"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <random>
#include <span>
#include <thread>
#include <vector>

#include "clock_fakes.h"
#include "core/cooperative_jobs.h"
#include "core/job.h"
#include "core/job_run.h"
#include "core/job_worker.h"
#include "core/trace.h"
#include "core/trace_ids.h"
#include "core/work_slice.h"
#include "counters.h"
#include "draw/dither_jobs.h"
#include "hw/trace_ids.h"
#include "input_fakes.h"
#include "trace_fakes.h"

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

TEST(WorkSlice, YieldsToQueuedInputAtTheNextCheckWithoutConsumingIt) {
  bn::test::TraceFixture<8> trace;
  bn::test::FakeInput input;
  const bn::core::Deadline deadline{trace.clock, 20'000, &input};
  unsigned steps = 0;
  const auto work = [&] {
    trace.clock.now += 250;
    if (++steps == 2) {
      input.Press(bn::core::Button::kDown, trace.clock.now);
    }
    return true;
  };
  EXPECT_TRUE(bn::core::RunSlice(deadline, true, work));
  EXPECT_EQ(steps, 5U);
  EXPECT_TRUE(bn::core::RunSlice(deadline, true, work));
  EXPECT_EQ(steps, 6U);  // Even a full queue cannot starve the step.
  EXPECT_TRUE(bn::core::RunSlice({trace.clock, 1500, &input}, true, work));
  EXPECT_EQ(steps, 7U);
  bn::core::InputEvent event{};
  ASSERT_TRUE(input.Next(event));
  EXPECT_EQ(event.timeUs, 500U);
  EXPECT_FALSE(input.Pending());
  std::array<bn::core::TraceRecord, 8> records{};
  ASSERT_EQ(trace.tracer.Drain(records), BN_TRACE_LEVEL >= 3 ? 3U : 0U);
  if (BN_TRACE_LEVEL >= 3) {
    EXPECT_EQ(records[0].id, bn::core::kSpanSliceInput);
    EXPECT_EQ(records[0].arg, 5U);
    EXPECT_EQ(records[1].id, bn::core::kSpanSliceInput);
    EXPECT_EQ(records[2].id, bn::core::kSpanSliceDeadline);
  }
}

TEST(WorkSlice, ProfilesTheStopReasonAndStepCountOnlyAtLevelThree) {
  bn::test::TraceFixture<8> trace;
  const bn::core::Deadline deadline{trace.clock, 30};
  const auto work = [&] {
    trace.clock.now += 10;
    return true;
  };
  EXPECT_TRUE(bn::core::RunSlice<2>(deadline, true, work));
  EXPECT_TRUE(bn::core::RunSlice(deadline, true, work));
  EXPECT_FALSE(bn::core::RunSlice<1>(deadline, true, [] { return false; }));
  std::array<bn::core::TraceRecord, 8> records{};
  ASSERT_EQ(trace.tracer.Drain(records), BN_TRACE_LEVEL >= 3 ? 3U : 0U);
  if (BN_TRACE_LEVEL >= 3) {
    EXPECT_EQ(records[0].id, bn::core::kSpanSliceLimit);
    EXPECT_EQ(records[0].arg, 2U);
    EXPECT_EQ(records[0].durationUs, 20U);
    EXPECT_EQ(records[1].id, bn::core::kSpanSliceDeadline);
    EXPECT_EQ(records[1].arg, 1U);
    EXPECT_EQ(records[1].durationUs, 10U);
    EXPECT_EQ(records[2].id, bn::core::kSpanSliceStop);
    EXPECT_EQ(records[2].arg, 1U);
  }
}

struct Count final : bn::core::Job {
  Count() noexcept : Job(bn::core::TracePart::kDraw) {}
  bool Step() noexcept override { return ++count < 5; }
  unsigned count = 0;
};

// The test delivers the wakeups itself, so that both sides can use the same
// fake clock.
class ManualWorker final : public bn::core::JobWorker {
 public:
  void Run() noexcept { Work(bn::hw::kSpanJobQueue, bn::hw::kSpanJobRun); }

 private:
  void Wake() noexcept override {}
  void Wait() noexcept override { Run(); }
};

TEST(JobRun, CountsEachJobAndOnlyWaitsWhenTheProducerNeedsTheResult) {
  using bn::test::CounterNow;
  const auto submitted = CounterNow("jobs_submitted");
  const auto local = CounterNow("jobs_local");
  const auto waited = CounterNow("jobs_waited");
  const auto completed = CounterNow("jobs_completed");
  const auto canceled = CounterNow("jobs_canceled");
  bn::test::TraceFixture<12> trace;
  ManualWorker worker;
  Count count;
  Count other;
  bn::core::JobRun run(worker, count);
  bn::core::JobRun fallback(worker, other);
  run.Start();
  run.Start();
  fallback.Start();
  EXPECT_TRUE(fallback.Advance());
  EXPECT_FALSE(fallback.Waiting());
  fallback.Cancel();
  trace.clock.now = 10;
  EXPECT_TRUE(run.Advance(false));
  EXPECT_FALSE(run.Waiting());
  trace.clock.now = 20;
  EXPECT_TRUE(run.Advance());
  EXPECT_TRUE(run.Waiting());
  trace.clock.now = 30;
  EXPECT_TRUE(run.Advance());
  worker.Run();
  trace.clock.now = 50;
  EXPECT_FALSE(run.Advance());
  EXPECT_FALSE(run.Waiting());
  EXPECT_FALSE(run.Advance());
  run.Start();
  run.Cancel();
  run.Cancel();
  EXPECT_EQ(CounterNow("jobs_submitted") - submitted, 2U);
  EXPECT_EQ(CounterNow("jobs_local") - local, 1U);
  EXPECT_EQ(CounterNow("jobs_waited") - waited, 1U);
  EXPECT_EQ(CounterNow("jobs_completed") - completed, 1U);
  EXPECT_EQ(CounterNow("jobs_canceled") - canceled, 2U);

  std::array<bn::core::TraceRecord, 12> capture{};
  ASSERT_EQ(trace.tracer.Drain(capture), BN_TRACE_LEVEL >= 3 ? 7U : 0U);
  const auto records = std::span{capture}.subspan(1);
  if (BN_TRACE_LEVEL >= 3) {
    EXPECT_EQ(records[0].id, bn::hw::kSpanJobQueue);
    EXPECT_EQ(capture.front().id, bn::core::kSpanJobLocal);
    for (const auto index : {0U, 1U, 3U, 4U, 6U}) {
      EXPECT_EQ(capture[index].arg, static_cast<unsigned>(bn::core::TracePart::kDraw));
    }
    EXPECT_EQ(records[0].durationUs, 30U);
    EXPECT_EQ(records[1].id, bn::hw::kSpanJobRun);
    EXPECT_EQ(records[1].arg, 5U);
    EXPECT_EQ(records[2].id, bn::core::kSpanJobWait);
    EXPECT_EQ(records[2].startUs, 20U);
    EXPECT_EQ(records[2].durationUs, 30U);
    EXPECT_EQ(records[4].id, bn::hw::kSpanJobRun);
    EXPECT_EQ(records[4].arg, 0U);
    EXPECT_EQ(records[5].id, bn::core::kSpanJobCancel);
  }
}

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

TEST(JobWorker, CompletionWakesATimedPauseOnceWithoutCollectingTheSlot) {
  bn::hw::DesktopJobWorker worker;
  EXPECT_FALSE(worker.WakesLoop());
  EXPECT_FALSE(worker.WaitForCompletion(std::chrono::milliseconds(0)));
  Count count;
  Count other;
  ASSERT_TRUE(worker.Submit(count));
  ASSERT_TRUE(worker.WaitForCompletion(std::chrono::seconds(5)));
  EXPECT_FALSE(worker.WaitForCompletion(std::chrono::milliseconds(0)));
  EXPECT_FALSE(worker.Submit(other));
  EXPECT_FALSE(worker.Advance());
  EXPECT_EQ(count.count, 5U);
  ASSERT_TRUE(worker.Submit(other));
  worker.Cancel();
  EXPECT_FALSE(worker.Advance());
}

TEST(JobWorker, PublishesEachTimestampWithItsJobAndFinishesTracingBeforeCollection) {
  // Only the worker writes to the trace ring. Between jobs, the producer owns
  // the data again, so it can change the fake clock and empty the ring.
  bn::test::TraceFixture<8> trace;
  bn::hw::DesktopJobWorker worker;
  for (unsigned round = 0; round < 100; ++round) {
    Count count;
    trace.clock.now = std::uint64_t{round} * 100;
    ASSERT_TRUE(worker.Submit(count));
    while (worker.Advance()) {
      std::this_thread::yield();
    }
    std::array<bn::core::TraceRecord, 8> records{};
    ASSERT_EQ(trace.tracer.Drain(records), BN_TRACE_LEVEL >= 3 ? 2U : 0U);
    if (BN_TRACE_LEVEL >= 3) {
      EXPECT_EQ(records[0].id, bn::hw::kSpanJobQueue);
      EXPECT_EQ(records[0].startUs, trace.clock.now);
      EXPECT_EQ(records[1].id, bn::hw::kSpanJobRun);
      EXPECT_EQ(records[1].arg, count.count);
    }
  }
}

TEST(JobRun, ReleasesEverySubmissionExactlyOnceAcrossInterruptionsAndDestruction) {
  bn::hw::DesktopJobWorker worker;
  using bn::test::CounterNow;
  const auto submitted = CounterNow("jobs_submitted");
  const auto completed = CounterNow("jobs_completed");
  const auto canceled = CounterNow("jobs_canceled");
  std::mt19937 random(781);  // NOLINT(bugprone-random-generator-seed): a fixed seed makes a failure reproducible.
  constexpr unsigned kRounds = 2000;
  unsigned collected = 0;
  for (unsigned round = 0; round < kRounds; ++round) {
    Count job;
    {
      bn::core::JobRun run(worker, job);
      run.Start();
      ASSERT_TRUE(run.Submitted());
      // Vary when the caller needs the result, and whether collection,
      // cancellation, or destruction releases the slot.
      const auto polls = random() % 8;
      for (unsigned i = 0; i < polls && run.Active(); ++i) {
        if (run.Advance(random() % 2 == 0)) {
          std::this_thread::yield();
        }
      }
      if (!run.Active()) {
        ++collected;
        ASSERT_EQ(job.count, 5U);
      } else if (random() % 2 != 0) {
        run.Cancel();
        run.Cancel();
      }
    }
    // Reuse the same memory immediately, even if the cancellation came during
    // the worker's last step. ThreadSanitizer checks the handoff.
    ASSERT_LE(job.count, 5U);
    job.count = 0;
  }
  EXPECT_EQ(CounterNow("jobs_submitted") - submitted, kRounds);
  EXPECT_EQ(CounterNow("jobs_completed") - completed, collected);
  EXPECT_EQ(CounterNow("jobs_canceled") - canceled, kRounds - collected);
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
