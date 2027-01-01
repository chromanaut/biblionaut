#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "core/byte_source.h"
#include "core/region_heap.h"
#include "core/work_slice.h"
#include "epub/xml_batch.h"
#include "epub/xml_repair.h"
#include "epub/xml_token_limit.h"

// The parser of expat (third_party/expat). Only xml.cpp includes expat's own
// header.
struct XML_ParserStruct;

// Reads the XML in an EPUB. XmlParser reads a document from a ByteSource in
// steps, and reports what it finds to an XmlHandler. docs/xml.md explains the
// design.
//
// The document may be UTF-8, UTF-16, ISO-8859-1, or US-ASCII. The handler
// receives UTF-8. Names arrive as the document writes them, with the prefix
// ("dc:title").
//
// XML's own entities (&amp; &lt; &gt; &quot; &apos;) and numeric references
// arrive as the characters that they represent. The parser expands no other
// entity. If the document declares an entity, the reference arrives as text
// ("&me;"). If it does not, as with &nbsp;, the name arrives in
// XmlHandler::OnEntity() if the document names an external DTD, and otherwise
// the reference is an error. In an attribute's value, where the parser cannot
// call OnEntity(), it drops the reference without notice.
//
// To fit its memory, the parser cuts off the end of a long tag, attribute
// value, or comment (epub/xml_token_limit.h). With XmlRepairs::kHtml, it
// repairs the mistakes that books commonly make in a chapter
// (epub/xml_repair.h).

namespace bn::epub {

// The state of the current document, or how it ended.
enum class XmlStatus : std::uint8_t {
  kOk = 0,               // No error so far.
  kNotStarted,           // Begin() has not been called.
  kNotWellFormed,        // The document is not XML. ErrorCode() and Line() describe the error.
  kUnsupportedEncoding,  // The document has an encoding other than the four above.
  kNoMemory,             // The document needs more memory than the parser has.
  kSourceFailed,         // Reading from the source failed.
  kStopped,              // Stop() was called.
  kInUse,                // A handler of this parser called Begin() or Parse().
};

// The mistakes that the parser repairs in a document before it parses it.
enum class XmlRepairs : std::uint8_t {
  kNone,  // None: any mistake ends the document.
  kHtml,  // The mistakes that books commonly make in XHTML (epub/xml_repair.h).
};

// Returns the name of a status, for diagnostics: "ok", "not well-formed", ...
const char* XmlStatusName(XmlStatus status) noexcept;

// Returns a name without its prefix: "title" for "dc:title" and for "title".
std::string_view XmlLocalName(std::string_view name) noexcept;

// The attributes of one start tag, in the order in which the document has them.
// Valid only until the handler returns.
class XmlAttributes {
 public:
  // `pairs` is name, value, name, value, ..., and then a null. It is null if
  // there are none.
  explicit XmlAttributes(const char* const* pairs) noexcept;
  // The attributes of an event in a batch.
  explicit XmlAttributes(const XmlBatch::Event& event) noexcept
      : strings_(event.strings), starts_(event.starts), count_(event.attributes) {}

  std::size_t Count() const noexcept { return count_; }
  // Return the name and the value of attribute `index`, or nothing if `index`
  // is not below Count().
  std::string_view Name(std::size_t index) const noexcept;
  std::string_view Value(std::size_t index) const noexcept;

  // Sets `value` to the value of the attribute with exactly the name `name`.
  // Returns false, and does not change `value`, if the tag does not have it.
  bool Find(std::string_view name, std::string_view& value) const noexcept;

 private:
  // Returns name `index` / 2 if `index` is even, and that attribute's value if
  // it is odd.
  const char* String(std::size_t index) const noexcept {
    return pairs_ != nullptr ? pairs_[index] : strings_ + starts_[index];
  }

  const char* const* pairs_ = nullptr;  // The strings from expat.
  const char* strings_ = nullptr;       // The strings in a batch, if pairs_ is null.
  const std::uint16_t* starts_ = nullptr;
  std::size_t count_ = 0;
};

// Receives what the parser finds in a document. The text is UTF-8, and is valid
// only until the call returns.
class XmlHandler {
 public:
  virtual void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept = 0;
  virtual void OnEndElement(std::string_view name) noexcept = 0;

