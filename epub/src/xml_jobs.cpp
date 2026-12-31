#include "epub/xml_jobs.h"

#include <cstring>
#include <span>

#include "core/inflate.h"
#include "epub/document_sheets.h"
#include "epub/xml_repair.h"

namespace bn::epub {

bool XmlJobs::Batch::Step() noexcept {
  result = parser->CaptureBatch(*memory, events);
  return false;
}

bool XmlJobs::Start(ZipEntryReader& entry, XmlParser& parser) noexcept {
  Stop();
  compressed_ = core::MemoryByteSource({});
  raw_ = !parser.CanCapture(entry) || entry.Remaining() < 8192 ? nullptr : entry.StageInput(compressed_);
  if (!raw_) {
    return false;
  }
  entry_ = &entry;
  job_.parser = &parser;
  end_ = 0;
  eof_ = false;
  return true;
}

void XmlJobs::Stop() noexcept {
  run_.Cancel();
  if (entry_ && !job_.parser->Finished() && job_.parser->Status() == XmlStatus::kOk) {
    job_.parser->Stop();
  }
  delivery_ = {};
  entry_ = nullptr;
  raw_ = nullptr;
}

bool XmlJobs::NeedsInput() const noexcept {
  // A read can finish the entry, in which case the ZIP reader asks for
  // one extra byte to verify its length. Never expose a temporary EOF.
  constexpr auto kPiece = XmlRepairer::kInputBytes;
  constexpr auto kWorst = core::Inflater::MostInputFor(kPiece);
  constexpr auto kFinish = core::Inflater::MostInputFor(1);
  static_assert(kWorst + kFinish + kRefill <= kInput);
  return !eof_ && compressed_.Remaining() < kWorst + (entry_->Remaining() <= kPiece ? kFinish : 0);
}

void XmlJobs::Submit() noexcept {
  // Match the serial parser's batch capacity, including its pause points.
  static_assert(kEvents == DocumentSheets::kStyleBytes);
  job_.memory = &buffers_[filling_];
  filling_ ^= 1U;
  run_.Start();
}

XmlJobs::Next XmlJobs::Prepare() noexcept {
  if (!entry_) {
    return Next::kReplay;
  }
  if (!delivery_.Empty()) {
    return Next::kReady;  // The cascade paused during this batch.
  }
  if (run_.Active()) {
    if (run_.Advance()) {
      return Next::kWaiting;
    }
    if (job_.result == XmlParser::Capture::kReplay) {
      return Next::kReplay;
    }
    delivery_ = job_.events;
    more_ = job_.result == XmlParser::Capture::kMore;
    if (more_ && !NeedsInput()) {
      Submit();
    }
    return Next::kReady;
  }
  if (NeedsInput()) {
    const auto left = compressed_.Remaining();
    if (input_.size() - end_ < kRefill) {
      std::memmove(input_.data(), input_.data() + end_ - left, left);
      end_ = left;
    }
    const auto n = raw_->Read(std::span(input_).subspan(end_, kRefill));
    if (n < 0) {
      return Next::kReplay;
    }
    const auto count = static_cast<std::size_t>(n);
    compressed_ = core::MemoryByteSource(std::span(input_).subspan(end_ - left, left + count));
    end_ += count;
    // A short read is allowed before EOF.
    eof_ = count == 0;
    if (NeedsInput()) {
      return Next::kMore;
    }
  }
  Submit();
  return Next::kMore;
}

bool XmlJobs::Report(XmlHandler& handler, bool split, const core::Deadline* deadline) noexcept {
  pause_ = false;
  std::size_t tags = 0;
  std::size_t bytes = 0;
  while (!delivery_.Empty() && !pause_) {
    const auto event = delivery_.Take();
    offset_ = event.byteOffset;
    handler.DispatchEvent(event.kind, event.text, XmlAttributes(event));
    if (deadline && !delivery_.Empty() && deadline->Reached()) {
      break;
    }
    if (split) {
      bytes += event.text.size();
      if (event.kind == XmlBatch::Kind::kStart || event.kind == XmlBatch::Kind::kEnd) {
        ++tags;
      }
      if (tags >= kDeliveryTags || bytes >= kDeliveryBytes) {
        break;
      }
    }
  }
  return !delivery_.Empty() || more_;
}

}  // namespace bn::epub
