#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

// Repairs the mistakes that books commonly make in the XHTML of a chapter, so
// that the XML parser reads on where a browser would, instead of ending the
// chapter at the first of them (epub/xml.h, XmlRepairs::kHtml).
//
// The repairer reads the document's bytes before the parser does, and writes
// the document that the parser receives. It changes nothing in a document that
// is XML: such a document passes byte for byte, with one exception, below. In
// a document that is not, it repairs these mistakes:
//
//   - An end tag that closes an element other than the one that is open. Where
//     an element further out has that name, the repairer closes the elements
//     inside it first, as a browser does with a tag closed out of turn
//     (`<b><i>x</b></i>`); where none has, it drops the end tag. A name that
//     differs only in the case of its letters matches (`<P>x</p>`).
//   - An element that is still open at the document's end, which the repairer
//     closes there.
//   - An element that HTML defines as empty, written without its slash
//     (`<br>`, `<img src="a.png">`, `<link rel=...>`): the repairer makes it
//     an empty-element tag, unless an end tag for it follows, with nothing
//     but white space between. So the exception: text inside such an element
//     (`<br>text</br>`) comes out after it.
//   - A reference to a character by an HTML name, such as `&nbsp;`, in a
//     document that names no DTD and declares no entities of its own, where
//     XML's rules make it an error: the repairer writes the character's number
//     in its place (`&#160;`), or, for a name that HTML does not define, writes
//     the reference as text (`&amp;name;`). In a document that names a DTD,
//     the parser reports such a name to its handler, and the repairer leaves
//     it alone.
//   - An `&` that begins no reference (`AT&T`, `a.html?x=1&y=2`), and an `&`
//     followed by a name with no `;`: the repairer writes `&amp;`. It adds a
//     missing `;` to a numeric reference with at least one digit. A number
//     outside XML's allowed characters (`&#0;`) becomes U+FFFD.
//   - A `<` that begins no tag (`a < b`), in text or in an attribute's value:
//     the repairer writes `&lt;`. A `>` after `]]` in text becomes `&gt;`.
//   - An attribute's value without quotation marks (`align=center`), or with
//     no value at all (`nowrap`), and no white space between two attributes:
//     the repairer adds the marks, an empty value, or the space.
//   - Two dashes inside a comment, which XML forbids: the repairer puts a
//     space between them.
//   - Anything after the document's root element but white space, comments
//     and processing instructions: the repairer drops it.
//   - A character that XML forbids (a control character other than a tab, a
//     line feed and a carriage return), which the repairer drops; and, in a
//     document in UTF-8, a byte that is not UTF-8, and the noncharacters
//     U+FFFE and U+FFFF, each of which becomes U+FFFD.
//   - A comment, a CDATA section or a processing instruction left open at the
//     document's end, which the repairer closes.
//
// What the repairer does not repair: a name that is not a name, a mistake in
// a DOCTYPE or in an XML declaration, an attribute written twice, an encoding
// that the parser does not read, and a document in UTF-16, which passes
// unchanged. A mistake that it does not repair still ends the document in the
// parser.
//
// To close the elements that are open, the repairer keeps their names: of the
// outermost kMostOpen elements, as long as their names fit in kNameBytes and
// none is longer than kMostName. Past that, it closes no element whose name it
// did not keep, and passes each end tag there unchanged.
//
// The caller provides kMemoryBytes of memory. The repairer reads into part of
// it, Room(), and writes the repaired document a piece at a time into the
// caller's buffer, Write(). Each call to Write() examines each byte that it
// takes from the input once, and writes no more than its buffer holds. Used by
// one task at a time.

namespace bn::epub {

class XmlRepairer {
 public:
  // How much of the document the repairer holds: as much as the parser reads
  // at once (XmlParser::kChunkBytes).
  static constexpr std::size_t kInputBytes = 1024;
  // The room for the names of the open elements, how many it keeps, and the
  // longest name it keeps.
  static constexpr std::size_t kNameBytes = 384;
  static constexpr std::size_t kMostOpen = 64;
  static constexpr std::size_t kMostName = 64;
  // The room for bytes that the repairer holds while it decides what they are
  // (an end tag, a reference, the white space after an empty element), and
  // for what it has decided to write and has not written yet.
  static constexpr std::size_t kHoldBytes = 96;
  static constexpr std::size_t kPendingBytes = 128;
  static constexpr std::size_t kMemoryBytes = kInputBytes + kNameBytes + kMostOpen + kHoldBytes + kPendingBytes;

