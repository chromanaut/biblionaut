#include "trace/decoder.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <string_view>
#include <utility>

#include "core/endian.h"
#include "core/frame.h"
#include "core/text.h"
#include "core/trace_stream.h"
#include "core/utf8.h"

namespace bn::trace_tool {

namespace {

// The most bytes between two delimiters that can be a frame. The largest frame
// is a full trace frame.
constexpr std::size_t kMaxFramePiece =
    core::MaxEncodedFrameSize(4 + (core::kMaxRecordsPerFrame * core::kWireRecordSize)) + 64;

constexpr std::size_t kTimeSize = 4;

void AppendEscaped(std::string& out, std::uint8_t byte) {
  std::array<char, 8> buffer{};
  std::snprintf(buffer.data(), buffer.size(), "\\x%02X", static_cast<unsigned>(byte));
  out += buffer.data();
}

}  // namespace

std::string SanitizeText(std::span<const std::uint8_t> bytes) {
  std::string out;
  out.reserve(bytes.size());
  std::size_t i = 0;
  while (i < bytes.size()) {
    const std::uint8_t byte = bytes[i];
    if (byte == '\t' || (byte >= 0x20 && byte <= 0x7E)) {
      out += static_cast<char>(byte);
      ++i;
      continue;
    }
    if (byte >= 0x80) {
      const core::Character character = core::CharacterAt(core::TextOf(bytes), i);
      if (character.good) {
        out.append(core::TextOf(bytes.subspan(i, character.bytes)));
        i += character.bytes;
        continue;
      }
    }
    // A control character, or a byte that is not part of valid UTF-8.
    AppendEscaped(out, byte);
    ++i;
  }
  return out;
}

void BootFilter::Push(Event event, std::vector<Event>& shown) {
  if (!waiting_) {
    event.boot = std::max(0, event.boot - skippedBoots_);
    shown.push_back(std::move(event));
    return;
  }

  // The ROM's first line. The bytes before it can end in a frame that the
  // restart cut short, without a line ending, so the banner may be in the
  // middle of a line.
  constexpr std::string_view kRomBanner = "ESP-ROM:";
  const std::size_t banner = event.kind == EventKind::kRawText ? event.text.find(kRomBanner) : std::string::npos;
  if (banner != std::string::npos) {
    // The device buffered everything so far before the restart, including the
    // held run.
    for (const Event& held : held_) {
      skippedBoots_ += held.kind == EventKind::kHello ? 1 : 0;
    }
    skipped_ += held_.size();
    held_.clear();
    waiting_ = false;
    event.text.erase(0, banner);
    event.boot = std::max(0, event.boot - skippedBoots_);
    shown.push_back(std::move(event));
    return;
  }

  if (event.kind == EventKind::kHello || !held_.empty()) {
    held_.push_back(std::move(event));
  } else {
    ++skipped_;
  }
}

std::vector<Event> BootFilter::GiveUp() {
  waiting_ = false;
  return std::exchange(held_, {});
}

void StreamDecoder::Feed(std::span<const std::uint8_t> bytes) {
  stats_.bytes += bytes.size();
  for (const std::uint8_t byte : bytes) {
    if (byte == 0) {
      EndPiece();
      seenZero_ = true;
      continue;
    }
    piece_.push_back(byte);
    // Bytes before the first delimiter are not a frame. A piece that is longer
    // than the longest frame is not a frame either. Treat both as plain text,
    // and emit each line when it is complete.
    if (piece_.size() > kMaxFramePiece) {
      pieceIsText_ = true;
    }
    if ((pieceIsText_ || !seenZero_) && byte == '\n') {
      EmitRawText(piece_, false);
      piece_.clear();
    }
  }
}

void StreamDecoder::Finish() {
  // The remaining bytes have no closing delimiter, so they are not a frame.
  EmitRawText(piece_, true);
  piece_.clear();
}

std::vector<Event> StreamDecoder::TakeEvents() { return std::exchange(events_, {}); }

void StreamDecoder::EndPiece() {
  const bool plainText = pieceIsText_ || !seenZero_;
  pieceIsText_ = false;
  if (!plainText && !piece_.empty()) {
    std::vector<std::uint8_t> scratch(piece_.size());
    if (const std::optional<core::Frame> frame = core::DecodeFrame(piece_, scratch)) {
      HandleFrame(std::to_underlying(frame->type), frame->payload);
      piece_.clear();
      return;
    }
  }
  EmitRawText(piece_, true);
  piece_.clear();
}

void StreamDecoder::EmitRawText(std::span<const std::uint8_t> bytes, bool complete) {
  const auto emitLine = [this] {
    if (!rawLine_.empty() && rawLine_.back() == '\r') {
      rawLine_.pop_back();
    }
    Event event;
    event.kind = EventKind::kRawText;
    event.boot = boot_;
    event.timeUs = lastTime64_;
    event.text = SanitizeText({reinterpret_cast<const std::uint8_t*>(rawLine_.data()), rawLine_.size()});
    events_.push_back(std::move(event));
    ++stats_.rawTextLines;
    rawLine_.clear();
  };

  for (const std::uint8_t byte : bytes) {
    if (byte == '\n') {
      emitLine();
    } else {
      rawLine_ += static_cast<char>(byte);
    }
  }
  if (complete && !rawLine_.empty()) {
    emitLine();
  }
}

std::uint64_t StreamDecoder::Unwrap(std::uint32_t timeUs) {
  if (!haveTime_) {
    haveTime_ = true;
    lastTime32_ = timeUs;
    lastTime64_ = timeUs;
    return lastTime64_;
  }
  // The signed difference from the latest time is correct if the two times are
  // less than about 35 minutes apart.
  const auto delta = static_cast<std::int32_t>(timeUs - lastTime32_);
  if (delta >= 0) {
    lastTime64_ += static_cast<std::uint64_t>(delta);
    lastTime32_ = timeUs;
    return lastTime64_;
  }
  const auto back = static_cast<std::uint64_t>(-static_cast<std::int64_t>(delta));
  return back > lastTime64_ ? 0 : lastTime64_ - back;
}

void StreamDecoder::HandleFrame(std::uint8_t type, std::span<const std::uint8_t> payload) {
  ++stats_.frames;
  const auto frameType = static_cast<core::FrameType>(type);

  if (frameType == core::FrameType::kHello) {
    if (payload.empty()) {
      ++stats_.unsupportedFrames;
      return;
    }
    // The device has restarted, which also restarted its clock.
    ++boot_;
    stats_.boots = boot_;
    haveTime_ = false;
    lastTime32_ = 0;
    lastTime64_ = 0;
    lastDropped_ = 0;
    protocolSupported_ = payload[0] >= kOldestProtocol && payload[0] <= kSupportedProtocol;
    AbandonCrashReport();  // The restart interrupted the report. The new run sends it again.

    Event event;
    event.kind = EventKind::kHello;
    event.boot = boot_;
    event.arg = payload[0];
    // From version 3 on, the start cause comes before the text.
    std::span<const std::uint8_t> text = payload.subspan(1);
    if (payload[0] >= 3 && protocolSupported_ && !text.empty()) {
      event.cause = text[0] < core::kStartCauses ? static_cast<core::StartCause>(text[0]) : core::StartCause::kUnknown;
      text = text.subspan(1);
    }
    event.text = SanitizeText(text);
    events_.push_back(std::move(event));
    return;
  }

  if (!protocolSupported_) {
    ++stats_.unsupportedFrames;
    return;
  }

  switch (frameType) {
    case core::FrameType::kTrace:
      HandleTrace(payload);
      return;
    case core::FrameType::kText:
    case core::FrameType::kMetrics: {
      if (payload.size() < kTimeSize) {
        ++stats_.unsupportedFrames;
        return;
      }
      Event event;
      event.kind = frameType == core::FrameType::kText ? EventKind::kText : EventKind::kMetrics;
      event.boot = boot_;
      event.timeUs = Unwrap(core::LoadLe32(payload.first<kTimeSize>()));
      event.text = SanitizeText(payload.subspan(kTimeSize));
      events_.push_back(std::move(event));
      return;
    }
    case core::FrameType::kCrash:
      HandleCrashPiece(payload);
      return;
    case core::FrameType::kHello:
      return;
  }
  ++stats_.unsupportedFrames;
}

void StreamDecoder::AbandonCrashReport() {
  if (crashTotal_ != 0) {
    ++stats_.damagedCrashReports;
  }
  crashBytes_.clear();
  crashTotal_ = 0;
}

void StreamDecoder::HandleCrashPiece(std::span<const std::uint8_t> payload) {
  constexpr std::size_t kHeaderSize = 4;
  if (payload.size() <= kHeaderSize) {
    ++stats_.unsupportedFrames;
    return;
  }
  const std::size_t offset = core::LoadLe16(payload.subspan(0).first<2>());
  const std::size_t total = core::LoadLe16(payload.subspan(2).first<2>());
  const std::span<const std::uint8_t> bytes = payload.subspan(kHeaderSize);

  if (offset == 0) {
    AbandonCrashReport();
    crashTotal_ = total;
  }
  // The pieces arrive in order. If this piece does not continue the report, the
  // stream lost a piece, and the decoder cannot use the rest.
  if (crashTotal_ == 0 || total != crashTotal_ || offset != crashBytes_.size() || offset + bytes.size() > total) {
    AbandonCrashReport();
    return;
  }
  crashBytes_.insert(crashBytes_.end(), bytes.begin(), bytes.end());
  if (crashBytes_.size() < crashTotal_) {
    return;
  }

  auto report = std::make_shared<core::CrashReport>();
  const bool good = core::DecodeCrashReport(crashBytes_, *report);
  crashBytes_.clear();
  crashTotal_ = 0;
  if (!good) {
    ++stats_.damagedCrashReports;
    return;
  }
  ++stats_.crashReports;
  Event event;
  event.kind = EventKind::kCrash;
  event.boot = boot_;
  event.timeUs = lastTime64_;
  event.text = std::string(core::CrashText(report->reason));
  event.crash = std::move(report);
  events_.push_back(std::move(event));
}

void StreamDecoder::HandleTrace(std::span<const std::uint8_t> payload) {
  constexpr std::size_t kHeaderSize = 4;
  if (payload.size() < kHeaderSize || (payload.size() - kHeaderSize) % core::kWireRecordSize != 0) {
    ++stats_.unsupportedFrames;
    return;
  }

  const std::uint32_t dropped = core::LoadLe32(payload.first<kHeaderSize>());
  if (dropped > lastDropped_) {
    Event event;
    event.kind = EventKind::kDropped;
    event.boot = boot_;
    event.timeUs = lastTime64_;
    event.arg = dropped - lastDropped_;
    stats_.droppedRecords += event.arg;
    events_.push_back(std::move(event));
  }
  lastDropped_ = dropped;

  for (std::size_t at = kHeaderSize; at < payload.size(); at += core::kWireRecordSize) {
    const std::span<const std::uint8_t> record = payload.subspan(at, core::kWireRecordSize);
    const std::uint32_t start = core::LoadLe32(record.subspan(0).first<4>());
    const std::uint32_t duration = core::LoadLe32(record.subspan(4).first<4>());

    Event event;
    event.kind = record[15] == std::to_underlying(core::TraceKind::kSpan) ? EventKind::kSpan : EventKind::kInstant;
    event.boot = boot_;
    event.arg = core::LoadLe32(record.subspan(8).first<4>());
    event.id = static_cast<core::SpanId>(core::LoadLe16(record.subspan(12).first<2>()));
    event.task = record[14];
    // The device records a span when it ends, so the records are in the order
    // of their end times. Unwrap the end, and compute the start from it.
    const std::uint64_t end = Unwrap(start + duration);
    event.durationUs = event.kind == EventKind::kSpan ? duration : 0;
    event.timeUs = end >= event.durationUs ? end - event.durationUs : 0;
    events_.push_back(std::move(event));
    ++stats_.records;
  }
}

}  // namespace bn::trace_tool
