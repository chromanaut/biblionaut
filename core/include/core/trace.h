#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>

#include "core/clock.h"

// The timing trace: what ran, when, and for how long.
//
// BN_TRACE_SCOPE(id) measures a span: the work from the macro to the end of the
// enclosing scope. When the scope ends, the macro writes one record of fixed
// size (id, start, duration, argument, and task) into a ring buffer. A span
// costs two clock reads and one short critical section, and uses no strings and
// no allocation. TraceStream sends the records in the diagnostic stream, and
// bn-trace turns the ids back into names (docs/diagnostics.md).
//
// The ring keeps the newest records. If nothing drains it, new records
// overwrite the oldest ones, and the tracer counts those as dropped. A crash
// report can therefore include the last records before the crash.
//
// BN_TRACE_LEVEL sets at compile time how much to trace:
//   0  nothing: every macro below compiles to nothing
//   1  top-level spans and instants only
//   2  detailed spans too (the default)
//   3  frequent events within a turn of the loop too (docs/turn-timing.md)

#ifndef BN_TRACE_LEVEL
#define BN_TRACE_LEVEL 2
#endif

namespace bn::core {

// The part of the program that a span ID belongs to. Each part numbers its own
// spans, so a new span changes only its own part.
enum class TracePart : std::uint8_t {
  kCore = 0,
  kHw = 1,
  kEpub = 2,
  kDraw = 3,
  kLayout = 4,
  kReader = 5,
};

// Identifies what a record measures. Use MakeSpanId(). The values are part of
// the trace format: never renumber an id that is in use.
enum class SpanId : std::uint16_t {};

constexpr SpanId MakeSpanId(TracePart part, std::uint8_t index) noexcept {
  return static_cast<SpanId>((unsigned{std::to_underlying(part)} << 8U) | index);
}

constexpr TracePart PartOf(SpanId id) noexcept { return static_cast<TracePart>(std::to_underlying(id) >> 8U); }

// Task numbers with a fixed meaning. The port numbers ordinary tasks from 0, in
// the order in which they first record something.
inline constexpr std::uint8_t kTraceTaskOther = 254;      // Any task beyond those that the port can number.
inline constexpr std::uint8_t kTraceTaskInterrupt = 255;  // Recorded from an interrupt handler.

enum class TraceKind : std::uint8_t {
  kSpan = 0,     // Work with a duration.
  kInstant = 1,  // An event at startUs.
};

// One trace record. The times are the low 32 bits of the clock, in
// microseconds. They wrap about every 71 minutes, and bn-trace restores the
// full time from the order of the records.
struct TraceRecord {
  std::uint32_t startUs;
  std::uint32_t durationUs;  // 0 for instants.
  std::uint32_t arg;         // Depends on the id, such as a byte count or a page number.
  SpanId id;
  std::uint8_t task;  // The task that recorded it, as TraceSync numbers it.
  TraceKind kind;
};
static_assert(sizeof(TraceRecord) == 16);

// The tracer's interface to the system: a lock, so that only one task at a time
// writes the ring, and a small number for the calling task. Each hardware port
// implements it.
class TraceSync {
 public:
  virtual void Lock() noexcept = 0;
  virtual void Unlock() noexcept = 0;
  virtual std::uint8_t CurrentTask() noexcept = 0;

 protected:
  ~TraceSync() = default;  // Never destroyed through the interface.
};

// The ring buffer of trace records. Any task may record, and one task removes
// the records (Drain()). Every access to the ring holds the lock of the
// TraceSync. The caller provides the storage, which must outlast the tracer.
// Its size sets how many records the ring holds.
class Tracer {
 public:
  Tracer(std::span<TraceRecord> storage, Clock& clock, TraceSync& sync) noexcept;

  Tracer(const Tracer&) = delete;
  Tracer& operator=(const Tracer&) = delete;
  ~Tracer() = default;

