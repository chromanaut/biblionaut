#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

// Repairs the mistakes that books commonly make in the XHTML of a chapter, so
// that the XML parser reads past them as a browser does (XmlRepairs::kHtml,
// epub/xml.h). docs/xml.md (Repairs) lists the repairs and the mistakes that
// remain.
//
// The repairer reads the document's bytes before expat does, and writes the
// document that expat reads. A well-formed document passes byte for byte,
// unless an element that HTML defines as empty has content (`<br>text</br>`).
// The repairer then puts the content after the element.
//
// To close elements, the repairer keeps the names of the outermost kMostOpen
// open elements. It stops at the first name that is longer than kMostName, or
// that does not fit in the rest of kNameBytes. Inside elements that are nested
// deeper, it closes no element, and passes each end tag unchanged.
//
// To use it, call Begin(), and then repeat: read the document into Room(),
// report the length with Received(), and call Write(), until Finished() returns
// true.
//
// Used by one task at a time.

namespace bn::epub {

class XmlRepairer {
 public:
  // How much of the document the repairer holds: XmlParser::kChunkBytes.
  static constexpr std::size_t kInputBytes = 1024;
  // The space for the names of the open elements, the most names, and the
  // longest name.
  static constexpr std::size_t kNameBytes = 384;
  static constexpr std::size_t kMostOpen = 64;
  static constexpr std::size_t kMostName = 64;
  // The space for the bytes that the repairer holds until it knows what they
  // are (an end tag, a reference, or the white space after an empty element),
  // and for its output that did not fit into the caller's buffer.
  static constexpr std::size_t kHoldBytes = 96;
  static constexpr std::size_t kPendingBytes = 128;
  static constexpr std::size_t kMemoryBytes = kInputBytes + kNameBytes + kMostOpen + kHoldBytes + kPendingBytes;

  // Returns the length of the longest repaired document for a document of
  // `bytes` bytes. One byte can become six, because a `"` in a value without
  // quotation marks becomes `&quot;`. The end tags for the open elements come
  // after that.
  static constexpr std::size_t MostWrittenFor(std::size_t bytes) noexcept {
    return (6 * bytes) + kNameBytes + (3 * kMostOpen);
  }

  // Prepares for a new document. `memory` needs kMemoryBytes, and nothing else
  // may use it until the document ends. If it is smaller, the repaired document
  // is empty.
  void Begin(std::span<std::uint8_t> memory) noexcept;

  // Returns the space for the next piece of the document. It is empty if the
  // input is full, or after the document has ended. If it is not empty, read
  // into it, and pass the number of bytes to Received(), or 0 at the document's
  // end.
  [[nodiscard]] std::span<std::uint8_t> Room() noexcept;
  void Received(std::size_t bytes) noexcept;

  // Writes the next bytes of the repaired document into `out`, until `out` is
  // full or the repairer needs more input. Returns how many bytes it wrote.
  [[nodiscard]] std::size_t Write(std::span<std::uint8_t> out) noexcept;

  // Returns whether the document has ended, and the repairer has written all of
  // it.
  bool Finished() const noexcept;

  // How many mistakes the repairer repaired in the current document.
  std::uint32_t Repairs() const noexcept { return repairs_; }

 private:
  // The position in the document.
  enum class Where : std::uint8_t {
    kProlog,   // Before the root element.
    kContent,  // Inside the root element.
    kEpilog,   // After the root element.
    kJunk,     // After something that may not follow the root element. The repairer drops the rest.
  };
  // The part of the document that the repairer is reading. "Held" bytes are in
  // hold_, and not yet written.
  enum class State : std::uint8_t {
    kWhole,               // A UTF-16 document, which passes unchanged.
    kText,                // Between tokens.
    kOpen,                // After a "<", which is held.
    kBang,                // After "<!".
    kBangDash,            // After "<!-".
    kCdataStart,          // After "<![", up to "CDATA[".
    kComment,             // In a comment.
    kCdata,               // In a CDATA section.
    kInstruction,         // In a processing instruction.
    kDeclaration,         // In another declaration (`<!DOCTYPE`, `<!ELEMENT`).
    kDeclarationString,   // In a quoted string of a declaration.
    kSubset,              // In a DOCTYPE's internal subset, between declarations.
    kStartName,           // In the element's name of a start tag.
    kStartSpace,          // In a start tag, between attributes.
    kStartSlash,          // After a "/" in a start tag, which the repairer has not written yet.
    kAttributeName,       // In an attribute's name.
    kAfterAttributeName,  // After an attribute's name, before the "=".
    kAfterEquals,         // After "=", before the value.
    kValue,               // In a quoted value.
    kAfterValue,          // After a value's closing quotation mark.
    kUnquoted,            // In a value without quotation marks.
    kUnquotedSlash,       // After a "/" in such a value. The next byte shows whether it begins "/>".
    kEmptyHeld,           // After the ">" of an empty element. The ">" and the white space after it are held.
    kEndTag,              // In an end tag's name. The tag is held.
    kEndTagSpace,         // After the name of an end tag, before the ">".
    kEndTagPassed,        // In an end tag that is too long to hold, and passes unchanged.
    kReference,           // After an "&". The reference is held.
    kLongNumber,          // In a numeric reference that is too long to hold. Its "&#" and leading zeros are written.
  };