  // Text between tags. The parser may split it into pieces anywhere except
  // inside a character.
  virtual void OnText(std::string_view text) noexcept = 0;

  // The name of an entity that the parser did not expand: "nbsp" for &nbsp;.
  virtual void OnEntity(std::string_view name) noexcept = 0;

  // Calls the function for an event. Call this only on the task that owns the
  // handler.
  void DispatchEvent(XmlBatch::Kind kind, std::string_view text, const XmlAttributes& attributes) noexcept;

 protected:
  ~XmlHandler() = default;  // Never destroyed through the interface.
};

// Parses any number of documents, one after another.
//
// For each document, call Begin(), and then Step() until it returns false.
// Status() then returns how the document ended. Any sequence of bytes ends with
// a status.
//
// The parser allocates only from the memory that the constructor receives. A
// document needs more if it has longer tags, more different names, or more
// deeply nested elements, and ends with kNoMemory if that is too much. Memory()
// reports how much the documents used.
//
// Used by one task at a time. A handler must not destroy the parser that calls
// it.
class XmlParser {
 public:
  // How many bytes of the document one Step() reads and parses.
  static constexpr std::size_t kChunkBytes = 1024;
  // For Begin(): no limit on the tags that a step reports.
  static constexpr std::size_t kAllTags = SIZE_MAX;
  // The least memory for a batch. The parser ends a step when the batch has
  // less room than one more token can need, so a batch of only that size would
  // be full after its first event.
  static constexpr std::size_t kLeastBatchBytes = XmlBatch::MostTokenBytesFor(kChunkBytes) * 3 / 2;

  // Returns the length, in bytes, to which a parser with `memoryBytes` of
  // memory shortens a tag, a comment, or a processing instruction.
  //
  // Expat keeps an unfinished token in a buffer that also needs room for the
  // next piece of the document. It doubles the buffer as needed, and copies a
  // tag's attributes into a second block that grows in the same way. So a token
  // can need three times the size of its buffer (docs/xml.md, Long tokens). A
  // buffer of at most a sixth of the memory leaves at least half for everything
  // else. Expat's buffers have at least 2,048 bytes, and their sizes are powers
  // of two.
  static constexpr std::size_t MostTokenBytesFor(std::size_t memoryBytes) noexcept {
    const std::size_t buffer = std::max<std::size_t>(std::bit_floor(memoryBytes / 6), 2048);
    return buffer - kChunkBytes - (2 * XmlTokenLimiter::kMostBytesOver);
  }

  // `memory` must outlast the parser, and nothing else may use it.
  explicit XmlParser(std::span<std::uint8_t> memory) noexcept;

  XmlParser(const XmlParser&) = delete;
  XmlParser& operator=(const XmlParser&) = delete;
  ~XmlParser();

  // Sets the salt with which every parser hashes names, from its next Begin(),
  // and returns the previous salt. An author who cannot guess the salt cannot
  // write a document whose names collide and slow the parser (docs/xml.md,
  // Untrusted documents). The initial salt is fixed. Call this while no other
  // task uses a parser.
  using Salt = std::array<std::uint8_t, 16>;
  static Salt SetSalt(const Salt& salt) noexcept { return std::exchange(SaltInUse(), salt); }

  // Begins to read a document from `source` and to report it to `handler`, and
  // drops the previous document. Both must stay valid until the document ends.
  // Begin() reads nothing. It returns kNoMemory if the parser has too little
  // memory to start, and kInUse if one of this parser's handlers calls it. In
  // that case, the current document continues.
  //
  // `tagsPerStep` limits how many start tags and end tags one Step() reports. 0
  // counts as 1.
  //
  // `repairs` are the repairs to make. They use XmlRepairer::kMemoryBytes of
  // the parser's memory.
  //
  // `batch` is memory in which the parser stores what a step finds, to report
  // it after expat has finished (docs/xml.md, Batches). Nothing else may use it
  // until the document ends. The parser ignores it if it has less than
  // kLeastBatchBytes.
  [[nodiscard]] XmlStatus Begin(core::ByteSource& source, XmlHandler& handler, std::size_t tagsPerStep = kAllTags,
                                XmlRepairs repairs = XmlRepairs::kNone, std::span<std::uint8_t> batch = {}) noexcept;

