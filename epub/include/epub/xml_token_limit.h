#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// Shortens the tokens of an XML document that are too long for expat's memory,
// so that one long `alt` text does not end a chapter. docs/xml.md (Long tokens)
// explains why expat needs this.
//
// The limiter reads the document's bytes before expat does, and removes some:
//
//   - A comment or a processing instruction that reaches the limit loses its end.
//   - An attribute's value loses its end if it is longer than MostValueBytes(),
//     or if its tag reaches the limit.
//   - A start tag that reaches the limit loses the attributes and the white space
//     that follow. It keeps the "/" of an empty-element tag.
//
// It cuts a value between two characters, and never inside a reference such as
// `&amp;`. Everything else passes byte for byte, including text of any length.
//
// It does not shorten the names of elements and attributes, the declarations of
// a DOCTYPE, a processing instruction that is the document's first token (as
// the XML declaration is), or a UTF-16 document.
//
// The limiter follows XML's grammar only to find where tokens begin and end. It
// does not report mistakes, and can remove one with the bytes that it drops.
//
// It allocates nothing, and examines each byte at most twice.

namespace bn::epub {

class XmlTokenLimiter {
 public:
  // The lowest limit. Begin() raises a lower one to this.
  static constexpr std::size_t kLeastTokenBytes = 64;
  // How many bytes longer than the limit a shortened token can be: it includes
  // the rest of a character or a reference, and the token's end.
  static constexpr std::size_t kMostBytesOver = 48;

  // Prepares for a new document, and sets the limit of a token, counted from
  // its "<". A shortened token is at most kMostBytesOver bytes longer, unless
  // it is a tag with long names.
  void Begin(std::size_t mostTokenBytes) noexcept;

  // Shortens the next piece of the document in place: moves the bytes that it
  // keeps to the start of `piece`, and returns how many there are. The result
  // for a document does not depend on how the caller divides it into pieces.
  [[nodiscard]] std::size_t Shorten(std::span<std::uint8_t> piece) noexcept;

  // The limits for a token, and for an attribute's value, which is a third of
  // the first.
  std::size_t MostTokenBytes() const noexcept { return mostTokenBytes_; }
  std::size_t MostValueBytes() const noexcept { return mostValueBytes_; }

  // How many tokens of the current document the limiter shortened.
  std::uint32_t Shortened() const noexcept { return shortened_; }

 private:
  enum class State : std::uint8_t {
    kText,                // Between tokens.
    kSubset,              // Between the declarations of a DOCTYPE's internal subset.
    kWhole,               // In a UTF-16 document, which passes unchanged.
    kOpen,                // After "<".
    kBang,                // After "<!".
    kBangDash,            // After "<!-".
    kComment,             // In a comment.
    kCommentDropped,      // In a comment, after the cut.
    kInstruction,         // In a processing instruction.
    kInstructionDropped,  // In a processing instruction, after the cut.
    kCdata,               // In a CDATA section.
    kDeclaration,         // In a DOCTYPE, or in a declaration of its subset.
    kDeclarationValue,    // In a quoted string of a declaration.
    kTagName,             // In the element's name of a tag.
    kTagSpace,            // In a tag, between attributes.
    kTagAttribute,        // In a tag, from an attribute's name to its value.
    kValue,               // In an attribute's value.
    kValueDropped,        // In an attribute's value, after the cut.
    kTagDropped,          // In a tag, after the cut.
    kTagDroppedValue,     // In an attribute's value, in a tag after the cut.
  };

  // Processes the run of bytes at the start of `bytes` that the limiter keeps:
  // text, a name, a value, or a comment. Returns its length. This is faster
  // than a call to Take() for each byte.
  std::size_t TakePlain(std::span<const std::uint8_t> bytes) noexcept;
  // Processes the next byte of the document. Returns whether the limiter keeps
  // a byte for it. That byte is in `byte`, and can differ from the document's.
  bool Take(std::uint8_t& byte) noexcept;
  // Returns the length of the tag at the start of `bytes`, or 0 if its end is
  // missing or it may be long enough to reach a limit.
  std::size_t WholeTag(std::span<const std::uint8_t> bytes) const noexcept;
  // Begins an attribute's value, after the quotation mark `quote`.
  void BeginValue(std::uint8_t quote) noexcept;
  // Take() for a byte of a declaration, of a tag between attributes, and of a
  // value.
  bool TakeInDeclaration(std::uint8_t byte) noexcept;
  bool TakeBetweenAttributes(std::uint8_t byte) noexcept;
  bool TakeInValue(std::uint8_t byte) noexcept;
  // Counts a byte of the current token that the limiter keeps. Returns true.
  bool Keep() noexcept;
  bool AtLimit() const noexcept { return tokenBytes_ >= mostTokenBytes_; }
  // Returns whether `byte` is the rest of a character whose first byte the
  // limiter kept. Counts such bytes in tail_.
  bool ContinuesCharacter(std::uint8_t byte) noexcept;
  // Ends the current token.
  void End() noexcept;
  // Counts the current token as shortened, unless it is already counted.
  void Cut() noexcept;

  State state_ = State::kText;
  bool inSubset_ = false;       // Whether the limiter is in a DOCTYPE's internal subset.
  bool first_ = true;           // True until the document's first token begins.
  bool whole_ = false;          // Whether the current token is the first, and passes at any length.
  bool cut_ = false;            // Whether the limiter has shortened the current token.
  bool inReference_ = false;    // In a value: whether after "&" and before its ";".
  bool slashKept_ = false;      // Whether the limiter has kept a "/" after it cut the tag.
  std::uint8_t seen_ = 0;       // How many of the document's first two bytes have arrived.
  std::uint8_t firstByte_ = 0;  // The first of those bytes.
  std::uint8_t quote_ = 0;      // The quotation mark that ends the current string.
  std::uint8_t run_ = 0;        // How many bytes of the token's end have arrived: of "-->", "?>", or "]]>".
  std::uint8_t owed_ = 0;       // How many bytes of the token's end the limiter must still write after a cut.
  std::uint8_t tail_ = 0;       // How many bytes the limiter has kept after the limit, to complete a character.
  std::uint8_t reference_ = 0;  // The length of the current reference.
  std::size_t tokenBytes_ = 0;  // How many bytes of the current token the limiter has kept, up to the limit.
  std::size_t valueBytes_ = 0;  // How many bytes of the current value the limiter has kept.
  std::size_t mostTokenBytes_ = kLeastTokenBytes;
  std::size_t mostValueBytes_ = kLeastTokenBytes / 3;
  std::uint32_t shortened_ = 0;
};

}  // namespace bn::epub