  // Returns the current time as records store it.
  std::uint32_t Now() noexcept { return static_cast<std::uint32_t>(clock_.NowUs()); }

  // Records a span from `startUs` (Now() at its start) to now.
  void RecordSpan(SpanId id, std::uint32_t startUs, std::uint32_t arg) noexcept;

  // Records an event at the current time.
  void RecordInstant(SpanId id, std::uint32_t arg) noexcept;

  // Moves the oldest unread records into `out`, the oldest first, and returns
  // their number. It copies while it holds the lock, so keep `out` small on a
  // device.
  [[nodiscard]] std::size_t Drain(std::span<TraceRecord> out) noexcept;

  // Copies the newest records into `out`, the oldest of them first, and returns
  // their number. It does not mark them as read.
  [[nodiscard]] std::size_t CopyLatest(std::span<TraceRecord> out) noexcept;

  // Like CopyLatest(), but without the lock, for a crash handler. Everything
  // else has stopped then, and the code that crashed may hold the lock.
  [[nodiscard]] std::size_t CopyLatestUnlocked(std::span<TraceRecord> out) const noexcept;

  std::size_t Capacity() const noexcept { return storage_.size(); }
  // Returns the number of records written so far.
  std::uint32_t WrittenCount() noexcept;
  // Returns the number of records overwritten before Drain() removed them.
  std::uint32_t DroppedCount() noexcept;

 private:
  void Write(const TraceRecord& record) noexcept;

  std::span<TraceRecord> storage_;
  Clock& clock_;
  TraceSync& sync_;
  std::size_t head_ = 0;    // The slot for the next record.
  std::size_t held_ = 0;    // The number of records in the ring.
  std::size_t unread_ = 0;  // The number of records not drained yet, which are the newest.
  std::uint32_t written_ = 0;
  std::uint32_t dropped_ = 0;
};

// The tracer that the macros record into. While it is null, the macros do
// nothing. Set it once at the start, before other tasks run.
void SetActiveTracer(Tracer* tracer) noexcept;
Tracer* ActiveTracer() noexcept;

// Records a span for the lifetime of this object. The macros below use it.
class ScopedSpan {
 public:
  explicit ScopedSpan(SpanId id, std::uint32_t arg = 0) noexcept
      : tracer_(ActiveTracer()), startUs_(tracer_ != nullptr ? tracer_->Now() : 0), arg_(arg), id_(id) {}

  ~ScopedSpan() {
    if (tracer_ != nullptr) {
      tracer_->RecordSpan(id_, startUs_, arg_);
    }
  }

  ScopedSpan(const ScopedSpan&) = delete;
  ScopedSpan& operator=(const ScopedSpan&) = delete;

 private:
  Tracer* tracer_;
  std::uint32_t startUs_;
  std::uint32_t arg_;
  SpanId id_;
};

// Records an instant if there is an active tracer.
inline void TraceInstant(SpanId id, std::uint32_t arg = 0) noexcept {
  if (Tracer* tracer = ActiveTracer()) {
    tracer->RecordInstant(id, arg);
  }
}

// Returns the start time for a span that ends in different code, such as work
// that a task begins and an interrupt handler completes. Pass it to
// TraceSpanSince() at the end of the work.
inline std::uint32_t TraceNow() noexcept {
  Tracer* tracer = ActiveTracer();
  return tracer != nullptr ? tracer->Now() : 0;
}

inline void TraceSpanSince(SpanId id, std::uint32_t startUs, std::uint32_t arg = 0) noexcept {
  if (Tracer* tracer = ActiveTracer()) {
    tracer->RecordSpan(id, startUs, arg);
  }
}

}  // namespace bn::core