  // Reads the next piece of the document, and reports its content to the
  // handler. Returns whether there is more to do. If not, Status() returns how
  // the document ended. Called from a handler, Step() does nothing and returns
  // false.
  //
  // A step reports what is in its own piece, and the token that an earlier
  // piece began and this piece completes, if there is one. It starts at most
  // kChunkBytes / 3 + 1 elements, because the shortest start tag has three
  // bytes.
  //
  // If a step reaches the limit on tags, or the handler calls PauseAfterTag(),
  // the step ends there. The next step continues with the rest of the same
  // piece, or of the batch, and reads nothing from the source. Expat reports
  // the start and the end of an empty-element tag (`<br/>`) together, so a step
  // can report one tag more than the limit.
  //
  // With `splitBatch`, a step that has stored events in a batch ends, and the
  // next step reports them. With `deadline`, a step that reports a batch ends
  // after an event if the deadline has passed.
  [[nodiscard]] bool Step(bool splitBatch = false, const core::Deadline* deadline = nullptr) noexcept;

#ifdef BN_IMPORT_JOBS
  // Returns whether CaptureBatch() can parse the document that `source`
  // provides. Begin() must have received a batch and XmlRepairs::kHtml, and the
  // first step must not have run.
  bool CanCapture(const core::ByteSource& source) const noexcept {
    return source_ == &source && repairing_ && batching_ && batch_.Empty() && byteOffset_ == 0 &&
           status_ == XmlStatus::kOk && !finished_ && !paused_ && !inHandler_;
  }

  // Does the work of a step, but stores the events in `memory` and `events`
  // instead of calling the handler, so that another task can call it. On
  // kReplay, the parser could not store an event. The caller must then discard
  // the events of this document, and parse it again with Step().
  enum class Capture : std::uint8_t { kMore, kEnd, kReplay };
  [[nodiscard]] Capture CaptureBatch(std::span<std::uint8_t> memory, XmlBatch& events) noexcept;
#endif

  // Calls Begin(), and then Step() until it returns false.
  [[nodiscard]] XmlStatus Parse(core::ByteSource& source, XmlHandler& handler) noexcept;

  // Ends the document with kStopped. If a handler calls it, the parser does not
  // call the handler again for this document.
  void Stop() noexcept;

  // Ends the current step after the tag that the handler is receiving. A
  // handler calls it when its work for the step's tags has taken as long as a
  // step may take. Between steps, it does nothing.
  void PauseAfterTag() noexcept;

  XmlStatus Status() const noexcept { return status_; }
  // Returns whether the parser read the whole document, and it is XML.
  bool Finished() const noexcept { return finished_; }

  // The position of the parser, or of the error that ended the document. Lines
  // begin at 1, and the offset is in bytes. Both are positions in the document
  // that expat reads: after the repairs, and after the parser shortened long
  // tokens. After kSourceFailed, the offset is the number of bytes that expat
  // had received.
  //
  // In a handler, ByteOffset() is the position of what the handler is
  // receiving, even in a batch. Line(), and ByteOffset() between steps, are the
  // position that expat has reached. With batches, that can be later than what
  // the handler has received.
  std::uint32_t Line() const noexcept;
  std::uint32_t ByteOffset() const noexcept;
  // Expat's error code (XML_Error) for kNotWellFormed and kUnsupportedEncoding,
  // and otherwise 0.
  int ErrorCode() const noexcept { return errorCode_; }

  // Frees expat after a document has ended, and lends the caller `bytes` of the
  // parser's memory until the next Begin(). Status(), Line(), and ByteOffset()
  // keep their values. Returns null before the document has ended, after
  // another loan, or if the memory is too small.
  [[nodiscard]] void* ScratchAfterDocument(std::size_t bytes) noexcept;

  // The heap in the parser's memory, which reports how much the parser used.
  const core::RegionHeap& Memory() const noexcept { return heap_; }

