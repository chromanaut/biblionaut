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

// The parser itself is expat (third_party/expat), which stays behind this
// header: no part of expat shows through.
struct XML_ParserStruct;

// Reads XML: the files that describe an EPUB, and its chapters.
//
// The parser reads a document from a ByteSource a piece at a time and never
// holds the whole document. It reports what it finds to an XmlHandler as
// soon as it finds it, or at the end of the step (Batches, below).
//
// The parser does not trust the document. Whatever bytes the document
// holds, parsing ends with an answer. The memory that the parser may use is
// fixed beforehand, and the parser rejects a document that needs more.
//
// The parser must hold a whole tag, comment or processing instruction in its
// memory before it reads on. It shortens one that is too long for its memory
// (XmlParser::MostTokenBytesFor()), so that a long `alt` text or a long
// comment does not cost the rest of its document: the handler receives the
// start of a long attribute's value, and none of the attributes after the
// place where a tag reached the limit. epub/xml_token_limit.h states exactly
// what the parser removes, and what it cannot shorten.
//
// Batches. A caller that lends the parser memory for it (Begin()) has the
// document reported in batches: the parser keeps what a step finds, and reports
// it once expat has finished with the step. The handler receives the same calls
// in the same order, in the same step unless it asks for a pause. It is for a
// handler that does much work for each tag, on a device whose cache holds less
// than expat's code and the handler's: each of the two then runs for a whole
// step, where otherwise each would push the other out of the cache at every tag
// (docs/xml.md). The parser does not do this for a document whose type declares
// a value for an attribute, because each of its short tags can then have
// attributes of any length.
//
// What the parser understands: XML 1.0 as expat reads it, in UTF-8, UTF-16,
// ISO-8859-1 or US-ASCII, with everything output as UTF-8. It passes names
// as they are written, prefix and all ("dc:title"). It does not resolve
// namespaces, which also means that it can still read a book that uses a
// prefix that the book never declares.
//
// What it does not understand: it does not expand entities. The five
// entities that every XML document has (&amp; &lt; &gt; &quot; &apos;) and
// numeric character references (&#160;) come out as the text they stand
// for. Of the other entities:
//
//   - The parser reports an entity that the document does not declare, such
//     as &nbsp;, to the handler by name, for the handler to interpret as
//     best it can, if the document names a DTD outside itself (as XHTML's
//     `<!DOCTYPE html PUBLIC ...>` does). In a document that names none,
//     XML's rules make such a reference an error, and parsing stops there.
//   - An entity that the document declares for itself comes out as text,
//     exactly as the reference was written: "&me;". Since the parser never
//     expands anything, no document can make it expand without end.
//
// A caller that reads a chapter's XHTML can have the parser repair the
// mistakes that books commonly make in it (XmlRepairs::kHtml), so that the
// parser reads on where a browser would: an end tag out of turn, an element
// left open, HTML's empty elements without their slash, an `&` or a `<` that
// begins nothing, and others, which epub/xml_repair.h lists. A document that
// is XML passes unchanged, and the parser reports the same things for it.
//
// That is for text. The parser passes an attribute's value whole, so it has
// no way to report a reference inside the value by name. There, it drops a
// reference that the document does not declare, and does not report that
// it did (alt="caf&eacute;" in a page of XHTML arrives as "caf"). The rest
// is as in text: an error where the document names no DTD, and a reference
// that the document declares for itself left as it was written.

