#include "epub/xml.h"

#include <expat.h>

#include <algorithm>
#include <cstring>

#include "core/metrics.h"

namespace bn::epub {

namespace {

// xml_failures counts the errors of documents and their sources. xml_stops
// counts the documents that the caller stopped, often because it needed only
// the head.
core::Counter xmlDocuments{"xml_documents"};
core::Counter xmlFailures{"xml_failures"};
core::Counter xmlStops{"xml_stops"};
// The most memory that any parser has used for one document, in bytes.
core::Gauge xmlMemory{"xml_memory"};

// The heap of the parser that is working on this task. Expat allocates through
// plain functions, which do not receive the parser, so every call that can make
// expat allocate or free memory is inside a HeapScope.
thread_local core::RegionHeap* heapAtWork = nullptr;

class HeapScope {
 public:
  explicit HeapScope(core::RegionHeap& heap) noexcept : before_(heapAtWork) { heapAtWork = &heap; }
  ~HeapScope() { heapAtWork = before_; }

  HeapScope(const HeapScope&) = delete;
  HeapScope& operator=(const HeapScope&) = delete;

 private:
  // The heap to restore. A handler may run another parser on the same task, and
  // this parser then continues with its own heap.
  core::RegionHeap* before_;
};

void* ExpatAllocate(std::size_t size) { return heapAtWork != nullptr ? heapAtWork->Allocate(size) : nullptr; }

void* ExpatResize(void* piece, std::size_t size) {
  return heapAtWork != nullptr ? heapAtWork->Resize(piece, size) : nullptr;
}

void ExpatFree(void* piece) {
  if (heapAtWork != nullptr) {
    heapAtWork->Free(piece);
  }
}

constexpr XML_Memory_Handling_Suite kMemory = {
    .malloc_fcn = ExpatAllocate, .realloc_fcn = ExpatResize, .free_fcn = ExpatFree};

std::uint32_t Clamped(std::uint64_t value) noexcept {
  return value > UINT32_MAX ? UINT32_MAX : static_cast<std::uint32_t>(value);
}

// The position that expat has reached.
std::uint32_t LineOf(XML_Parser parser) noexcept { return Clamped(XML_GetCurrentLineNumber64(parser)); }

std::uint32_t ByteOffsetOf(XML_Parser parser) noexcept {
  const std::int64_t offset = XML_GetCurrentByteIndex64(parser);
  return offset < 0 ? 0 : Clamped(static_cast<std::uint64_t>(offset));
}

}  // namespace

const char* XmlStatusName(XmlStatus status) noexcept {
  switch (status) {
    case XmlStatus::kOk:
      return "ok";
    case XmlStatus::kNotStarted:
      return "not started";
    case XmlStatus::kNotWellFormed:
      return "not well-formed";
    case XmlStatus::kUnsupportedEncoding:
      return "unsupported encoding";
    case XmlStatus::kNoMemory:
      return "no memory";
    case XmlStatus::kSourceFailed:
      return "source failed";
    case XmlStatus::kStopped:
      return "stopped";
    case XmlStatus::kInUse:
      return "in use";
  }
  return "unknown";
}

std::string_view XmlLocalName(std::string_view name) noexcept {
  const std::size_t colon = name.rfind(':');
  if (colon != std::string_view::npos) {
    name.remove_prefix(colon + 1);
  }
  return name;
}

XmlAttributes::XmlAttributes(const char* const* pairs) noexcept : pairs_(pairs) {
  if (pairs_ != nullptr) {
    while (pairs_[2 * count_] != nullptr) {
      ++count_;
    }
  }
}

std::string_view XmlAttributes::Name(std::size_t index) const noexcept {
  return index < count_ ? std::string_view(String(2 * index)) : std::string_view();
}

std::string_view XmlAttributes::Value(std::size_t index) const noexcept {
  return index < count_ ? std::string_view(String((2 * index) + 1)) : std::string_view();
}

bool XmlAttributes::Find(std::string_view name, std::string_view& value) const noexcept {
  for (std::size_t index = 0; index < count_; ++index) {
    if (Name(index) == name) {
      value = Value(index);
      return true;
    }
  }
  return false;
}

XmlParser::XmlParser(std::span<std::uint8_t> memory) noexcept
    : heap_(memory), mostTokenBytes_(MostTokenBytesFor(memory.size())) {}

XmlParser::~XmlParser() { End(); }

void XmlParser::End() noexcept {
  if (parser_ != nullptr) {
    const HeapScope scope(heap_);
    XML_ParserFree(parser_);
    parser_ = nullptr;
  }
}

XmlStatus XmlParser::Begin(core::ByteSource& source, XmlHandler& handler, std::size_t tagsPerStep, XmlRepairs repairs,
                           std::span<std::uint8_t> batch) noexcept {
  if (inHandler_) {
    // Starting again would free the memory that the current document still
    // uses.
    return XmlStatus::kInUse;
  }
  End();
  // Free the previous document's memory, so that each document has all of it in
  // one piece.
  heap_.Reset();
  source_ = &source;
  handler_ = &handler;
  status_ = XmlStatus::kOk;
  finished_ = false;
  stopped_ = false;
  paused_ = false;
  pausing_ = false;
  lastPiece_ = false;
  tagsPerStep_ = std::max<std::size_t>(tagsPerStep, 1);
  tagsTold_ = 0;
  batching_ = batch.size() >= kLeastBatchBytes;
  batch_.Begin(batching_ ? batch : std::span<std::uint8_t>());
  parsed_ = XML_STATUS_OK;
  errorCode_ = 0;
  line_ = 1;
  byteOffset_ = 0;
  limiter_.Begin(mostTokenBytes_);
  xmlDocuments.Add();
  // Allocate the repairer's memory first, so that expat has the rest in one
  // piece.
  repairing_ = repairs == XmlRepairs::kHtml;
  if (repairing_) {
    void* const memory = heap_.Allocate(XmlRepairer::kMemoryBytes);
    if (memory == nullptr) {
      repairing_ = false;
      Fail(XmlStatus::kNoMemory);
      return status_;
    }
    repairer_.Begin({static_cast<std::uint8_t*>(memory), XmlRepairer::kMemoryBytes});
  }

  const HeapScope scope(heap_);
  parser_ = XML_ParserCreate_MM(nullptr, &kMemory, nullptr);
  if (parser_ == nullptr) {
    Fail(XmlStatus::kNoMemory);
    return status_;
  }
  XML_SetHashSalt16Bytes(parser_, SaltInUse().data());
  // By default, expat waits for twice as much input before it parses an
  // unfinished token again, and one step could then report many pieces. Turn
  // that off, so that a step reports only its own piece and the token that the
  // piece completes. Expat then scans an unfinished token again at each step,
  // but the parser's memory limits the token's length.
  static_cast<void>(XML_SetReparseDeferralEnabled(parser_, XML_FALSE));
  XML_SetUserData(parser_, this);
  XML_SetElementHandler(parser_, HandleStart, HandleEnd);
  XML_SetCharacterDataHandler(parser_, HandleText);
  XML_SetSkippedEntityHandler(parser_, HandleEntity);
  if (batching_) {
    XML_SetAttlistDeclHandler(parser_, HandleDeclaredAttribute);
  }
  return status_;
}

#ifdef BN_IMPORT_JOBS
XmlParser::Capture XmlParser::CaptureBatch(std::span<std::uint8_t> memory, XmlBatch& events) noexcept {
  if (inHandler_ || !parser_ || finished_ || status_ != XmlStatus::kOk || !batching_ ||
      memory.size() < kLeastBatchBytes) {
    return Capture::kReplay;
  }
  const HeapScope scope(heap_);
  batch_.Begin(memory);
  capturing_ = true;
  replay_ = false;
  const bool read = Read();
  capturing_ = false;
  if (replay_) {
    return Capture::kReplay;
  }
  events = batch_;
  return read && Conclude() ? Capture::kMore : Capture::kEnd;
}
#endif

bool XmlParser::Step(bool splitBatch, const core::Deadline* deadline) noexcept {
  if (inHandler_ || parser_ == nullptr || finished_ || status_ != XmlStatus::kOk) {
    return false;
  }
  const HeapScope scope(heap_);
  // If the previous step left events in the batch, report them and read
  // nothing.
  if (batch_.Empty()) {
    if (!Read()) {
      return false;
    }
    if (splitBatch && !batch_.Empty()) {
      return true;
    }
  }
  ReportBatch(false, deadline);
  if (stopped_) {
    // A handler stopped the parser. Set the status here, because expat can
    // report a different error: if the handler stopped the parser at the end of
    // a truncated document, expat can report the truncation.
    return Fail(XmlStatus::kStopped);
  }
  return !batch_.Empty() || Conclude();
}

bool XmlParser::Read() noexcept {
  tagsTold_ = 0;
  pausing_ = false;
  if (paused_) {
    parsed_ = XML_ResumeParser(parser_);
  } else {
    // The source reads into expat's own buffer, or the repairer writes the
    // repaired document there.
    void* buffer = XML_GetBuffer(parser_, static_cast<int>(kChunkBytes));
    if (buffer == nullptr) {
      return Fail(XmlStatus::kNoMemory);
    }
    const std::span<std::uint8_t> piece(static_cast<std::uint8_t*>(buffer), kChunkBytes);
    std::size_t given = 0;
    if (repairing_) {
      // Fill the repairer's input, so that expat receives a piece as long as it
      // would without repairs.
      if (const std::span<std::uint8_t> room = repairer_.Room(); !room.empty()) {
        const std::ptrdiff_t read = source_->Read(room);
        if (read < 0 || static_cast<std::size_t>(read) > room.size()) {
          return Fail(XmlStatus::kSourceFailed);
        }
        repairer_.Received(static_cast<std::size_t>(read));
      }
      given = repairer_.Write(piece);
      lastPiece_ = repairer_.Finished();
    } else {
      const std::ptrdiff_t read = source_->Read(piece);
      if (read < 0 || static_cast<std::size_t>(read) > kChunkBytes) {
        return Fail(XmlStatus::kSourceFailed);
      }
      given = static_cast<std::size_t>(read);
      lastPiece_ = read == 0;
    }
    // Remove the bytes that make a token too long for expat's memory.
    const std::size_t kept = limiter_.Shorten(piece.first(given));
    // Count the bytes that expat received. If the next read fails, expat may
    // have lost its position, because XML_GetBuffer() moved its data.
    byteOffset_ = Clamped(std::uint64_t{byteOffset_} + kept);
    parsed_ = XML_ParseBuffer(parser_, static_cast<int>(kept), lastPiece_ ? XML_TRUE : XML_FALSE);
  }
  paused_ = parsed_ == XML_STATUS_SUSPENDED;
  xmlMemory.Set(Clamped(heap_.HighWater()));
  return true;
}

bool XmlParser::Conclude() noexcept {
  if (paused_) {
    return true;
  }
  if (parsed_ != XML_STATUS_OK) {
    const XML_Error error = XML_GetErrorCode(parser_);
    switch (error) {
      case XML_ERROR_NO_MEMORY:
        return Fail(XmlStatus::kNoMemory);
      case XML_ERROR_ABORTED:
        return Fail(XmlStatus::kStopped);
      case XML_ERROR_UNKNOWN_ENCODING:
      case XML_ERROR_INCORRECT_ENCODING:
        errorCode_ = static_cast<int>(error);
        return Fail(XmlStatus::kUnsupportedEncoding);
      default:
        errorCode_ = static_cast<int>(error);
        return Fail(XmlStatus::kNotWellFormed);
    }
  }
  if (lastPiece_) {
    finished_ = true;
    line_ = LineOf(parser_);
    byteOffset_ = ByteOffsetOf(parser_);
    return false;
  }
  return true;
}

XmlStatus XmlParser::Parse(core::ByteSource& source, XmlHandler& handler) noexcept {
  if (const XmlStatus begun = Begin(source, handler); begun != XmlStatus::kOk) {
    return begun;
  }
  while (Step()) {
  }
  return status_;
}

void* XmlParser::ScratchAfterDocument(std::size_t bytes) noexcept {
  if (parser_ == nullptr || inHandler_ || (!finished_ && status_ == XmlStatus::kOk)) {
    return nullptr;
  }
  End();
  heap_.Reset();
  return heap_.Allocate(bytes);
}

void XmlParser::Stop() noexcept {
  if (parser_ == nullptr || finished_ || status_ != XmlStatus::kOk) {
    return;
  }
  if (inHandler_) {
    // Expat ends its current call, and Step() sets the status. Expat may still
    // report the end of an empty-element tag whose start the handler received.
    // stopped_ keeps that from the handler.
    XML_StopParser(parser_, XML_FALSE);
    stopped_ = true;
  } else {
    Fail(XmlStatus::kStopped);
  }
}

void XmlParser::PauseAfterTag() noexcept {
  if (reportingBatch_) {
    pauseAsked_ = true;
    return;
  }
  // Counted() runs after the handler, and then finds the step at its limit. If
  // the step is already at the limit, expat is already pausing.
  if (tagsTold_ < tagsPerStep_) {
    tagsTold_ = tagsPerStep_ - 1;
  }
}

void XmlParser::Pause() noexcept {
  // Expat finishes the current token before it pauses. For an empty-element
  // tag, it still reports the end.
  if (!pausing_ && !stopped_) {
    pausing_ = true;
    XML_StopParser(parser_, XML_TRUE);
  }
}

void XmlParser::Counted() noexcept {
  ++tagsTold_;
  if (tagsTold_ == tagsPerStep_) {
    Pause();
  }
}

bool XmlParser::Fail(XmlStatus status) noexcept {
  status_ = status;
  if (parser_ != nullptr) {
    line_ = LineOf(parser_);
    if (status != XmlStatus::kSourceFailed) {
      byteOffset_ = ByteOffsetOf(parser_);
    }
  }
  if (status == XmlStatus::kStopped) {
    xmlStops.Add();
  } else {
    xmlFailures.Add();
  }
  return false;
}

std::uint32_t XmlParser::Line() const noexcept {
  if (parser_ != nullptr && status_ == XmlStatus::kOk && !finished_) {
    return LineOf(parser_);
  }
  return line_;
}

std::uint32_t XmlParser::ByteOffset() const noexcept {
  if (reportingBatch_) {
    return reportedAt_;
  }
  if (parser_ != nullptr && status_ == XmlStatus::kOk && !finished_) {
    return ByteOffsetOf(parser_);
  }
  return byteOffset_;
}

void XmlParser::Receive(XmlBatch::Kind kind, std::string_view text, const char* const* pairs) noexcept {
  if (stopped_) {
    return;
  }
  if (batching_ && batch_.Add(kind, ByteOffsetOf(parser_), text, pairs)) {
    // Pause while the batch still has room for the next token. Every token
    // after the first of a step begins in the step's piece, so it is no longer
    // than a piece.
    if (batch_.Room() < XmlBatch::MostTokenBytesFor(kChunkBytes)) {
      Pause();
    }
  } else {
#ifdef BN_IMPORT_JOBS
    if (capturing_) {
      // The tag is longer than the batch, or the DOCTYPE declares a value for
      // an attribute. The worker cannot call the handler, so the caller must
      // start again.
      replay_ = true;
      Pause();
      return;
    }
#endif
    // The parser does not use batches, or the tag is longer than the batch.
    // Report the events that the batch already has first.
    ReportBatch(true);
    if (pauseAsked_) {
      Pause();
    }
    Report(kind, text, XmlAttributes(pairs));
  }
  if (kind == XmlBatch::Kind::kStart || kind == XmlBatch::Kind::kEnd) {
    Counted();
  }
}

void XmlParser::ReportBatch(bool all, const core::Deadline* deadline) noexcept {
  pauseAsked_ = false;
  reportingBatch_ = true;
  while (!batch_.Empty() && !stopped_ && (all || !pauseAsked_)) {
    const XmlBatch::Event event = batch_.Take();
    reportedAt_ = event.byteOffset;
    Report(event.kind, event.text, XmlAttributes(event));
    if (deadline && !batch_.Empty() && deadline->Reached()) {
      break;
    }
  }
  reportingBatch_ = false;
}

// While the handler runs, heapAtWork is still this parser's heap, because the
// handler may call Stop(), which calls expat.
void XmlParser::Report(XmlBatch::Kind kind, std::string_view text, const XmlAttributes& attributes) noexcept {
  if (stopped_) {
    return;
  }
  inHandler_ = true;
  handler_->DispatchEvent(kind, text, attributes);
  inHandler_ = false;
}

void XmlHandler::DispatchEvent(XmlBatch::Kind kind, std::string_view text, const XmlAttributes& attributes) noexcept {
  switch (kind) {
    case XmlBatch::Kind::kStart:
      OnStartElement(text, attributes);
      break;
    case XmlBatch::Kind::kEnd:
      OnEndElement(text);
      break;
    case XmlBatch::Kind::kText:
      OnText(text);
      break;
    case XmlBatch::Kind::kEntity:
      OnEntity(text);
      break;
  }
}

void XmlParser::HandleStart(void* self, const char* name, const char** attributes) noexcept {
  static_cast<XmlParser*>(self)->Receive(XmlBatch::Kind::kStart, name, attributes);
}

void XmlParser::HandleEnd(void* self, const char* name) noexcept {
  static_cast<XmlParser*>(self)->Receive(XmlBatch::Kind::kEnd, name);
}

void XmlParser::HandleText(void* self, const char* text, int length) noexcept {
  if (length > 0) {
    static_cast<XmlParser*>(self)->Receive(XmlBatch::Kind::kText, {text, static_cast<std::size_t>(length)});
  }
}

void XmlParser::HandleEntity(void* self, const char* name, int isParameterEntity) noexcept {
  if (isParameterEntity == 0) {  // Parameter entities occur only in DTDs, which the parser does not read.
    static_cast<XmlParser*>(self)->Receive(XmlBatch::Kind::kEntity, name);
  }
}

void XmlParser::HandleDeclaredAttribute(void* self, const char* /*element*/, const char* /*name*/, const char* /*type*/,
                                        const char* value, int /*isRequired*/) noexcept {
  // The DOCTYPE comes before the first tag, so the batch is empty.
  if (value != nullptr) {
    static_cast<XmlParser*>(self)->batching_ = false;
  }
}

}  // namespace bn::epub
