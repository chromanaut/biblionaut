#include "core/trace_stream.h"

#include <utility>

#include "core/text.h"

namespace bn::core {

namespace {

// The most frames that one Pump() call sends, so that a long backlog does not
// delay the caller.
constexpr int kMaxFramesPerPump = 4;

using TextFrameBuffer = std::array<std::uint8_t, MaxEncodedFrameSize(4 + kMaxTextLength)>;

// Writes a frame of text or metrics into `buffer`: the time, and then `text`,
// truncated to kMaxTextLength.
FrameWriter TextFrame(FrameType type, std::uint32_t timeUs, std::string_view text, TextFrameBuffer& buffer) noexcept {
  // substr() can throw, so a call to it would link the C++ library's exception
  // support into the firmware.
  if (text.size() > kMaxTextLength) {
    text.remove_suffix(text.size() - kMaxTextLength);
  }
  FrameWriter writer(type, buffer);
  writer.PutU32(timeUs);
  writer.Put(BytesOf(text));
  return writer;
}

}  // namespace

bool SendTextLine(ByteSink& sink, std::uint32_t timeUs, std::string_view text) noexcept {
  TextFrameBuffer buffer{};
  FrameWriter writer = TextFrame(FrameType::kText, timeUs, text, buffer);
  const std::span<const std::uint8_t> frame = writer.Finish();
  return !frame.empty() && sink.Write(frame);
}

bool TraceStream::SendFrame(FrameWriter& writer) noexcept {
  const std::span<const std::uint8_t> frame = writer.Finish();
  if (frame.empty() || !sink_.Write(frame)) {
    lostFrames_.fetch_add(1, std::memory_order_relaxed);
    return false;
  }
  return true;
}

bool TraceStream::SendTextFrame(FrameType type, std::uint32_t timeUs, std::string_view text) noexcept {
  TextFrameBuffer buffer{};
  FrameWriter writer = TextFrame(type, timeUs, text, buffer);
  return SendFrame(writer);
}

bool TraceStream::SendHello(std::string_view version, StartCause cause) noexcept {
  if (version.size() > kMaxTextLength) {
    version.remove_suffix(version.size() - kMaxTextLength);
  }
  std::array<std::uint8_t, MaxEncodedFrameSize(2 + kMaxTextLength)> buffer{};
  FrameWriter writer(FrameType::kHello, buffer);
  writer.Put(kStreamProtocolVersion);
  writer.Put(std::to_underlying(cause));
  writer.Put(BytesOf(version));
  return SendFrame(writer);
}

bool TraceStream::SendText(std::string_view text) noexcept {
  return SendTextFrame(FrameType::kText, tracer_.Now(), text);
}

bool TraceStream::SendMetrics(const MetricRegistry& registry) noexcept {
  const std::size_t total = registry.CounterCount() + registry.GaugeCount();
  const std::uint32_t now = tracer_.Now();
  bool allSent = true;
  std::size_t first = 0;
  do {
    std::array<char, kMaxTextLength + 1> line{};
    const MetricRegistry::Formatted formatted = registry.FormatItems(line, first);
    allSent = SendTextFrame(FrameType::kMetrics, now, std::string_view(line.data(), formatted.length)) && allSent;
    // Skip a metric that is too long for any frame, so that the rest are still
    // sent.
    first += formatted.count > 0 ? formatted.count : 1;
  } while (first < total);
  return allSent;
}

std::size_t TraceStream::SendCrashPiece(const CrashReport& report, std::size_t offset) noexcept {
  std::array<std::uint8_t, kCrashPieceSize> piece{};
  const std::size_t size = EncodeCrashReport(report, offset, piece);
  if (size == 0) {
    return 0;
  }
  std::array<std::uint8_t, MaxEncodedFrameSize(4 + kCrashPieceSize)> buffer{};
  FrameWriter writer(FrameType::kCrash, buffer);
  writer.PutU16(static_cast<std::uint16_t>(offset));
  writer.PutU16(static_cast<std::uint16_t>(EncodedCrashReportSize(report)));
  writer.Put(std::span(piece).first(size));
  const std::span<const std::uint8_t> frame = writer.Finish();
  return !frame.empty() && sink_.Write(frame) ? size : 0;
}

void TraceStream::EncodePendingTraceFrame(std::size_t count) noexcept {
  FrameWriter writer(FrameType::kTrace, pending_);
  // From this count, the decoder learns how many records were lost before this
  // frame.
  writer.PutU32(tracer_.DroppedCount());
  for (const TraceRecord& record : std::span(batch_).first(count)) {
    writer.PutU32(record.startUs);
    writer.PutU32(record.durationUs);
    writer.PutU32(record.arg);
    writer.PutU16(std::to_underlying(record.id));
    writer.Put(record.task);
    writer.Put(std::to_underlying(record.kind));
  }
  pendingSize_ = writer.Finish().size();
  pendingRecords_ = count;
}

std::size_t TraceStream::Pump() noexcept {
  std::size_t sent = 0;
  for (int frames = 0; frames < kMaxFramesPerPump; ++frames) {
    if (pendingSize_ == 0) {
      const std::size_t count = tracer_.Drain(batch_);
      if (count == 0) {
        break;
      }
      EncodePendingTraceFrame(count);
    }
    if (!sink_.Write(std::span(pending_).first(pendingSize_))) {
      break;  // Keep the frame for the next call.
    }
    sent += pendingRecords_;
    pendingSize_ = 0;
    pendingRecords_ = 0;
  }
  return sent;
}

}  // namespace bn::core
