#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/byte_sink.h"
#include "core/crash.h"
#include "core/frame.h"
#include "core/metrics.h"
#include "core/start.h"
#include "core/trace.h"

// The diagnostic stream: trace records, log text and metrics, sent as frames
// (core/frame.h) to a ByteSink such as the USB serial port.
//
// Nothing here waits. If the sink has no room, trace records stay in the
// tracer's ring until a later Pump(), and a log line or metrics line is
// dropped and counted.

namespace bn::core {

// Bumped whenever a frame's layout changes. A new type of frame does not
// change it: a reader skips types it does not know.
//   1  first version
//   2  text and metrics frames start with the time they were sent
//   3  the hello records why the device started, after the version byte
inline constexpr std::uint8_t kStreamProtocolVersion = 3;

// Trace records carried by one frame.
inline constexpr std::size_t kMaxRecordsPerFrame = 16;
// Size of one record on the wire: start, duration, argument, id, task, kind.
inline constexpr std::size_t kWireRecordSize = 16;
// Longest log or metrics text one frame carries; longer text is cut.
inline constexpr std::size_t kMaxTextLength = 192;
// Bytes of a crash report one frame carries.
inline constexpr std::size_t kCrashPieceSize = 160;

// Sends one line of log text to `sink` as a frame stamped `timeUs`, for code
// that has the sink and not the TraceStream over it, such as a driver's task.
// Safe to call from any task if the sink takes each write whole. Returns false
// if the sink had no room; no TraceStream counts that line as lost.
bool SendTextLine(ByteSink& sink, std::uint32_t timeUs, std::string_view text) noexcept;

class TraceStream {
 public:
  TraceStream(Tracer& tracer, ByteSink& sink) noexcept : tracer_(tracer), sink_(sink) {}

  TraceStream(const TraceStream&) = delete;
  TraceStream& operator=(const TraceStream&) = delete;
  ~TraceStream() = default;

  // Announces the stream: protocol version, why the device started, and
  // the firmware version text. Returns false if the sink had no room.
  bool SendHello(std::string_view version, StartCause cause = StartCause::kUnknown) noexcept;

  // Sends one line of log text, stamped with the current time. Safe to call
  // from any task.
  bool SendText(std::string_view text) noexcept;

  // Sends every counter and gauge of `registry`: as one line if they fit in
  // a frame, otherwise as several, all stamped with the same time. Returns
  // false if any of the frames was lost.
  bool SendMetrics(const MetricRegistry& registry) noexcept;

  // Sends the piece of `report` that starts at `offset` of its encoded form
  // and returns how many bytes of it went out: 0 if the sink had no room
  // (try again later; this is not counted as a lost frame) or if `offset` is
  // at the end. Call with the offset advanced by the result until it reaches
  // EncodedCrashReportSize(report).
  std::size_t SendCrashPiece(const CrashReport& report, std::size_t offset) noexcept;

  // Moves trace records from the tracer to the sink, oldest first, until the
  // tracer is empty, the sink is full, or a per-call limit is reached.
  // Returns how many records were sent. Call from one task only.
  std::size_t Pump() noexcept;

  // Hello, text and metrics frames lost because the sink had no room.
  std::uint32_t LostFrames() const noexcept { return lostFrames_.load(std::memory_order_relaxed); }

 private:
  bool SendTextFrame(FrameType type, std::uint32_t timeUs, std::string_view text) noexcept;
  bool SendFrame(FrameWriter& writer) noexcept;
  void EncodePendingTraceFrame(std::size_t count) noexcept;

  Tracer& tracer_;
  ByteSink& sink_;
  std::atomic<std::uint32_t> lostFrames_{0};

  // The trace frame being sent. It is kept across calls when the sink is
  // full, so records taken out of the tracer are never lost.
  std::array<TraceRecord, kMaxRecordsPerFrame> batch_{};
  std::array<std::uint8_t, MaxEncodedFrameSize(4 + (kMaxRecordsPerFrame * kWireRecordSize))> pending_{};
  std::size_t pendingSize_ = 0;
  std::size_t pendingRecords_ = 0;
};

}  // namespace bn::core