  // The longest repaired document for a document of `bytes` bytes: six bytes
  // for each of its bytes (a `"` in a value without quotation marks becomes
  // `&quot;`), and the end tags that close the elements still open at its end.
  static constexpr std::size_t MostWrittenFor(std::size_t bytes) noexcept {
    return (6 * bytes) + kNameBytes + (3 * kMostOpen);
  }

  // Prepares for a new document, in `memory`, which holds kMemoryBytes and
  // stays untouched by anything else until the document ends.
  void Begin(std::span<std::uint8_t> memory) noexcept;

  // The room into which the caller reads the next piece of the document: the
  // part of the input after what is left of the pieces before, empty while
  // the input is full and once the document has ended. The caller reads into
  // the room only when it is not empty, and then reports how many bytes it
  // read into it, and 0 at the document's end.
  [[nodiscard]] std::span<std::uint8_t> Room() noexcept;
  void Received(std::size_t bytes) noexcept;

  // Writes the next bytes of the repaired document into `out`, as many as
  // fit and as far as the input it holds goes, and returns how many it wrote.
  [[nodiscard]] std::size_t Write(std::span<std::uint8_t> out) noexcept;

  // Whether the document has ended and the repairer has written all of it.
  bool Finished() const noexcept;

  // How many mistakes the repairer has repaired in the current document.
  std::uint32_t Repairs() const noexcept { return repairs_; }

 private:
  // Where in the document the repairer is.
  enum class Where : std::uint8_t {
    kProlog,   // Before the root element.
    kContent,  // Inside it.
    kEpilog,   // After it.
    kJunk,     // After something that may not follow it: the rest is dropped.
  };
  // What the repairer is reading.
  enum class State : std::uint8_t {
    kWhole,               // A document in UTF-16: every byte passes.
    kText,                // Between tokens.
    kOpen,                // After a "<" that it holds.
    kBang,                // After "<!".
    kBangDash,            // After "<!-".
    kCdataStart,          // After "<![", up to "CDATA[".
    kComment,             // In a comment.
    kCdata,               // In a CDATA section.
    kInstruction,         // In a processing instruction.
    kDeclaration,         // In a declaration that is neither of those (`<!DOCTYPE`, `<!ELEMENT`).
    kDeclarationString,   // In a quoted string of one.
    kSubset,              // In a DOCTYPE's internal subset, between declarations.
    kStartName,           // In a start tag, in the element's name.
    kStartSpace,          // In a start tag, between attributes.
    kStartSlash,          // After a "/" in a start tag, which it holds.
    kAttributeName,       // In an attribute's name.
    kAfterAttributeName,  // After it, before "=".
    kAfterEquals,         // After "=", before the value.
    kValue,               // In a quoted value.
    kAfterValue,          // After a value's closing quotation mark.
    kUnquoted,            // In a value that had no quotation marks.
    kUnquotedSlash,       // A "/" in such a value, until the next byte tells whether it begins "/>".
    kEmptyHeld,           // After an empty element's ">", which it holds with the white space after it.
    kEndTag,              // In an end tag's name, which it holds.
    kEndTagSpace,         // After it, before ">".
    kEndTagPassed,        // In an end tag too long to hold, which passes.
    kReference,           // After an "&", which it holds with what follows.
    kLongNumber,          // A numeric reference whose "&#" and leading zeros it has written.
  };

