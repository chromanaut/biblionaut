#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/byte_source.h"
#include "core/region_heap.h"

// The parser itself is expat's (third_party/expat), and stays behind this
// header: nothing of expat's shows through.
struct XML_ParserStruct;

// Reading XML: the files an EPUB describes itself with, and its chapters.
//
// A document is read from a ByteSource a piece at a time and never held
// whole. What is found in it is reported, as it is found, to an XmlHandler.
//
// The document is not trusted. Whatever bytes it holds, parsing ends with
// an answer; what the parser may take in memory is fixed beforehand, and
// a document that needs more is refused.
//
// What is understood: XML 1.0 as expat reads it, in UTF-8, UTF-16,
// ISO-8859-1 or US-ASCII, with everything given out as UTF-8. Names are
// given as they are written, prefix and all ("dc:title"); namespaces are
// not worked out, which also means that a book which uses a prefix it
// never declared can still be read.
//
// What is not: entities are not expanded. The five that every XML document
// has (&amp; &lt; &gt; &quot; &apos;) and numbered characters (&#160;) come
// out as the text they stand for. Of the rest:
//
//   - one the document does not declare, such as &nbsp;, is reported by
//     name for the handler to make of what it can, if the document names a
//     DTD outside itself (as XHTML's `<!DOCTYPE html PUBLIC ...>` does). In
//     a document that names none, XML calls such a reference a mistake,
//     and parsing stops there;
//   - one the document declares for itself comes out as text, as the
//     reference was written: "&me;". Since nothing is ever expanded, a
//     document cannot be made that expands without end.
//
// That is for text. The value of an attribute is given whole, so there is
// nowhere in it to report a reference by name: there, one the document
// does not declare is left out, and nothing says that it was
// (alt="caf&eacute;" in a page of XHTML arrives as "caf"). The rest is as
// in text: a mistake where the document names no DTD, and a reference the
// document declares for itself left as it was written.

namespace bn::epub {

// How parsing a document ended, or stands.
enum class XmlStatus : std::uint8_t {
  kOk = 0,               // Nothing wrong so far; at the end, a whole document was read.
  kNotStarted,           // Begin() has not been called.
  kNotWellFormed,        // The document is not XML: ErrorCode() and Line() say what and where.
  kUnsupportedEncoding,  // It is in an encoding other than the four above.
  kNoMemory,             // It needs more memory than the parser was given.
  kSourceFailed,         // The source it was being read from failed.
  kStopped,              // Stop() was called.
  kInUse,                // Begin() or Parse() was called from inside one of the parser's own handlers.
};

// The name of a status, for diagnostics: "ok", "not well-formed", ...
const char* XmlStatusName(XmlStatus status) noexcept;

// A name without its prefix: "title" for "dc:title", and "title" for
// "title".
std::string_view XmlLocalName(std::string_view name) noexcept;

// The attributes of one start tag, in the order they were written. Only
// good while the handler that was given them is running.
class XmlAttributes {
 public:
  // `pairs`: name, value, name, value, ..., ended by a null. Null for none.
  explicit XmlAttributes(const char* const* pairs) noexcept;

  std::size_t Count() const noexcept { return count_; }
  // The name and the value of the `index`-th. `index` must be below Count().
  std::string_view Name(std::size_t index) const noexcept;
  std::string_view Value(std::size_t index) const noexcept;

  // The value of the attribute written with exactly this name. False,
  // leaving `value` alone, if there is none.
  bool Find(std::string_view name, std::string_view& value) const noexcept;

 private:
  const char* const* pairs_;
  std::size_t count_ = 0;
};

// What is told of a document as it is read. Text is UTF-8, and only good
// while the call is running.
class XmlHandler {
 public:
  virtual void OnStartElement(std::string_view name, const XmlAttributes& attributes) noexcept = 0;
  virtual void OnEndElement(std::string_view name) noexcept = 0;

  // Text between tags. A run of text may come in any number of pieces,
  // cut anywhere but inside a character.
  virtual void OnText(std::string_view text) noexcept = 0;

  // A reference to an entity that was not expanded, such as &nbsp;: its
  // name, without the & and the ;. See the top of this file for when.
  virtual void OnEntity(std::string_view name) noexcept = 0;

 protected:
  ~XmlHandler() = default;  // Never destroyed through the interface.
};

// Parses one document at a time. It can be used for one after another.
//
// Everything it needs while parsing comes out of the memory it is given
// when it is made: nothing comes from the general heap. How much a
// document needs depends on its longest tag and on how deep its elements
// go. Memory().HighWaterSinceReset() says how much the document in hand
// has used, and Memory().HighWater() the most any has.
//
// Used by one task at a time, and not destroyed from inside one of its own
// handlers.
class XmlParser {
 public:
  // How much of the document is read, and parsed, at each Step().
  static constexpr std::size_t kChunkBytes = 1024;
  // For Begin(): no limit on tags, so each step reports all of its piece.
  static constexpr std::size_t kAllTags = SIZE_MAX;