namespace bn::epub {

// How parsing a document ended, or stands.
enum class XmlStatus : std::uint8_t {
  kOk = 0,               // Nothing wrong so far; at the end, a whole document was read.
  kNotStarted,           // Begin() has not been called.
  kNotWellFormed,        // The document is not XML: ErrorCode() and Line() report the error and where it is.
  kUnsupportedEncoding,  // The document is in an encoding other than the four above.
  kNoMemory,             // The document needs more memory than the parser has.
  kSourceFailed,         // The source that the parser was reading failed.
  kStopped,              // Stop() was called.
  kInUse,                // Begin() or Parse() was called from inside one of the parser's own handlers.
};

// What the parser repairs in a document before it reads it.
enum class XmlRepairs : std::uint8_t {
  kNone,  // Nothing: the document is read as XML's rules say.
  kHtml,  // The mistakes that books commonly make in XHTML (epub/xml_repair.h).
};

// The name of a status, for diagnostics: "ok", "not well-formed", ...
const char* XmlStatusName(XmlStatus status) noexcept;

// A name without its prefix: "title" for "dc:title", and "title" for
// "title".
std::string_view XmlLocalName(std::string_view name) noexcept;

// The attributes of one start tag, in the order they were written. Valid
// only while the handler that received them is running.
class XmlAttributes {
 public:
  // `pairs`: name, value, name, value, ..., ended by a null. Null for none.
  explicit XmlAttributes(const char* const* pairs) noexcept;
  // The attributes of an event that a batch kept.
  explicit XmlAttributes(const XmlBatch::Event& event) noexcept
      : strings_(event.strings), starts_(event.starts), count_(event.attributes) {}

  std::size_t Count() const noexcept { return count_; }
  // The name and the value of attribute `index`, which must be below Count().
  std::string_view Name(std::size_t index) const noexcept;
  std::string_view Value(std::size_t index) const noexcept;

  // Sets `value` to the value of the attribute written with exactly this
  // name. Returns false, leaving `value` unchanged, if there is none.
  bool Find(std::string_view name, std::string_view& value) const noexcept;

 private:
  // The names and the values in turn.
  const char* String(std::size_t index) const noexcept {
    return pairs_ != nullptr ? pairs_[index] : strings_ + starts_[index];
  }

  const char* const* pairs_ = nullptr;  // The strings as expat passes them;
  const char* strings_ = nullptr;       // or, where that is null, as a batch keeps them.
  const std::uint16_t* starts_ = nullptr;
  std::size_t count_ = 0;
};

// Receives what the parser finds in a document as it reads it. Text is
// UTF-8, and valid only while the call is running.
class XmlHandler {
 public:
  virtual void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept = 0;
  virtual void OnEndElement(std::string_view name) noexcept = 0;

  // Text between tags. The parser may split a run of text into any number
  // of pieces, anywhere except inside a character.
  virtual void OnText(std::string_view text) noexcept = 0;

  // A reference to an entity that the parser did not expand, such as
  // &nbsp;: its name, without the & and the ;. The top of this file says
  // when the parser calls this.
  virtual void OnEntity(std::string_view name) noexcept = 0;

  // Dispatch one event on the task that owns the handler.
  void DispatchEvent(XmlBatch::Kind kind, std::string_view text, const XmlAttributes& attributes) noexcept;

 protected:
  ~XmlHandler() = default;  // Never destroyed through the interface.
};

// Parses one document at a time, and can parse any number of documents one
// after another.
//
// The parser allocates everything it needs while parsing from the memory
// that it receives when it is created, and nothing from the general heap.
// How much memory a document needs depends on its longest tag, up to the
// length at which the parser shortens tags, on how many different names it
// uses, and on how deeply its elements nest. Memory().HighWaterSinceReset()
// reports how much the current document has used, and Memory().HighWater()
// the most that any document has used.
//
// Used by one task at a time, and must not be destroyed from inside one of
// its own handlers.
class XmlParser {
 public:
  // How much of the document is read, and parsed, at each Step().
  static constexpr std::size_t kChunkBytes = 1024;
  // For Begin(): no limit on tags, so each step reports its whole piece.
  static constexpr std::size_t kAllTags = SIZE_MAX;
  // The least memory with which the parser reports a document in batches. The
  // parser ends a step early where the batch has less room left than the events
  // of one more piece can take, and this is half as much again.
  static constexpr std::size_t kLeastBatchBytes = XmlBatch::MostTokenBytesFor(kChunkBytes) * 3 / 2;

