#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// Shortens the tokens of an XML document that are too long for the parser to
// hold.
//
// The XML parser must hold a whole tag, comment or processing instruction in
// its memory before it reports the token (epub/xml.h). Without the limiter, one
// token longer than that memory ends the document with kNoMemory, and
// everything after the token is lost: one long `alt` text costs the rest of
// its chapter. The limiter reads the document's bytes before the parser does,
// and removes bytes from a token that is too long, so that what remains is a
// shorter token of the same kind:
//
//   - a comment or a processing instruction loses its end;
//   - an attribute's value loses its end, when the value alone is too long
//     (MostValueBytes()) or when its tag has reached the limit;
//   - a start tag that has reached the limit loses the attributes and the
//     white space that follow.
//     It keeps the "/" of an empty-element tag.
//
// The limiter cuts a value between two characters, and never inside a
// reference such as `&amp;`. It changes nothing else: text and CDATA sections
// can be any length, and a document with no long token passes unchanged, byte
// for byte.
//
// What the limiter does not shorten:
//
//   - an element's name or an attribute's name, and the declarations of a
//     DOCTYPE. A document with one of these longer than the parser's memory
//     still ends with kNoMemory;
//   - a processing instruction that is the document's first token, as the
//     XML declaration is: the parser needs all of the declaration;
//   - anything in a UTF-16 document, which passes unchanged. The limiter reads
//     bytes as ASCII, as UTF-8, ISO-8859-1 and US-ASCII write the characters of
//     markup.
//
// The limiter follows the grammar of XML only as far as it needs to find where
// tokens begin and end: inside a tag, for example, a quotation mark begins a
// value wherever it is, and the first ">" outside a value ends the tag. In a
// document that is XML, it finds what the parser finds. A document that is
// not XML still fails in the parser, at the first mistake that the limiter
// passes on. The limiter can remove a mistake: the parser accepts a document
// whose only mistakes are in the bytes that the limiter removed. Where a
// DOCTYPE declares a default for an attribute, an element whose attribute the
// limiter dropped gets the default.
//
// The limiter allocates nothing, and examines each byte at most twice.

namespace bn::epub {

class XmlTokenLimiter {
 public:
  // The least limit that Begin() accepts; it raises a lower one to this.
  static constexpr std::size_t kLeastTokenBytes = 64;
  // The most bytes by which a shortened token can exceed the limit: the rest
  // of a character or a reference that the limit fell inside, and the token's
  // end.
  static constexpr std::size_t kMostBytesOver = 48;

  // Prepares for a new document, whose tokens the limiter shortens to about
  // `mostTokenBytes` bytes, counted from the token's "<". A shortened token is
  // at most kMostBytesOver bytes longer than that, unless it is a tag whose
  // names are long.
  void Begin(std::size_t mostTokenBytes) noexcept;

  // Shortens the next piece of the document in place: moves the bytes it
  // keeps to the start of `piece`, and returns how many there are. The
  // limiter keeps what it needs between pieces, so the bytes it keeps do not
  // depend on where the document is divided into pieces.
  [[nodiscard]] std::size_t Shorten(std::span<std::uint8_t> piece) noexcept;

  // The limits of the current document: for a token, and for one attribute's
  // value, which is a third of the token's.
  std::size_t MostTokenBytes() const noexcept { return mostTokenBytes_; }
  std::size_t MostValueBytes() const noexcept { return mostValueBytes_; }

  // How many tokens of the current document the limiter has shortened.
  std::uint32_t Shortened() const noexcept { return shortened_; }