  // The length to which this parser shortens a token, and how many tokens of
  // the current document it shortened.
  std::size_t MostTokenBytes() const noexcept { return mostTokenBytes_; }
  std::uint32_t TokensShortened() const noexcept { return limiter_.Shortened(); }

  // How many mistakes the parser repaired in the current document.
  std::uint32_t Repairs() const noexcept { return repairing_ ? repairer_.Repairs() : 0; }

 private:
  void End() noexcept;
  bool Fail(XmlStatus status) noexcept;
  // The two parts of a step. Read() makes expat parse the next piece, or the
  // rest of a piece, and returns false if it cannot. Conclude() sets the status
  // from expat's result, and returns whether there is more to do.
  bool Read() noexcept;
  bool Conclude() noexcept;
  // Makes expat pause after the current token.
  void Pause() noexcept;
  // Counts a tag that expat reported, and pauses expat at the limit.
  void Counted() noexcept;
  // Receives an event from expat. Stores it in the batch, or reports it.
  void Receive(XmlBatch::Kind kind, std::string_view text, const char* const* pairs = nullptr) noexcept;
  // Reports the events in the batch, until the handler stops the parser, or,
  // unless `all` is true, until the handler requests a pause or the deadline
  // passes.
  void ReportBatch(bool all, const core::Deadline* deadline = nullptr) noexcept;
  void Report(XmlBatch::Kind kind, std::string_view text, const XmlAttributes& attributes) noexcept;

  // Expat calls these. `self` is the XmlParser.
  static void HandleStart(void* self, const char* name, const char** attributes) noexcept;
  static void HandleEnd(void* self, const char* name) noexcept;
  static void HandleText(void* self, const char* text, int length) noexcept;
  static void HandleEntity(void* self, const char* name, int isParameterEntity) noexcept;
  static void HandleDeclaredAttribute(void* self, const char* element, const char* name, const char* type,
                                      const char* value, int isRequired) noexcept;

  // The salt of every parser. Anyone can read the initial salt in this file, so
  // it gives no protection, but it makes each run do the same work. The
  // function is in the header so that a firmware that reads no XML can set the
  // salt without linking the parser.
  static Salt& SaltInUse() noexcept {
    static constinit Salt salt = {0x42, 0x69, 0x62, 0x6C, 0x69, 0x6F, 0x6E, 0x61,
                                  0x75, 0x74, 0x2D, 0x78, 0x6D, 0x6C, 0x2D, 0x31};
    return salt;
  }

  core::RegionHeap heap_;
  std::size_t mostTokenBytes_;
  XmlTokenLimiter limiter_;
  XmlRepairer repairer_;
  bool repairing_ = false;  // Whether the current document passes through repairer_.
  XML_ParserStruct* parser_ = nullptr;
  core::ByteSource* source_ = nullptr;
  XmlHandler* handler_ = nullptr;
  XmlStatus status_ = XmlStatus::kNotStarted;
  bool finished_ = false;
  bool inHandler_ = false;  // Whether the handler is running.
  bool stopped_ = false;    // Whether a handler stopped the parser.
  bool paused_ = false;     // Whether expat is paused within a piece.
  bool pausing_ = false;    // Whether the parser has told expat to pause in this step.
  bool lastPiece_ = false;  // Whether the current piece is the end of the document.
  std::size_t tagsPerStep_ = kAllTags;
  // How many tags the current step has reported. PauseAfterTag() sets it to one
  // less than the limit.
  std::size_t tagsTold_ = 0;
  // The events that expat has found and the handler has not received.
  XmlBatch batch_;
#ifdef BN_IMPORT_JOBS
  bool capturing_ = false;
  bool replay_ = false;
#endif
  bool batching_ = false;         // Whether the parser uses batches for the current document.
  bool reportingBatch_ = false;   // Whether the handler is receiving an event of the batch.
  std::uint32_t reportedAt_ = 0;  // The byte offset of that event.
  bool pauseAsked_ = false;       // Whether the handler has requested a pause in this batch.
  int parsed_ = 0;                // Expat's result for the current piece (XML_Status).
  int errorCode_ = 0;
  std::uint32_t line_ = 0;
  std::uint32_t byteOffset_ = 0;
};

}  // namespace bn::epub