  void Take(std::uint8_t byte) noexcept;
  // Does the work of Take() for a run of at most `most` bytes in a tag's names
  // and white space. Returns false if there is no such run.
  bool TakeRun(std::size_t most) noexcept;
  // The first layer, which decodes characters: passes each character that XML
  // allows to Token(), and drops or replaces any other.
  void TakeByte(std::uint8_t byte) noexcept;
  void Replacement() noexcept;
  // The second layer, which repairs markup. `byte` is part of a character that
  // XML allows.
  void Token(std::uint8_t byte) noexcept;
  bool TokenStep(std::uint8_t byte) noexcept;  // Returns false if the new state must process the same byte again.
  bool InText(std::uint8_t byte) noexcept;
  bool InOpen(std::uint8_t byte) noexcept;
  bool InTag(std::uint8_t byte) noexcept;
  bool InEndTag(std::uint8_t byte) noexcept;
  bool InReference(std::uint8_t byte) noexcept;
  void EndNumber() noexcept;
  bool InMarkup(std::uint8_t byte) noexcept;
  // Ends a start tag at ">", or, if `empty` is true, at "/>".
  void EndStartTag(bool empty) noexcept;
  bool EndsTopElement() const noexcept;
  void ResolveEndTag() noexcept;
  // Ends the held empty element, which has no end tag: writes "/>" and the
  // white space after it.
  void CloseEmpty() noexcept;
  // Writes the held reference as a number with its missing ";", or as text
  // after "&amp;".
  void NotReference() noexcept;
  // Writes the held "</" and what follows as text, because it is not an end
  // tag.
  void NotEndTag() noexcept;
  void EndOfDocument() noexcept;

  // The open elements whose names the repairer has.
  bool IsEmptyElement() const noexcept;
  void Pop() noexcept;
  void CloseTop() noexcept;

  void Emit(std::uint8_t byte) noexcept;
  void Emit(const char* text) noexcept;
  void EmitHeld(std::size_t from) noexcept;
  void Hold(std::uint8_t byte) noexcept {
    hold_[holdSize_] = byte;
    ++holdSize_;
  }
  void Repaired() noexcept { ++repairs_; }

  // The parts of the caller's memory: the input, the names of the open
  // elements, the lengths of the names, the held bytes, and the output that did
  // not fit.
  std::uint8_t* input_ = nullptr;
  std::uint8_t* names_ = nullptr;
  std::uint8_t* lengths_ = nullptr;
  std::uint8_t* hold_ = nullptr;
  std::uint8_t* pending_ = nullptr;
  std::size_t inSize_ = 0;
  std::size_t inAt_ = 0;
  std::size_t pendingSize_ = 0;
  std::size_t pendingAt_ = 0;
  // The buffer of the caller of Write(). Output goes straight into it, unless
  // earlier output is waiting in pending_.
  std::uint8_t* out_ = nullptr;
  std::size_t outSize_ = 0;
  std::size_t outAt_ = 0;
  std::size_t holdSize_ = 0;
  bool ended_ = false;     // Whether the caller has reported the document's end.
  bool finished_ = false;  // Whether the repairer has also processed all of its input.

  State state_ = State::kText;
  State resume_ = State::kText;  // The state after the current reference.
  Where where_ = Where::kProlog;
  // The first layer: how many of the document's first two bytes have arrived,
  // the first of them, whether the document is UTF-8, and the bytes of an
  // unfinished character.
  std::uint8_t seen_ = 0;
  std::uint8_t firstByte_ = 0;
  bool utf8_ = true;
  bool firstToken_ = true;  // True until the document's first token begins.
  // Whether the current token may be the XML declaration. hold_ has a copy of
  // one field of it.
  bool declaration_ = false;
  std::array<std::uint8_t, 4> sequence_{};
  std::uint8_t sequenceSize_ = 0;
  std::uint8_t sequenceNeeds_ = 0;
  // Whether the document's DOCTYPE has an external identifier, or an internal
  // subset, and the position in the DOCTYPE.
  bool external_ = false;
  bool subset_ = false;
  bool inDoctype_ = false;
  std::uint8_t doctypePart_ = 0;
  // In the internal subset: whether in a declaration, a comment, or a
  // processing instruction, and how many bytes of "<!--" have arrived (0 to 3).
  bool inSubset_ = false;
  bool subsetComment_ = false;
  bool subsetInstruction_ = false;
  std::uint8_t subsetOpen_ = 0;
  std::uint8_t quote_ = 0;
  std::uint8_t run_ = 0;   // How many bytes have arrived of "-->", "]]>", "?>", "]]" in text, or "CDATA[".
  bool dash_ = false;      // In a comment: whether the last byte was a "-".
  bool dashHeld_ = false;  // In a comment: whether a second "-" waits to be written.
  // How many elements are open, how many of them have a name in names_, and the
  // length of those names. Then the start tag that the repairer is reading: the
  // length of its name, and whether names_ has the name.
  std::size_t depth_ = 0;
  std::size_t kept_ = 0;
  std::size_t used_ = 0;
  std::size_t nameLength_ = 0;
  bool nameKept_ = false;
  bool emptyHeld_ = false;     // Whether hold_ begins with the ">" of an empty element.
  std::size_t emptyTail_ = 0;  // The length of that ">" and the white space after it.
  std::size_t closings_ = 0;   // How many end tags the repairer must still write, for the innermost elements first.
  std::uint32_t repairs_ = 0;
};

}  // namespace bn::epub