 private:
  enum class State : std::uint8_t {
    kText,                // Between tokens.
    kSubset,              // Between the declarations of a DOCTYPE's internal subset.
    kWhole,               // A UTF-16 document: every byte passes.
    kOpen,                // After "<".
    kBang,                // After "<!".
    kBangDash,            // After "<!-".
    kComment,             // In a comment.
    kCommentDropped,      // In a comment, past where the limiter cut it.
    kInstruction,         // In a processing instruction.
    kInstructionDropped,  // In a processing instruction, past the cut.
    kCdata,               // In a CDATA section.
    kDeclaration,         // In a DOCTYPE, or in a declaration of its subset.
    kDeclarationValue,    // In a quoted string of one.
    kTagName,             // In a tag, in the element's name.
    kTagSpace,            // In a tag, between attributes.
    kTagAttribute,        // In a tag, between an attribute's name and its value.
    kValue,               // In an attribute's value.
    kValueDropped,        // In an attribute's value, past the cut.
    kTagDropped,          // In a tag, among the attributes that the limiter drops.
    kTagDroppedValue,     // In the value of one of them.
  };

  // Takes as many of the next bytes as the limiter keeps unchanged and that
  // change nothing but its counts: a run of text, of a name, of a value or
  // of a comment. Returns how many it took, which Take() would have taken
  // one at a time with the same result.
  std::size_t TakePlain(std::span<const std::uint8_t> bytes) noexcept;
  // Takes the next byte of the document. Returns whether the limiter keeps a
  // byte for it: `byte` itself, or the byte that Take() has replaced it with.
  bool Take(std::uint8_t& byte) noexcept;
  // How long the tag at the start of `bytes` is, if all of it is there and it
  // is too short for either limit to matter; 0 otherwise.
  std::size_t WholeTag(std::span<const std::uint8_t> bytes) const noexcept;
  // An attribute's value begins, after the quotation mark `quote`.
  void BeginValue(std::uint8_t quote) noexcept;
  // The same for a byte of a declaration, of a tag between attributes, and of
  // a value.
  bool TakeInDeclaration(std::uint8_t byte) noexcept;
  bool TakeBetweenAttributes(std::uint8_t byte) noexcept;
  bool TakeInValue(std::uint8_t byte) noexcept;
  // Counts a byte of the current token that the limiter keeps. Returns true.
  bool Keep() noexcept;
  bool AtLimit() const noexcept { return tokenBytes_ >= mostTokenBytes_; }
  // Whether `byte` continues a character whose start the limiter has kept.
  bool ContinuesCharacter(std::uint8_t byte) noexcept;
  // The token has ended.
  void End() noexcept;
  // Counts the current token as shortened, once.
  void Cut() noexcept;

  State state_ = State::kText;
  bool inSubset_ = false;       // In a DOCTYPE's internal subset.
  bool first_ = true;           // No token of the document has begun yet.
  bool whole_ = false;          // The current token is the first, and passes whole.
  bool cut_ = false;            // The limiter has shortened the current token.
  bool inReference_ = false;    // In a value, after "&" and before its ";".
  bool slashKept_ = false;      // The limiter has kept a "/" among a tag's dropped attributes.
  std::uint8_t seen_ = 0;       // How many of the document's first two bytes have arrived.
  std::uint8_t firstByte_ = 0;  // The first of them.
  std::uint8_t quote_ = 0;      // The quotation mark that ends the current string.
  std::uint8_t run_ = 0;        // How much of the token's end has just arrived: of "-->", "?>" or "]]>".
  std::uint8_t owed_ = 0;       // How many bytes of a cut token's end the limiter has still to put in.
  std::uint8_t tail_ = 0;       // Bytes kept past the limit to finish a character.
  std::uint8_t reference_ = 0;  // Bytes of the current reference so far.
  std::size_t tokenBytes_ = 0;  // Bytes of the current token kept so far, up to the limit.
  std::size_t valueBytes_ = 0;  // Bytes of the current value kept so far.
  std::size_t mostTokenBytes_ = kLeastTokenBytes;
  std::size_t mostValueBytes_ = kLeastTokenBytes / 3;
  std::uint32_t shortened_ = 0;
};

}  // namespace bn::epub
