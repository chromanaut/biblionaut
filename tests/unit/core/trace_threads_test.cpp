#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#include "core/clock.h"
#include "core/trace.h"
#include "hw/task_numbers.h"
#include "thread_progress.h"

namespace {

using bn::core::SpanId;
using bn::core::TraceKind;
using bn::core::Tracer;
using bn::core::TraceRecord;
using bn::test::Progress;

// A clock that any thread may read. Each reading is one microsecond after
// the one before.
class SharedClock final : public bn::core::Clock {
 public:
  std::uint64_t NowUs() noexcept override { return now_.fetch_add(1, std::memory_order_relaxed); }

 private:
  std::atomic<std::uint64_t> now_{0};
};

// The firmware's trace lock and task numbers (esp32/trace_sync.cpp), with a
// mutex in place of the spinlock and thread ids in place of task handles.
class ThreadTraceSync final : public bn::core::TraceSync {
 public:
  void Lock() noexcept override { mutex_.lock(); }
  void Unlock() noexcept override { mutex_.unlock(); }
  std::uint8_t CurrentTask() noexcept override {
    return tasks_.NumberOf(std::this_thread::get_id(), *this).value_or(bn::core::kTraceTaskOther);
  }

 private:
  std::mutex mutex_;
  bn::hw::TaskNumbers<std::thread::id, 12> tasks_;
};

// Each record a writer makes carries the writer in its id and in the top
// byte of its argument, and its own sequence number in the rest of the
// argument. Every third record is an instant, and the others are spans.
constexpr std::uint32_t kSequenceBits = 24;
constexpr std::uint32_t kSequenceMask = (1U << kSequenceBits) - 1;

SpanId WriterSpan(std::uint32_t writer) {
  return bn::core::MakeSpanId(bn::core::TracePart::kCore, static_cast<std::uint8_t>(writer));
}

// Returns the writer of `record`, or nothing if its fields do not all
// belong to one record that a writer made.
std::optional<std::uint32_t> WriterOf(const TraceRecord& record) {
  const std::uint32_t writer = unsigned{std::to_underlying(record.id)} & 0xFFU;
  const std::uint32_t sequence = record.arg & kSequenceMask;
  const bool instant = sequence % 3 == 0;
  const bool whole =
      bn::core::PartOf(record.id) == bn::core::TracePart::kCore && (record.arg >> kSequenceBits) == writer &&
      record.kind == (instant ? TraceKind::kInstant : TraceKind::kSpan) && (!instant || record.durationUs == 0);
  return whole ? std::optional<std::uint32_t>{writer} : std::nullopt;
}

// Several tasks record into one tracer at once while another drains it,
// as on the device the loop, the T5's refresh task on the other core and
// the panel's interrupt handler record while the loop sends the records
// out. The writers start before the tracer exists and wait for it to be
// installed, so that installing it is what orders them after its
// construction. They record through the same functions the trace macros
// use. The drainer also reads the counts and copies the newest records, as
// the application and a crash report do. Every record must be drained
// whole, once, in the order its writer made it, or be counted as dropped,
// and each writer's records must carry one task number of its own. Under
// ThreadSanitizer (the threads preset), an access that the tracer's lock
// or its installation does not order fails the test as well. Every 1,000
// records, each writer waits until the drainer has made a whole pass, so
// the drainer drains while the writers record however busy the computer
// is.
TEST(Tracer, DrainsEveryRecordWholeWhileSeveralTasksRecordAtOnce) {
  constexpr std::uint32_t kWriters = 4;
  constexpr std::uint32_t kRecordsEach = 20000;
  constexpr std::uint32_t kRecordsBetweenWaits = 1000;
  constexpr std::size_t kCapacity = 64;
  SharedClock clock;
  ThreadTraceSync sync;
  std::array<TraceRecord, kCapacity> storage{};
  std::optional<Tracer> made;
  std::atomic<std::uint32_t> finished{0};
  Progress passes;

  std::vector<std::thread> writers;
  writers.reserve(kWriters);
  for (std::uint32_t writer = 0; writer < kWriters; ++writer) {
    writers.emplace_back([&finished, &passes, writer] {
      while (bn::core::ActiveTracer() == nullptr) {
        std::this_thread::yield();
      }
      const SpanId id = WriterSpan(writer);
      for (std::uint32_t sequence = 0; sequence < kRecordsEach; ++sequence) {
        const std::uint32_t arg = (writer << kSequenceBits) | sequence;
        if (sequence % 3 == 0) {
          bn::core::TraceInstant(id, arg);
        } else if (sequence % 3 == 1) {
          bn::core::TraceSpanSince(id, bn::core::TraceNow(), arg);
        } else {
          const bn::core::ScopedSpan span(id, arg);
        }
        if ((sequence + 1) % kRecordsBetweenWaits == 0 && sequence + 1 < kRecordsEach) {
          passes.WaitForAPass();
        }
      }
      finished.fetch_add(1, std::memory_order_release);
    });
  }

  Tracer& tracer = made.emplace(storage, clock, sync);
  bn::core::SetActiveTracer(&tracer);

  std::vector<TraceRecord> drained;
  drained.reserve(std::size_t{kWriters} * kRecordsEach);
  std::array<TraceRecord, 8> chunk{};
  std::array<TraceRecord, 16> latest{};
  std::size_t drainedWhileRecording = 0;
  std::size_t tornCopies = 0;
  std::uint32_t lastWritten = 0;
  std::size_t writtenWentBack = 0;
  for (std::uint32_t pass = 0;; ++pass) {
    const bool done = finished.load(std::memory_order_acquire) == kWriters;
    const std::size_t count = tracer.Drain(chunk);
    for (std::size_t i = 0; i < count; ++i) {
      drained.push_back(chunk[i]);
    }
    if (!done) {
      drainedWhileRecording += count;
    }
    passes.Passed();
    if (pass % 16 == 0) {
      const std::uint32_t written = tracer.WrittenCount();
      writtenWentBack += written < lastWritten ? 1 : 0;
      lastWritten = written;
      (void)tracer.DroppedCount();
      const std::size_t copied = tracer.CopyLatest(latest);
      for (std::size_t i = 0; i < copied; ++i) {
        tornCopies += WriterOf(latest[i]) ? 0 : 1;
      }
    }
    if (done && count == 0) {
      break;
    }
    if (count == 0) {
      std::this_thread::yield();
    }
  }
  for (std::thread& thread : writers) {
    thread.join();
  }
  bn::core::SetActiveTracer(nullptr);

  const std::uint32_t written = tracer.WrittenCount();
  EXPECT_EQ(written, kWriters * kRecordsEach);
  EXPECT_EQ(drained.size() + tracer.DroppedCount(), written);
  // The writers' waits ensure that the drainer drains some records while the
  // writers record.
  EXPECT_GT(drainedWhileRecording, 0u) << "no record was drained while the writers recorded";
  EXPECT_EQ(tornCopies, 0u);
  EXPECT_EQ(writtenWentBack, 0u);

  // Each drained record must be whole, and each writer's records must be in the
  // order the writer made them, so none was drained twice.
  std::size_t torn = 0;
  std::size_t outOfOrder = 0;
  std::size_t wrongTask = 0;
  std::array<std::optional<std::uint32_t>, kWriters> lastSequence{};
  std::array<std::optional<std::uint8_t>, kWriters> task{};
  for (const TraceRecord& record : drained) {
    const std::optional<std::uint32_t> writer = WriterOf(record);
    if (!writer || *writer >= kWriters) {
      ++torn;
      continue;
    }
    const std::uint32_t sequence = record.arg & kSequenceMask;
    std::optional<std::uint32_t>& last = lastSequence[*writer];
    outOfOrder += last && sequence <= *last ? 1 : 0;
    last = sequence;
    std::optional<std::uint8_t>& number = task[*writer];
    if (!number) {
      number = record.task;
    }
    wrongTask += number == record.task ? 0 : 1;
  }
  EXPECT_EQ(torn, 0u);
  EXPECT_EQ(outOfOrder, 0u);
  EXPECT_EQ(wrongTask, 0u);
  // Each writer had its own task number.
  for (std::uint32_t a = 0; a < kWriters; ++a) {
    for (std::uint32_t b = a + 1; b < kWriters; ++b) {
      if (task[a] && task[b]) {
        EXPECT_NE(task[a], task[b]) << "writers " << a << " and " << b;
      }
    }
  }
}

}  // namespace