#define BN_TRACE_CONCAT_INNER(a, b) a##b
#define BN_TRACE_CONCAT(a, b) BN_TRACE_CONCAT_INNER(a, b)
#define BN_TRACE_SCOPE_IMPL(id, arg) const ::bn::core::ScopedSpan BN_TRACE_CONCAT(bnTraceSpan, __LINE__)((id), (arg))
// A macro that is compiled out becomes a lambda that is never called. Its
// arguments still count as used, so a variable that exists only for the trace
// causes no warning.
#define BN_TRACE_IGNORE(id) static_cast<void>([&] { static_cast<void>(id); })
#define BN_TRACE_IGNORE_ARG(id, arg) \
  static_cast<void>([&] {            \
    static_cast<void>(id);           \
    static_cast<void>(arg);          \
  })

// Macros for spans and instants:
//
// - SCOPE records a span to the end of the enclosing scope.
// - TOP_SCOPE does the same for one of the few spans that outline an
//   interaction, such as laying out a page or refreshing the panel.
// - INSTANT records a moment.
// - SPAN_SINCE and TOP_SPAN_SINCE end a span that began at a time from
//   BN_TRACE_NOW(), possibly elsewhere. Use them for work done in steps, which
//   has no single scope.
//
// The _ARG forms add a number that is known at the start, such as a size or an
// index. A macro that is compiled out does not evaluate its arguments.
#if BN_TRACE_LEVEL >= 1
#define BN_TRACE_TOP_SCOPE(id) BN_TRACE_SCOPE_IMPL(id, 0)
#define BN_TRACE_TOP_SCOPE_ARG(id, arg) BN_TRACE_SCOPE_IMPL(id, arg)
#define BN_TRACE_INSTANT(id, arg) ::bn::core::TraceInstant((id), (arg))
#define BN_TRACE_NOW() ::bn::core::TraceNow()
#define BN_TRACE_TOP_SPAN_SINCE(id, startUs, arg) ::bn::core::TraceSpanSince((id), (startUs), (arg))
#else
#define BN_TRACE_TOP_SCOPE(id) BN_TRACE_IGNORE(id)
#define BN_TRACE_TOP_SCOPE_ARG(id, arg) BN_TRACE_IGNORE_ARG(id, arg)
#define BN_TRACE_INSTANT(id, arg) BN_TRACE_IGNORE_ARG(id, arg)
#define BN_TRACE_NOW() (std::uint32_t{0})
#define BN_TRACE_TOP_SPAN_SINCE(id, startUs, arg) \
  static_cast<void>([&] {                         \
    static_cast<void>(id);                        \
    static_cast<void>(startUs);                   \
    static_cast<void>(arg);                       \
  })
#endif

#if BN_TRACE_LEVEL >= 2
#define BN_TRACE_SCOPE(id) BN_TRACE_SCOPE_IMPL(id, 0)
#define BN_TRACE_SCOPE_ARG(id, arg) BN_TRACE_SCOPE_IMPL(id, arg)
#define BN_TRACE_SPAN_SINCE(id, startUs, arg) ::bn::core::TraceSpanSince((id), (startUs), (arg))
#else
#define BN_TRACE_SCOPE(id) BN_TRACE_IGNORE(id)
#define BN_TRACE_SCOPE_ARG(id, arg) BN_TRACE_IGNORE_ARG(id, arg)
#define BN_TRACE_SPAN_SINCE(id, startUs, arg) \
  static_cast<void>([&] {                     \
    static_cast<void>(id);                    \
    static_cast<void>(startUs);               \
    static_cast<void>(arg);                   \
  })
#endif

// Spans for frequent work within one turn of the loop.
#if BN_TRACE_LEVEL >= 3
#define BN_TRACE_PROFILE_SCOPE(id) BN_TRACE_SCOPE_IMPL(id, 0)
#define BN_TRACE_PROFILE_SCOPE_ARG(id, arg) BN_TRACE_SCOPE_IMPL(id, arg)
#else
#define BN_TRACE_PROFILE_SCOPE(id) BN_TRACE_IGNORE(id)
#define BN_TRACE_PROFILE_SCOPE_ARG(id, arg) BN_TRACE_IGNORE_ARG(id, arg)
#endif
