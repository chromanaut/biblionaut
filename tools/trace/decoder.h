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

// Turns the bytes of a diagnostic stream (core/frame.h, core/trace_stream.h)
// back into events with full-width times.

namespace bn::trace_tool {

// The protocol version this tool understands (core::kStreamProtocolVersion),
// and the oldest it still reads: before version 3, a hello did not report why
// the device started, and everything else was the same.
inline constexpr std::uint8_t kSupportedProtocol = 3;
inline constexpr std::uint8_t kOldestProtocol = 2;

enum class EventKind : std::uint8_t {
  kHello,    // The device started a stream: `text` is its version, `arg` the protocol version.
  kSpan,     // A trace span.
  kInstant,  // A trace instant.
  kText,     // A log line sent as a frame.
  kMetrics,  // The counters-and-gauges line.
  kRawText,  // A line of plain text that was not in a frame (boot messages, a crash dump).
  kDropped,  // Trace records were lost on the device before this point; `arg` is how many.
  kCrash,    // The report of a crash that ended an earlier run: `crash`.
};

struct Event {
  EventKind kind = EventKind::kRawText;
  int boot = 0;                  // Which run of the device this belongs to; 0 before any hello.
  std::uint64_t timeUs = 0;      // Device time since boot. For a span, when it started.
  std::uint64_t durationUs = 0;  // Spans only.
  core::SpanId id{};             // Spans and instants.
  std::uint8_t task = 0;         // Spans and instants.
  std::uint32_t arg = 0;
  std::string text;
  core::StartCause cause = core::StartCause::kUnknown;  // Hellos only: why the device started.
  std::shared_ptr<const core::CrashReport> crash;       // Crash reports only.
};

struct DecoderStats {
  std::size_t bytes = 0;
  std::size_t frames = 0;
  std::size_t records = 0;
  std::size_t droppedRecords = 0;  // Lost on the device (its ring was full).
  std::size_t rawTextLines = 0;
  std::size_t unsupportedFrames = 0;  // Unknown frame type, malformed payload, or wrong protocol.
  std::size_t crashReports = 0;
  std::size_t damagedCrashReports = 0;  // Pieces were missing, or the whole report failed its check.
  int boots = 0;
};

class StreamDecoder {
 public:
  // Accepts the next bytes of the stream, in any size of pieces.
  void Feed(std::span<const std::uint8_t> bytes);

  // Call at the end of the stream: decodes whatever is still buffered.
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
  bool seenZero_ = false;            // Whether any frame delimiter has been seen yet.
  bool pieceIsText_ = false;         // The current piece is too long to be a frame.
  std::vector<Event> events_;
  DecoderStats stats_;

  // The current boot's clock: device times are 32 bits and wrap, so each is
  // placed relative to the latest time seen.
  int boot_ = 0;
  bool protocolSupported_ = true;
  bool haveTime_ = false;
  std::uint32_t lastTime32_ = 0;
  std::uint64_t lastTime64_ = 0;
  std::uint32_t lastDropped_ = 0;

  // A crash report arrives in pieces; these are the bytes received so far.
  std::vector<std::uint8_t> crashBytes_;
  std::size_t crashTotal_ = 0;  // Size of the whole report; 0 when none is in progress.
};

// Makes text safe to print and to put in JSON: valid UTF-8 passes through,
// and control characters and stray bytes become \xNN.
std::string SanitizeText(std::span<const std::uint8_t> bytes);

// After the tool restarts a device, the first things to arrive are left over
// from before the restart: whatever the device had buffered, possibly ending
// in a frame cut in half. This holds events back until the restarted device
// announces itself.
//
// The announcement that can be trusted is the first line that the boot ROM
// prints, since only a restart produces it. A hello cannot be trusted: a
// device that last started with nothing reading it still has that run's
// hello in its buffer. So from a hello on, the filter holds events until it
// knows which kind of hello it was. If the ROM's line follows, the events
// were left over, and the filter drops them. If the tool gives up waiting
// (a ROM that prints nothing), the tool shows them.
class BootFilter {
 public:
  // Takes the next event and appends to `shown` the events to show now, in
  // order: none while still waiting, otherwise this one. Boots that were
  // dropped are not counted: the restarted device's first hello is boot 1.
  void Push(Event event, std::vector<Event>& shown);

  // Stops waiting. Returns the events that were being held, to be shown;
  // every later event is passed straight through.
  std::vector<Event> GiveUp();

  bool Waiting() const noexcept { return waiting_; }
  // Events dropped as left over.
  std::size_t Skipped() const noexcept { return skipped_; }
  // Hellos among them: runs of the device that are not shown.
  int SkippedBoots() const noexcept { return skippedBoots_; }

 private:
  bool waiting_ = true;
  std::vector<Event> held_;  // From a hello on, while waiting.
  std::size_t skipped_ = 0;
  int skippedBoots_ = 0;
};

}  // namespace bn::trace_tool
