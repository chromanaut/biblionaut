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

// The diagnostic stream: trace records, log text, metrics, and crash reports,
// sent as frames (core/frame.h) to a ByteSink such as the USB serial port.
// docs/diagnostics.md describes the stream and bn-trace, which decodes it.
//
// No call waits for the sink. If the sink has no room, trace records stay in
// the tracer's ring until a later Pump(). The stream drops a line of log text
// or metrics, and counts it as lost.

namespace bn::core {

// The version of the frames' layouts. Raise it when you change the layout of a
// frame. Do not raise it for a new type of frame, because a decoder skips types
// that it does not know.
//   1  the first version
//   2  text and metrics frames start with the time at which they were sent
//   3  the hello has the reason for the start after the version byte
inline constexpr std::uint8_t kStreamProtocolVersion = 3;

// The most trace records in one frame.
inline constexpr std::size_t kMaxRecordsPerFrame = 16;
// The size of a record in a frame: start, duration, argument, id, task, and
// kind.
inline constexpr std::size_t kWireRecordSize = 16;
// The most bytes of log or metrics text in one frame. Longer log text is
// truncated.
inline constexpr std::size_t kMaxTextLength = 192;
// The most bytes of a crash report in one frame.
inline constexpr std::size_t kCrashPieceSize = 160;

// Sends one line of log text to `sink` as a frame with the time `timeUs`. This
// is for code that has the sink but no TraceStream, such as a driver's task.
// Any task may call it if the sink writes each frame whole. Returns false if
// the sink had no room. No TraceStream counts that line as lost.
bool SendTextLine(ByteSink& sink, std::uint32_t timeUs, std::string_view text) noexcept;

class TraceStream {
 public:
  TraceStream(Tracer& tracer, ByteSink& sink) noexcept : tracer_(tracer), sink_(sink) {}

  TraceStream(const TraceStream&) = delete;
  TraceStream& operator=(const TraceStream&) = delete;
  ~TraceStream() = default;

  // Sends the hello, which begins the stream: the protocol version, why the
  // device started, and the firmware version. Returns false if the sink had no
  // room.
  bool SendHello(std::string_view version, StartCause cause = StartCause::kUnknown) noexcept;

  // Sends one line of log text with the current time. Any task may call it if
  // the sink writes each frame whole. Returns false if the sink had no room.
  bool SendText(std::string_view text) noexcept;

  // Sends every counter and gauge of `registry`, in as many frames as they
  // need, all with the same time. Returns false if any frame was lost.
  bool SendMetrics(const MetricRegistry& registry) noexcept;

  // Sends the next piece of the encoding of `report`, from `offset` on, and
  // returns its size. Add the result to `offset`, and call this again until
  // `offset` is EncodedCrashReportSize(report). Returns 0 if the sink had no
  // room, which does not count as a lost frame, so try again later. Also
  // returns 0 if `offset` is at the end.
  std::size_t SendCrashPiece(const CrashReport& report, std::size_t offset) noexcept;

  // Moves trace records from the tracer to the sink, the oldest first, until
  // the tracer is empty, the sink is full, or the call reaches its limit of
  // frames. Returns the number of records sent. Call this from one task only.
  std::size_t Pump() noexcept;

  // Returns the number of hello, text, and metrics frames lost because the sink
  // had no room.
  std::uint32_t LostFrames() const noexcept { return lostFrames_.load(std::memory_order_relaxed); }

 private:
  bool SendTextFrame(FrameType type, std::uint32_t timeUs, std::string_view text) noexcept;
  bool SendFrame(FrameWriter& writer) noexcept;
  void EncodePendingTraceFrame(std::size_t count) noexcept;

  Tracer& tracer_;
  ByteSink& sink_;
  std::atomic<std::uint32_t> lostFrames_{0};

  // The trace frame to send next. It stays here while the sink is full, so that
  // the records already removed from the tracer are not lost.
  std::array<TraceRecord, kMaxRecordsPerFrame> batch_{};
  std::array<std::uint8_t, MaxEncodedFrameSize(4 + (kMaxRecordsPerFrame * kWireRecordSize))> pending_{};
  std::size_t pendingSize_ = 0;
  std::size_t pendingRecords_ = 0;
};

}  // namespace bn::core