  // The length to which a parser with `memoryBytes` of memory shortens a tag,
  // a comment or a processing instruction (XmlTokenLimiter::Begin()).
  //
  // Expat keeps an unfinished token in a buffer that must also have room for
  // the next piece of the document. It doubles the buffer when the two do
  // not fit, and holds the old buffer and the new one while it copies. It
  // copies the values of a tag's attributes into a second block, which it
  // doubles in the same way. So a token that fits a buffer of some size can
  // need three times that size. The parser allows a buffer of a sixth of
  // its memory, rounded down to a power of two as expat's sizes are, which
  // leaves at least half of the memory for everything else: with 24,576
  // bytes, a buffer of 4,096 bytes and tokens of 2,976. The buffer is never
  // smaller than 2,048 bytes, the size at which expat allocates it.
  static constexpr std::size_t MostTokenBytesFor(std::size_t memoryBytes) noexcept {
    const std::size_t buffer = std::max<std::size_t>(std::bit_floor(memoryBytes / 6), 2048);
    return buffer - kChunkBytes - (2 * XmlTokenLimiter::kMostBytesOver);
  }

  // `memory` must stay alive, and nothing else may use it, for as long as
  // the parser lives.
  explicit XmlParser(std::span<std::uint8_t> memory) noexcept;

  XmlParser(const XmlParser&) = delete;
  XmlParser& operator=(const XmlParser&) = delete;
  ~XmlParser();

  // Sets the salt for every parser's tables of names, from that parser's next
  // Begin(), and returns the salt that it replaces. With a salt that a
  // document's author cannot guess, nobody can write a document that makes
  // those tables slow (docs/xml.md). Until a caller sets a salt, the parsers
  // use a fixed one. Call it while no other task uses a parser.
  using Salt = std::array<std::uint8_t, 16>;
  static Salt SetSalt(const Salt& salt) noexcept { return std::exchange(SaltInUse(), salt); }

  // Prepares to read a document from `source` and report it to `handler`,
  // and drops whatever document the parser was reading. Both must stay alive
  // until the parser has finished with the document. Reads nothing yet.
  //
  // `tagsPerStep` limits the tags that one Step() reports for this
  // document, counting each start tag and each end tag. A value of 0 counts
  // as 1.
  //
  // `repairs` says what the parser repairs in the document. To repair it, the
  // parser takes XmlRepairer::kMemoryBytes of its memory for the document,
  // and returns kNoMemory if it has not that much.
  //
  // `batch` is memory in which the parser keeps what a step finds until expat
  // has finished the step (Batches, above). It must stay alive, and nothing
  // else may use it, until the parser has finished with the document. The
  // parser ignores less than kLeastBatchBytes.
  //
  // Must not be called from inside one of the parser's own handlers, while
  // the parser is in the middle of a document: Begin() then returns kInUse,
  // and that document continues as before.
  [[nodiscard]] XmlStatus Begin(core::ByteSource& source, XmlHandler& handler, std::size_t tagsPerStep = kAllTags,
                                XmlRepairs repairs = XmlRepairs::kNone, std::span<std::uint8_t> batch = {}) noexcept;

