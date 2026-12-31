#include "epub/xml.h"

#include <expat.h>

#include <algorithm>
#include <cstring>

#include "core/metrics.h"

namespace bn::epub {

namespace {

// A caller may only need the head of a document. Count its request to
// stop separately from errors detected by the parser or its source.
core::Counter xmlDocuments{"xml_documents"};
core::Counter xmlFailures{"xml_failures"};
core::Counter xmlStops{"xml_stops"};
// The most memory that any parser has used for one document, in bytes.
core::Gauge xmlMemory{"xml_memory"};

// The salt that a parser uses until a caller sets another. It is no secret,
// so it provides no protection, but it produces the same tables every time.
constexpr std::array<std::uint8_t, 16> kFixedSalt = {0x42, 0x69, 0x62, 0x6C, 0x69, 0x6F, 0x6E, 0x61,
                                                     0x75, 0x74, 0x2D, 0x78, 0x6D, 0x6C, 0x2D, 0x31};

// expat allocates memory through three plain functions that receive no
// indication of which parser is calling. So this variable holds the heap of
// the parser that is working, while it works, separately for each task:
// the code makes every call into expat inside a HeapScope.
thread_local core::RegionHeap* heapAtWork = nullptr;

class HeapScope {
 public:
  explicit HeapScope(core::RegionHeap& heap) noexcept : before_(heapAtWork) { heapAtWork = &heap; }
  ~HeapScope() { heapAtWork = before_; }

  HeapScope(const HeapScope&) = delete;
  HeapScope& operator=(const HeapScope&) = delete;

 private:
  // A handler may itself start another parser on the same task. When the
  // other parser's scope ends, this parser's heap is the working heap again.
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

// The position that expat has reached in the document.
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
    : heap_(memory), mostTokenBytes_(MostTokenBytesFor(memory.size())), salt_(kFixedSalt) {}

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
    // One of the parser's own handlers called Begin() while the parser was
    // in the middle of reporting a document. Starting again would free the
    // memory that parsing that document still uses.
    return XmlStatus::kInUse;
  }
  End();
  // Free all of the previous document's memory: each document starts with
  // the whole of it, in one piece.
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
  // The repairer's memory comes first, so that expat has the rest in one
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
  XML_SetHashSalt16Bytes(parser_, salt_.data());
  // expat keeps an item that it could not finish, such as a tag or a comment
  // longer than the piece it was given, and parses the item again with the
  // next piece. By default it then waits until twice as much input has
  // arrived before it tries again, so that it does not rescan a long item at
  // every piece, and then reports everything that arrived meanwhile at once:
  // one step of a document could report many pieces. With that deferral
  // off, a step reports its own piece and the one item that the piece
  // finishes, and expat rescans an unfinished item at each step, which is
  // no more than the parser's memory holds.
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
  // A step that begins with events in the batch, because the handler asked for a
  // pause in the step before, reports those and reads nothing.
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
    // A handler stopped the parser, and that is how the parsing ends. expat
    // nearly always reports the stop itself. If a handler stops it while it
    // reports the last item of a truncated document, expat reports the
    // document's error instead.
    return Fail(XmlStatus::kStopped);
  }
  return !batch_.Empty() || Conclude();
}

bool XmlParser::Read() noexcept {
  tagsTold_ = 0;
  pausing_ = false;
  if (paused_) {
    // The previous step paused partway through its piece: resume expat where it
    // paused.
    parsed_ = XML_ResumeParser(parser_);
  } else {
    // The source reads straight into expat's own buffer, or the repairer
    // writes the repaired document there.
    void* buffer = XML_GetBuffer(parser_, static_cast<int>(kChunkBytes));
    if (buffer == nullptr) {
      return Fail(XmlStatus::kNoMemory);
    }
    const std::span<std::uint8_t> piece(static_cast<std::uint8_t*>(buffer), kChunkBytes);
    std::size_t given = 0;
    if (repairing_) {
      // A step fills up what the repairer's input has room for, and gives
      // expat a piece of the repaired document as long as one without repairs.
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
    // Expat receives the piece without the bytes that make a token too long
    // for its memory.
    const std::size_t kept = limiter_.Shorten(piece.first(given));
    // If the next read fails, expat may have lost its position when we
    // asked for its buffer. Count the bytes given to it for that case.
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
    // expat ends the call that it is in, and Step() finds out why. On its
    // way out, expat may still report something: the end of an element
    // written as one tag, when the handler stopped it at that element's
    // start. From here on, the parser passes nothing that expat reports to
    // the handler.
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
  // Counted(), which comes after the handler, then finds the step at its
  // limit. A step that has reached the limit is already pausing.
  if (tagsTold_ < tagsPerStep_) {
    tagsTold_ = tagsPerStep_ - 1;
  }
}

void XmlParser::Pause() noexcept {
  // Expat pauses after the current handler returns and it has finished the
  // current token: for an empty-element tag that reaches the limit at its
  // start, expat still reports the end.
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
    // Expat pauses while there is room for whatever its next token holds. A
    // token that is not the first of its step begins in the step's piece, so it
    // is no longer than a piece.
    if (batch_.Room() < XmlBatch::MostTokenBytesFor(kChunkBytes)) {
      Pause();
    }
  } else {
#ifdef BN_IMPORT_JOBS
    if (capturing_) {
      // An oversized token or a DTD with default attributes. The worker
      // cannot call the importer, even for just one event.
      replay_ = true;
      Pause();
      return;
    }
#endif
    // Without batches; or with a tag that is longer than the batch, which is
    // then the first thing in its step. Whatever the batch holds comes first.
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

// While a handler runs, this parser's heap is still the working heap, so
// that a Stop() from inside the handler, which calls into expat, finds that
// heap. Once a handler has stopped the parser, the parser calls no handler
// again.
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
  if (isParameterEntity == 0) {  // Parameter entities belong to DTDs, which the parser does not read.
    static_cast<XmlParser*>(self)->Receive(XmlBatch::Kind::kEntity, name);
  }
}

void XmlParser::HandleDeclaredAttribute(void* self, const char* /*element*/, const char* /*name*/, const char* /*type*/,
                                        const char* value, int /*isRequired*/) noexcept {
  // The document's type comes before its first tag, so the batch holds nothing.
  if (value != nullptr) {
    static_cast<XmlParser*>(self)->batching_ = false;
  }
}

}  // namespace bn::epub
