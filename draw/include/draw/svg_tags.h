#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bn::draw {

// How reading the tags of a file ended.
enum class SvgTagStatus : std::uint8_t {
  kOk = 0,
  kMalformed,   // What follows a `<`, or an attribute's name, is not what XML allows there.
  kUnbalanced,  // An end tag closes an element that was never opened.
  kTruncated,   // The bytes ended inside a tag, or with elements still open.
};

// The name of a status, for diagnostics: "ok", "malformed", "unbalanced",
// "truncated".
const char* SvgTagStatusName(SvgTagStatus status) noexcept;

// One item that SvgTagReader reports from a file's tags.
struct SvgTagToken {
  enum class Kind : std::uint8_t {
    kNone,       // Nothing yet: the bytes ran out, or reading has failed.
    kOpen,       // An element begins. `text` is its name.
    kAttribute,  // An attribute of the element begins. `text` is its name.
    kValue,      // A piece of that attribute's value.
    kOpened,     // The element's attributes have ended.
    kClose,      // An element ends. `text` is its name.
    kText,       // A piece of the text between tags.
  };

  Kind kind = Kind::kNone;
  // A name is complete, and is the tag reader's own copy. A piece of a value or
  // of text is as much as was available, up to SvgTagReader::kLongestPiece
  // bytes, and may be any length from one byte up to that. Either remains
  // valid until the next call to the tag reader.
  std::string_view text;
  // With kOpened: the element has ended too, because it was written `<a/>`.
  bool empty = false;
  // With kValue and kText: the piece is the last bytes of those just
  // consumed, exactly as written. Otherwise it is something that those bytes
  // stood for, such as the `&` of `&amp;`.
  bool ofInput = false;
};

// Parses the tags of an SVG file: as much of XML as a drawing needs, with no
// more memory than a name.
//
// expat, which parses a book's other XML, has to hold a whole tag at once. An
// SVG file can have a tag of megabytes: the outline of an engraving is one
// attribute, and so is a picture inside a cover. So this reader passes an
// attribute's value on in pieces as it arrives, and keeps none of it. The
// caller supplies the bytes in pieces of any size, split anywhere.
//
// It reports one item per call: an element's name, an attribute's name, a
// piece of a value, the end of an element's attributes, an element's end, or
// a piece of text. So the caller decides how much work happens at a time, and
// the tag reader examines each byte once, unless the caller gives a piece back.
//
// The XML it supports: elements and attributes, with either kind of quote;
// `&lt;`, `&gt;`, `&amp;`, `&quot;`, `&apos;` and numeric character
// references, in values and in text; and CDATA sections. It skips comments,
// processing instructions and a document type declaration. It does not do the
// following:
//
// - It does not check that an end tag matches its element's name, only that
//   as many elements are closed as were opened.
// - It reports a name longer than kLongestName as its first kLongestName
//   bytes.
// - An entity it does not know, which a document type declaration can
//   declare, expands to nothing, and UnknownEntities() counts such entities.
//   An `&` that begins no entity stands for itself.
// - It reports a value as written: it does not convert the value's line ends
//   and tabs to spaces.
// - It assumes that the bytes are UTF-8, or at least that the tags are ASCII.
//
// The tag reader does not trust the bytes. Whatever they are, reading ends
// with a status. The object is 80 bytes on the device.
class SvgTagReader {
 public:
  static constexpr std::size_t kLongestName = 40;
  // The maximum number of bytes in a piece of a value or of text. A caller
  // that consumes only the front of a piece gives the rest back, for the tag
  // reader to examine again. So this limits what one call examines, however
  // many bytes the caller passes.
  static constexpr std::size_t kLongestPiece = 512;

  // Parses from the front of `bytes` up to the next item to report, puts that
  // item in `token`, and returns how many bytes it consumed: the rest are for
  // the next call. If the bytes run out first, it has consumed them all and
  // `token` is kNone. Once reading has failed, it consumes whatever it is
  // given and reports nothing.
  [[nodiscard]] std::size_t Next(std::string_view bytes, SvgTagToken& token) noexcept;

  // Gives back the last `count` bytes of a piece just reported with `ofInput`
  // set, for the tag reader to report again: for when the caller could use only
  // the front of the piece. The caller must pass them as the first bytes of
  // the next call.
  void GiveBack(std::size_t count) noexcept { offset_ -= static_cast<std::uint32_t>(count); }

  // Signals that the bytes have ended.
  SvgTagStatus Finish() noexcept;

  SvgTagStatus Status() const noexcept { return status_; }
  // How many bytes the tag reader had read when reading failed.
  std::uint32_t ErrorOffset() const noexcept { return errorOffset_; }
  // How many elements are open.
  std::uint32_t Depth() const noexcept { return depth_; }
  std::uint32_t UnknownEntities() const noexcept { return unknownEntities_; }
  // How many bytes the tag reader has consumed and not given back; and,
  // counted the same way, where the most recently begun tag starts: the
  // position of its `<`. A caller that keeps the bytes as they go by can find
  // an element among them again from that position. Once reading has failed,
  // the tag reader does not count the bytes it consumes after that.
  std::uint32_t Offset() const noexcept { return offset_; }
  std::uint32_t TagOffset() const noexcept { return tagOffset_; }

 private:
  enum class State : std::uint8_t {
    kContent,             // Between tags.
    kLess,                // After a `<`.
    kOpenName,            // In the name of an element that begins.
    kInTag,               // Between an element's attributes.
    kEmptySlash,          // After the `/` of `<a/>`.
    kAttributeName,       //
    kAfterAttributeName,  // Before the `=`.
    kBeforeValue,         // After it, before the quote.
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
    kSubsetInstruction,   // In a processing instruction there.
  };

  std::size_t Give(SvgTagToken::Kind kind, std::string_view text, bool ofInput, std::size_t taken,
                   SvgTagToken& token) noexcept;
  std::size_t Fail(SvgTagStatus status, std::size_t taken, std::size_t size) noexcept;
  void AddToName(char c) noexcept;
  std::string_view Name() const noexcept { return {name_.data(), nameSize_}; }
  // What the entity that the tag reader has read stands for, as bytes in
  // `entity_`: none if it is not a known entity.
  std::size_t Decoded() noexcept;

  State state_ = State::kContent;
  State back_ = State::kContent;  // Where the tag reader found an entity: in text or in a value.
  SvgTagStatus status_ = SvgTagStatus::kOk;
  char quote_ = 0;            // The quote a value began with, or the one open in a document type.
  std::uint8_t matched_ = 0;  // How much of the end of a comment, an instruction or CDATA the tag reader has seen.
  std::uint8_t nameSize_ = 0;
  std::uint8_t entitySize_ = 0;
  std::uint8_t nesting_ = 0;  // Square brackets open in a document type.
  std::array<char, kLongestName> name_{};
  std::array<char, 12> entity_{};  // An `&` and what follows it, up to the `;`.
  std::uint32_t depth_ = 0;
  std::uint32_t offset_ = 0;
  std::uint32_t tagOffset_ = 0;
  std::uint32_t errorOffset_ = 0;
  std::uint32_t unknownEntities_ = 0;
};

}  // namespace bn::draw