  // Reads the next piece of the document and reports what is in it to the
  // handler. Returns true if there is more to do, and false once the
  // document has ended or parsing has failed: Status() reports which. Called
  // from inside one of the parser's own handlers, it does nothing and
  // returns false.
  //
  // Without a limit on tags, a step reports what is in the piece it reads,
  // plus the one tag, comment or declaration that an earlier piece started
  // and this piece completes. The parser holds nothing back for a later
  // step, except in a batch (Begin()) where the handler asks for a pause. So a step starts at most kChunkBytes / 3 + 1
  // elements, since the shortest start tag is three bytes. Expat parses a token longer than a piece again at each step
  // until the token is complete; the token must fit in the parser's memory.
  //
  // With a limit, the parser pauses expat as soon as the step has reported
  // that many tags. The next step resumes expat on the rest of the same
  // piece and reads nothing from the source, so each step either reads a
  // new piece or finishes the current one, never both. With enough memory,
  // the handler receives the same calls, with the same text in each,
  // whatever the limit. Expat allocates at each pause, so near the end of
  // its memory a limit can change whether and where the parser runs out
  // (docs/xml.md). Expat reports an empty-element tag such as `<br/>` as a
  // start and an end together, so a step that pauses at its start reports
  // one tag more than the limit.
  //
  // A step passes its piece to expat without the bytes that the parser
  // removes from a long token, so a step in the middle of one can pass
  // nothing.
  // With splitBatch, yield after reading a nonempty batch. The next step
  // delivers the same events, with the same pause points.
  // An optional deadline lets delivery yield between events. A direct
  // callback from Expat still has to finish before the parser can yield.
  [[nodiscard]] bool Step(bool splitBatch = false, const core::Deadline* deadline = nullptr) noexcept;

#ifdef BN_IMPORT_JOBS
  // Only a fresh, batched XHTML pass can lend its source to a worker.
  bool CanCapture(const core::ByteSource& source) const noexcept {
    return source_ == &source && repairing_ && batching_ && batch_.Empty() && byteOffset_ == 0 &&
           status_ == XmlStatus::kOk && !finished_ && !paused_ && !inHandler_;
  }

  // Run the producer half of a step without calling the document handler.
  // A caller that sees kReplay must discard the partial pass and start it
  // again with Step. Some documents require a direct callback from expat.
  enum class Capture : std::uint8_t { kMore, kEnd, kReplay };
  [[nodiscard]] Capture CaptureBatch(std::span<std::uint8_t> memory, XmlBatch& events) noexcept;
#endif

  // Calls Begin(), then Step() until it returns false.
  [[nodiscard]] XmlStatus Parse(core::ByteSource& source, XmlHandler& handler) noexcept;

  // Ends the parsing with kStopped. A handler may call it, and that handler
  // call is then the last: the parser reports nothing more, not even the
  // end of an element written as one tag whose start the handler was receiving.
  void Stop() noexcept;

  // Ends the current step after the tag that the handler is receiving, as if
  // the step had reached its limit on tags: the next step resumes there. A
  // handler calls it while it receives a start tag or an end tag, when its work
  // for the tag has used up the time of a step. Called between steps, it does
  // nothing. Where the parser reports the document in batches, the next step
  // reports the rest of the batch, and reads nothing.
  void PauseAfterTag() noexcept;

  XmlStatus Status() const noexcept { return status_; }
  // Whether the parser read the document to its end and found it to be XML.
  bool Finished() const noexcept { return finished_; }

  // The position that the parser has reached, or, for a document that
  // failed, where it failed. Lines count from 1; the offset is in bytes from
  // the document's start. Both are positions in the document as the parser
  // read it: neither counts the bytes that the parser removed from long
  // tokens before that position, and both count the bytes that a repair
  // added or removed.
  //
  // Where the parser reports the document in batches, ByteOffset() called from a
  // handler is the position of what the handler is receiving, as it is without
  // them. Line(), and either of them between steps, is the position that expat
  // has reached, which can be past what the handler has received.
  std::uint32_t Line() const noexcept;
  std::uint32_t ByteOffset() const noexcept;
  // For kNotWellFormed and kUnsupportedEncoding, expat's code for the error
  // (its XML_Error); 0 otherwise.
  int ErrorCode() const noexcept { return errorCode_; }

  // After the document finishes or fails, free expat and lend the caller
  // one piece of the parser's heap until the next Begin() or destruction.
  // The position and status stay available. Returns null during parsing,
  // after a previous loan or if the piece does not fit.
  [[nodiscard]] void* ScratchAfterDocument(std::size_t bytes) noexcept;

  // The parser's memory: how much it has used, and whether it ran out.
  const core::RegionHeap& Memory() const noexcept { return heap_; }

  // The length to which this parser shortens a token, and how many tokens of
  // the current document it has shortened.
  std::size_t MostTokenBytes() const noexcept { return mostTokenBytes_; }
  std::uint32_t TokensShortened() const noexcept { return limiter_.Shortened(); }