  // `memory` must stay alive, and be left alone, as long as the parser is.
  explicit XmlParser(std::span<std::uint8_t> memory) noexcept;

  XmlParser(const XmlParser&) = delete;
  XmlParser& operator=(const XmlParser&) = delete;
  ~XmlParser();

  // The salt for the parser's tables of names. With a salt that a
  // document's author cannot guess, a document cannot be written to make
  // those tables slow. Until one is set, a fixed one is used. Takes effect
  // at the next Begin().
  void SetSalt(const std::array<std::uint8_t, 16>& salt) noexcept { salt_ = salt; }

  // Gets ready to read a document from `source` and tell `handler` of it,
  // dropping whatever document was being read. Both must stay alive until
  // the document is done with. Reads nothing yet.
  //
  // `tagsPerStep` limits the tags that one Step() reports for this
  // document, counting each start tag and each end tag. A value of 0 counts
  // as 1.
  //
  // Not from inside one of the parser's own handlers, where the parser is
  // part way through a document: that is refused with kInUse, and the
  // document goes on as it was.
  [[nodiscard]] XmlStatus Begin(core::ByteSource& source, XmlHandler& handler,
                                std::size_t tagsPerStep = kAllTags) noexcept;

  // Reads the next piece of the document and tells the handler what is in
  // it. Returns true if there is more to do, false once the document has
  // ended or parsing has failed: Status() says which. From inside one of
  // the parser's own handlers it does nothing, and returns false.
  //
  // Without a limit on tags, a step reports what is in the piece it reads,
  // plus the one tag, comment or declaration that an earlier piece started
  // and this piece completes. The parser holds nothing back for a later
  // step, so a step starts at most kChunkBytes / 3 + 1 elements, since the
  // shortest start tag is three bytes. Expat parses a token longer than a
  // piece again at each step until the token is complete; the token must
  // fit in the parser's memory.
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
  [[nodiscard]] bool Step() noexcept;

  // Begin(), and Step() until there is no more.
  [[nodiscard]] XmlStatus Parse(core::ByteSource& source, XmlHandler& handler) noexcept;

  // Ends the parsing, with kStopped. May be called from inside a handler,
  // which is then the last to be called: nothing more is told, not even
  // the end of an element written as one tag whose beginning the handler
  // was being told of.
  void Stop() noexcept;

  XmlStatus Status() const noexcept { return status_; }
  // The document was read to its end and is XML.
  bool Finished() const noexcept { return finished_; }

  // Where the parser has got to: for a document that failed, where. Lines
  // are counted from 1; the offset is in bytes from the document's start.
  std::uint32_t Line() const noexcept;
  std::uint32_t ByteOffset() const noexcept;
  // For kNotWellFormed and kUnsupportedEncoding, expat's number for what
  // was wrong (its XML_Error); 0 otherwise.
  int ErrorCode() const noexcept { return errorCode_; }

  // The parser's memory: how much it has used, and whether it ran out.
  const core::RegionHeap& Memory() const noexcept { return heap_; }

 private:
  void End() noexcept;
  bool Fail(XmlStatus status) noexcept;
  // Called after the handler receives each tag: pauses expat once the step
  // has reported tagsPerStep_ tags.
  void Counted() noexcept;

  // What expat calls. `self` is the XmlParser.
  static void HandleStart(void* self, const char* name, const char** attributes) noexcept;
  static void HandleEnd(void* self, const char* name) noexcept;
  static void HandleText(void* self, const char* text, int length) noexcept;
  static void HandleEntity(void* self, const char* name, int isParameterEntity) noexcept;

  core::RegionHeap heap_;
  XML_ParserStruct* parser_ = nullptr;
  core::ByteSource* source_ = nullptr;
  XmlHandler* handler_ = nullptr;
  XmlStatus status_ = XmlStatus::kNotStarted;
  bool finished_ = false;
  bool inHandler_ = false;  // One of the handler's functions is running.
  bool stopped_ = false;    // A handler has stopped the parser: no more is to be told.
  bool paused_ = false;     // Expat is paused partway through a piece, at the tag limit.
  bool lastPiece_ = false;  // The current piece ends the document.
  std::size_t tagsPerStep_ = kAllTags;
  std::size_t tagsTold_ = 0;  // Tags that the current step has reported.
  int errorCode_ = 0;
  std::uint32_t line_ = 0;
  std::uint32_t byteOffset_ = 0;
  std::array<std::uint8_t, 16> salt_;
};

}  // namespace bn::epub
