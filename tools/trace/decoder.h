#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "core/crash.h"
#include "core/start.h"
#include "core/trace.h"

// Decodes the bytes of a diagnostic stream (core/frame.h, core/trace_stream.h)
// into events with 64-bit times. docs/diagnostics.md describes the tool.

namespace bn::trace_tool {

// The newest and the oldest protocol versions that this tool reads
// (core::kStreamProtocolVersion). In version 2, a hello does not report why the
// device started. Everything else is the same.
inline constexpr std::uint8_t kSupportedProtocol = 3;
inline constexpr std::uint8_t kOldestProtocol = 2;

enum class EventKind : std::uint8_t {
  kHello,    // The start of a run: `text` is the firmware version, and `arg` the protocol version.
  kSpan,     // A trace span.
  kInstant,  // A trace instant.
  kText,     // A log line sent as a frame.
  kMetrics,  // The counters-and-gauges line.
  kRawText,  // A line of plain text outside a frame, such as a boot message or a crash dump.
  kDropped,  // The device lost `arg` trace records before this point.
  kCrash,    // The report `crash` of a crash that ended an earlier run.
};

struct Event {
  EventKind kind = EventKind::kRawText;
  int boot = 0;                  // The run of the device, counted from 1; 0 before the first hello.
  std::uint64_t timeUs = 0;      // The time since the device's start; for a span, when the span started.
  std::uint64_t durationUs = 0;  // Spans only.
  core::SpanId id{};             // Spans and instants.
  std::uint8_t task = 0;         // Spans and instants.
  std::uint32_t arg = 0;
  std::string text;
  core::StartCause cause = core::StartCause::kUnknown;  // For a hello: why the device started.
  std::shared_ptr<const core::CrashReport> crash;       // For a crash report.
};

struct DecoderStats {
  std::size_t bytes = 0;
  std::size_t frames = 0;
  std::size_t records = 0;
  std::size_t droppedRecords = 0;  // Lost on the device, because its trace ring was full.
  std::size_t rawTextLines = 0;
  std::size_t unsupportedFrames = 0;  // Frames with an unknown type, a malformed payload, or an unsupported protocol.
  std::size_t crashReports = 0;
  std::size_t damagedCrashReports = 0;  // Reports with missing pieces or a wrong checksum.
  int boots = 0;
};

class StreamDecoder {
 public:
  // Decodes the next bytes of the stream. The pieces may have any size.
  void Feed(std::span<const std::uint8_t> bytes);

  // Decodes the bytes that are still buffered. Call this at the end of the
  // stream.
  void Finish();

  // Returns the events decoded since the last call.
  std::vector<Event> TakeEvents();

  const DecoderStats& Stats() const noexcept { return stats_; }

 private:
  void EndPiece();
  void EmitRawText(std::span<const std::uint8_t> bytes, bool complete);
  void HandleFrame(std::uint8_t type, std::span<const std::uint8_t> payload);
  void HandleTrace(std::span<const std::uint8_t> payload);
  void HandleCrashPiece(std::span<const std::uint8_t> payload);
  void AbandonCrashReport();
  std::uint64_t Unwrap(std::uint32_t timeUs);

  std::vector<std::uint8_t> piece_;  // Bytes since the last zero.
  std::string rawLine_;              // An unfinished line of plain text.
  bool seenZero_ = false;            // Whether the stream has had a frame delimiter.
  bool pieceIsText_ = false;         // Whether the current piece is too long to be a frame.
  std::vector<Event> events_;
  DecoderStats stats_;

  // The current boot's clock. The device's times have 32 bits and wrap, so the
  // decoder computes each relative to the latest time.
  int boot_ = 0;
  bool protocolSupported_ = true;
  bool haveTime_ = false;
  std::uint32_t lastTime32_ = 0;
  std::uint64_t lastTime64_ = 0;
  std::uint32_t lastDropped_ = 0;

  // The bytes of a crash report received so far.
  std::vector<std::uint8_t> crashBytes_;
  std::size_t crashTotal_ = 0;  // The size of the whole report, or 0 if none is in progress.
};

// Returns `bytes` as text that is safe to print and to put in JSON. Valid UTF-8
// stays as it is, and control characters and invalid bytes become \xNN.
std::string SanitizeText(std::span<const std::uint8_t> bytes);

// Drops what a device had buffered before the tool restarted it. Those bytes
// arrive first, and can end in a frame that the restart cut in half.
//
// The filter waits for the first line that the boot ROM prints, which only a
// restart produces. A hello does not prove a restart: if no program read the
// stream of an earlier run, the device still has that run's hello in its
// buffer. The filter therefore holds every event from a hello on, and drops
// them when the ROM's line arrives. If that line never arrives, as from a ROM
// that prints nothing, the tool calls GiveUp() and shows the held events.
class BootFilter {
 public:
  // Processes the next event. Appends it to `shown` once the filter has stopped
  // waiting, and otherwise holds it or drops it. Dropped boots do not count, so
  // the first hello after the restart is boot 1.
  void Push(Event event, std::vector<Event>& shown);

  // Stops waiting, and returns the held events for the tool to show. Push()
  // then appends every later event to `shown`.
  std::vector<Event> GiveUp();

  bool Waiting() const noexcept { return waiting_; }
  // Returns the number of dropped events.
  std::size_t Skipped() const noexcept { return skipped_; }
  // Returns the number of hellos among the dropped events.
  int SkippedBoots() const noexcept { return skippedBoots_; }

 private:
  bool waiting_ = true;
  std::vector<Event> held_;  // The events from a hello on, while the filter waits.
  std::size_t skipped_ = 0;
  int skippedBoots_ = 0;
};

}  // namespace bn::trace_tool