  void Take(std::uint8_t byte) noexcept;
  // Takes, as Take() would, a run of at most `most` bytes of the names and the
  // white space in tags, and returns whether it took any.
  bool TakeRun(std::size_t most) noexcept;
  // The character layer: a byte of input, before the repairer's other rules.
  void TakeByte(std::uint8_t byte) noexcept;
  void Replacement() noexcept;
  // The token layer: one byte of a character that XML allows.
  void Token(std::uint8_t byte) noexcept;
  bool TokenStep(std::uint8_t byte) noexcept;  // Returns false to take the same byte again.
  bool InText(std::uint8_t byte) noexcept;
  bool InOpen(std::uint8_t byte) noexcept;
  bool InTag(std::uint8_t byte) noexcept;
  bool InEndTag(std::uint8_t byte) noexcept;
  bool InReference(std::uint8_t byte) noexcept;
  void EndNumber() noexcept;
  bool InMarkup(std::uint8_t byte) noexcept;
  // A start tag's ">" or "/>": `empty` for the second.
  void EndStartTag(bool empty) noexcept;
  bool EndsTopElement() const noexcept;
  void ResolveEndTag() noexcept;
  // An empty element whose ">" the repairer holds turns out to have no end
  // tag: writes "/>" and the white space held after it.
  void CloseEmpty() noexcept;
  // Supplies a missing ";" for a number, or escapes the "&" otherwise.
  void NotReference() noexcept;
  // The held "</..." is no end tag: writes it as text.
  void NotEndTag() noexcept;
  void EndOfDocument() noexcept;

  // The open elements whose names the repairer keeps.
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

  // The memory: the input, the names of the open elements and their lengths,
  // what the repairer holds, and what it has still to write.
  std::uint8_t* input_ = nullptr;
  std::uint8_t* names_ = nullptr;
  std::uint8_t* lengths_ = nullptr;
  std::uint8_t* hold_ = nullptr;
  std::uint8_t* pending_ = nullptr;
  std::size_t inSize_ = 0;
  std::size_t inAt_ = 0;
  std::size_t pendingSize_ = 0;
  std::size_t pendingAt_ = 0;
  // While Write() runs, the caller's buffer, which what the repairer decides
  // to write goes straight into while nothing waits in the pending bytes.
  std::uint8_t* out_ = nullptr;
  std::size_t outSize_ = 0;
  std::size_t outAt_ = 0;
  std::size_t holdSize_ = 0;
  bool ended_ = false;     // The caller has reported the document's end,
  bool finished_ = false;  // and the repairer has taken all of its input.

  State state_ = State::kText;
  State resume_ = State::kText;  // Where a reference returns to.
  Where where_ = Where::kProlog;
  // The character layer: how many of the document's first two bytes have
  // arrived, and the first; whether the document is in UTF-8; and the bytes of
  // a character in progress.
  std::uint8_t seen_ = 0;
  std::uint8_t firstByte_ = 0;
  bool utf8_ = true;
  bool firstToken_ = true;    // No token of the document has begun yet.
  bool declaration_ = false;  // The first token is a processing instruction, which the repairer holds a copy of.
  std::array<std::uint8_t, 4> sequence_{};
  std::uint8_t sequenceSize_ = 0;
  std::uint8_t sequenceNeeds_ = 0;
  // A DOCTYPE: whether the document has one with an external identifier, or
  // with an internal subset; and where the repairer is in it.
  bool external_ = false;
  bool subset_ = false;
  bool inDoctype_ = false;
  std::uint8_t doctypePart_ = 0;
  // In the internal subset: whether in a declaration, a comment or a
  // processing instruction, and how much of "<!--" has arrived (0 to 3).
  bool inSubset_ = false;
  bool subsetComment_ = false;
  bool subsetInstruction_ = false;
  std::uint8_t subsetOpen_ = 0;
  std::uint8_t quote_ = 0;
  std::uint8_t run_ = 0;   // Of "-->", "]]>", "?>", "]]" in text, or "CDATA[".
  bool dash_ = false;      // In a comment, the byte before was a "-".
  bool dashHeld_ = false;  // In a comment, a second "-" is held.
  // The open elements: how many there are, how many of them have their names
  // kept, and the bytes those names use; and the start tag being read.
  std::size_t depth_ = 0;
  std::size_t kept_ = 0;
  std::size_t used_ = 0;
  std::size_t nameLength_ = 0;
  bool nameKept_ = false;
  bool emptyHeld_ = false;     // An empty element's ">" is held at the start of hold_,
  std::size_t emptyTail_ = 0;  // with the white space after it: this many bytes.
  std::size_t closings_ = 0;   // End tags to write for the open elements, innermost first.
  std::uint32_t repairs_ = 0;
};

}  // namespace bn::epub
