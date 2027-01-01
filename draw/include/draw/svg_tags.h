#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bn::draw {

// The result of parsing a file's tags.
enum class SvgTagStatus : std::uint8_t {
  kOk = 0,
  kMalformed,   // A tag is not valid XML.
  kUnbalanced,  // An end tag closes an element that was never opened.
  kTruncated,   // The bytes ended inside a tag, or with elements still open.
};

// Returns a status's name for diagnostics, such as "malformed".
const char* SvgTagStatusName(SvgTagStatus status) noexcept;

// One item that SvgTagReader reports from a file's tags.
struct SvgTagToken {
  enum class Kind : std::uint8_t {
    kNone,       // No item: the bytes ran out, or reading has failed.
    kOpen,       // An element begins. `text` is its name.
    kAttribute,  // An attribute of the element begins. `text` is its name.
    kValue,      // A piece of that attribute's value.
    kOpened,     // The element's attributes have ended.
    kClose,      // An element ends. `text` is its name.
    kText,       // A piece of the text between tags.
  };

  Kind kind = Kind::kNone;
  // A complete name, or a piece of a value or of text, which has from one to
  // SvgTagReader::kLongestPiece bytes. Valid until the next call to the tag
  // reader.
  std::string_view text;
  // With kOpened: the element has no contents and no end tag (`<a/>`). No
  // kClose follows.
  bool empty = false;
  // With kValue and kText: `text` is the last of the bytes just consumed,
  // exactly as written. If false, `text` is a copy, such as the `&` that
  // `&amp;` represents.
  bool ofInput = false;
};

// Parses the tags of an SVG file without holding a whole tag in memory.
// docs/svg.md (A whole file) explains why drawings need their own XML reader.
//
// The caller supplies the bytes in pieces of any size, split anywhere. Next()
// reports one item per call, and examines each byte once, unless the caller
// gives a part of a piece back. Any sequence of bytes ends in a status.
//
// The reader supports only a part of XML:
//
// - It compares the number of end tags with the number of open elements, but
//   not their names.
// - It cuts a name to kLongestName bytes.
// - It decodes the five predefined entities and numeric character references.
//   It drops any other entity, and UnknownEntities() counts those. If an
//   `&` does not begin an entity, it reports the `&` unchanged.
// - It reports the contents of a CDATA section as text. It skips comments,
//   processing instructions, and a document type declaration.
// - It does not convert the line ends and tabs in a value to spaces.
// - It requires the tags to be ASCII or UTF-8.
class SvgTagReader {
 public:
  static constexpr std::size_t kLongestName = 40;
  // The most bytes in a piece of a value or of text. The tag reader scans
  // bytes twice if the caller gives them back, so this limits the cost for a
  // caller that uses only the front of each piece.
  static constexpr std::size_t kLongestPiece = 512;

  // Parses `bytes` up to the next item, stores the item in `token`, and returns
  // the number of bytes consumed. Pass the rest in the next call. If the bytes
  // contain no complete item, consumes them all and sets `token` to kNone. Does
  // the same after a failure.
  [[nodiscard]] std::size_t Next(std::string_view bytes, SvgTagToken& token) noexcept;

  // Moves the tag reader back by `count` bytes, for a caller that could use only
  // the front of the piece just reported. The piece must have `ofInput` set. The
  // caller must begin the next call with those bytes.
  void GiveBack(std::size_t count) noexcept { offset_ -= static_cast<std::uint32_t>(count); }

  // Ends the file, and returns the final status.
  SvgTagStatus Finish() noexcept;

  SvgTagStatus Status() const noexcept { return status_; }
  // Returns the offset in the file at which reading failed.
  std::uint32_t ErrorOffset() const noexcept { return errorOffset_; }
  // Returns the number of open elements.
  std::uint32_t Depth() const noexcept { return depth_; }
  std::uint32_t UnknownEntities() const noexcept { return unknownEntities_; }
  // Offset() returns the number of bytes consumed, minus those that the caller
  // gave back. It does not count the bytes of calls after a failure.
  // TagOffset() returns the offset of the `<` of the most recent tag, so a
  // caller that keeps the bytes can find an element in them again.
  std::uint32_t Offset() const noexcept { return offset_; }
  std::uint32_t TagOffset() const noexcept { return tagOffset_; }

 private:
  enum class State : std::uint8_t {
    kContent,             // Between tags.
    kLess,                // After a `<`.
    kOpenName,            // In the name of an element that begins.
    kInTag,               // Between an element's attributes.
    kEmptySlash,          // After the `/` of `<a/>`.
    kAttributeName,       // In the name of an attribute.
    kAfterAttributeName,  // Before the `=`.
    kBeforeValue,         // After the `=`, before the quote.
    kValue,               // Within the quotes.
    kEntity,              // After an `&`.
    kCloseName,           // In the name of an element that ends.
    kAfterCloseName,      // Before its `>`.
    kInstruction,         // In `<? ... ?>`.
    kBang,                // After `<!`, before the tag reader knows what follows.
    kComment,             // In `<!-- ... -->`.
    kCData,               // In `<![CDATA[ ... ]]>`.
    kDeclaration,         // In `<!DOCTYPE ... >`.
    kSubsetComment,       // In a comment between the square brackets of a document type.
    kSubsetInstruction,   // In a processing instruction between those brackets.
  };

  std::size_t Give(SvgTagToken::Kind kind, std::string_view text, bool ofInput, std::size_t taken,
                   SvgTagToken& token) noexcept;
  std::size_t Fail(SvgTagStatus status, std::size_t taken, std::size_t size) noexcept;
  void AddToName(char c) noexcept;
  std::string_view Name() const noexcept { return {name_.data(), nameSize_}; }
  // Replaces the entity in `entity_` with the text that it represents, and
  // returns the length of that text, or 0 if the entity is not known.
  std::size_t Decoded() noexcept;

  State state_ = State::kContent;
  State back_ = State::kContent;  // The state to return to after an entity: kContent or kValue.
  SvgTagStatus status_ = SvgTagStatus::kOk;
  char quote_ = 0;            // The quote that began the value, or the open quote in a document type.
  std::uint8_t matched_ = 0;  // The number of characters matched of a delimiter, such as `-->` or `]]>`.
  std::uint8_t nameSize_ = 0;
  std::uint8_t entitySize_ = 0;
  std::uint8_t nesting_ = 0;  // The number of open square brackets in a document type.
  std::array<char, kLongestName> name_{};
  std::array<char, 12> entity_{};  // An `&` and the characters after it, up to the `;`.
  std::uint32_t depth_ = 0;
  std::uint32_t offset_ = 0;
  std::uint32_t tagOffset_ = 0;
  std::uint32_t errorOffset_ = 0;
  std::uint32_t unknownEntities_ = 0;
};

}  // namespace bn::draw