  // How many mistakes the parser has repaired in the current document.
  std::uint32_t Repairs() const noexcept { return repairing_ ? repairer_.Repairs() : 0; }

 private:
  void End() noexcept;
  bool Fail(XmlStatus status) noexcept;
  // The two parts of a step. Read() has expat read the next piece of the
  // document, or the rest of one, and returns false if that is impossible.
  // Conclude() works out from what expat returned how the document stands, and
  // returns whether there is more to do.
  bool Read() noexcept;
  bool Conclude() noexcept;
  // Pauses expat after the current token.
  void Pause() noexcept;
  // Called after each tag that expat reports: pauses expat once the step
  // has reported tagsPerStep_ tags.
  void Counted() noexcept;
  // Receives an event from expat: keeps it in the batch, or reports it at once.
  void Receive(XmlBatch::Kind kind, std::string_view text, const char* const* pairs = nullptr) noexcept;
  // Reports the events in the batch, up to where the handler stops the parser
  // or, unless `all` is true, asks for a pause.
  void ReportBatch(bool all, const core::Deadline* deadline = nullptr) noexcept;
  // Calls the handler with one event.
  void Report(XmlBatch::Kind kind, std::string_view text, const XmlAttributes& attributes) noexcept;

  // The callbacks that expat calls. `self` is the XmlParser.
  static void HandleStart(void* self, const char* name, const char** attributes) noexcept;
  static void HandleEnd(void* self, const char* name) noexcept;
  static void HandleText(void* self, const char* text, int length) noexcept;
  static void HandleEntity(void* self, const char* name, int isParameterEntity) noexcept;
  static void HandleDeclaredAttribute(void* self, const char* element, const char* name, const char* type,
                                      const char* value, int isRequired) noexcept;

  // The salt of every parser. It begins as a fixed one, which is no secret, so
  // it provides no protection, but it produces the same tables every time. It
  // is in this header so that a firmware that reads no XML can set it without
  // linking the parser.
  static Salt& SaltInUse() noexcept {
    static constinit Salt salt = {0x42, 0x69, 0x62, 0x6C, 0x69, 0x6F, 0x6E, 0x61,
                                  0x75, 0x74, 0x2D, 0x78, 0x6D, 0x6C, 0x2D, 0x31};
    return salt;
  }

  core::RegionHeap heap_;
  std::size_t mostTokenBytes_;
  XmlTokenLimiter limiter_;
  XmlRepairer repairer_;
  bool repairing_ = false;  // The current document passes through repairer_.
  XML_ParserStruct* parser_ = nullptr;
  core::ByteSource* source_ = nullptr;
  XmlHandler* handler_ = nullptr;
  XmlStatus status_ = XmlStatus::kNotStarted;
  bool finished_ = false;
  bool inHandler_ = false;  // One of the handler's functions is running.
  bool stopped_ = false;    // A handler has stopped the parser: it reports nothing more.
  bool paused_ = false;     // Expat is paused partway through a piece.
  bool pausing_ = false;    // Expat has been asked to pause in the current step.
  bool lastPiece_ = false;  // The current piece ends the document.
  std::size_t tagsPerStep_ = kAllTags;
  // Tags that the current step has reported; or one fewer than the limit,
  // where a handler has asked for a pause.
  std::size_t tagsTold_ = 0;
  // What expat has found in the current step and the handler has not received.
  XmlBatch batch_;
#ifdef BN_IMPORT_JOBS
  bool capturing_ = false;
  bool replay_ = false;
#endif
  bool batching_ = false;         // The parser reports the document in batches.
  bool reportingBatch_ = false;   // The handler is receiving an event of the batch, which is at
  std::uint32_t reportedAt_ = 0;  // this byte offset.
  bool pauseAsked_ = false;       // The handler has asked for a pause since the batch began to be reported.
  int parsed_ = 0;                // What expat returned for the current piece (its XML_Status).
  int errorCode_ = 0;
  std::uint32_t line_ = 0;
  std::uint32_t byteOffset_ = 0;
};

}  // namespace bn::epub
