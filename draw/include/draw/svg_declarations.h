#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bn::draw {

// Tracks the quoted strings in a style sheet or a `style` attribute.
class SvgCssString {
 public:
  bool Open() const noexcept { return quote_ != 0; }
  // Returns whether `c` is part of a string, including its quotes.
  bool Take(char c) noexcept;

 private:
  char quote_ = 0;
  bool escaped_ = false;
};

// Finds the comments, `/* ... */`, in CSS that arrives a byte at a time.
class SvgCssComments {
 public:
  // The results of a byte, in the order in which the caller must handle them.
  struct Found {
    bool ended = false;  // A comment ended before this byte. It separates the text on its two sides.
    bool slash = false;  // The previous byte, a `/` that was held back, does not begin a comment.
    bool byte = false;   // The byte itself is outside a comment, and is not a `/` that is held back.
  };

  // Handles one byte. `inString` is whether the byte is in a string, where a
  // comment cannot begin.
  Found Take(char c, bool inString) noexcept;

  // Returns whether the last byte was in a comment that has not ended.
  bool Open() const noexcept { return place_ == Place::kInside || place_ == Place::kStar; }
  // Returns whether the last byte was a `/` that is held back.
  bool HoldsSlash() const noexcept { return place_ == Place::kSlash; }

 private:
  enum class Place : std::uint8_t {
    kOutside,
    kSlash,   // After a `/` that may begin a comment.
    kInside,  // In a comment.
    kStar,    // In a comment, after a `*` that may end it.
    kAfter,   // Just after a comment.
  };

  Place place_ = Place::kOutside;
};

// A CSS declaration, `name: value`.
struct SvgDeclaration {
  // In lowercase, because CSS ignores the case of a property's name.
  std::string_view name;
  // As written, including `!important`, but without comments and without white
  // space around it.
  std::string_view value;
  // Whether the name or the value is longer than SvgDeclarationReader can hold.
  // A name that is too long is then empty, and a value that is too long is cut.
  bool tooLong = false;
};

// Parses CSS declarations a byte at a time. SvgSheetReader uses it for a style
// sheet's rule and SvgRenderer for a `style` attribute, so that a declaration
// means the same in both.
//
// A semicolon ends a declaration, except in a string or in parentheses in the
// value. A comment separates the words on its two sides. As CSS requires, this
// class skips a declaration without a colon, with a name of two words, or with
// a block (`{ ... }`) in it. It continues after the block. A block begins even
// inside open parentheses, so that a missing parenthesis does not consume the
// rest of a sheet.
//
// The caller decides which declarations matter, and provides the memory for a
// value, so that the renderer can use its memory for attribute values.
class SvgDeclarationReader {
 public:
  // The longest name, and the longest value with the white space around it, in
  // bytes.
  static constexpr std::size_t kLongestName = 32;
  static constexpr std::size_t kLongestValue = 192;
  using Room = std::array<char, kLongestValue>;

  // Handles one byte. If the byte ends a declaration, returns true and sets
  // `read`, which refers to this object and to `room`, and is valid until the
  // next call. Pass the same `room` for every byte of a declaration, and do not
  // change it between the calls.
  bool Take(char c, Room& room, SvgDeclaration& read) noexcept;

  // Handles the end of the text, because the last declaration needs no
  // semicolon. If the text ended in a declaration, returns true and sets
  // `read`, as Take() does. The object is then ready for other text.
  bool Finish(Room& room, SvgDeclaration& read) noexcept;

  // Returns whether the next byte is outside comments, strings, and blocks, so
  // that a `}` there ends the rule.
  bool AtTopLevel() const noexcept { return !comments_.Open() && !string_.Open() && blocks_ == 0; }

 private:
  bool TakeByte(char c, Room& room, SvgDeclaration& read) noexcept;
  void TakeNameByte(char c) noexcept;
  // Ends the declaration, and returns whether to report it.
  bool End(const Room& room, SvgDeclaration& read) noexcept;
  void BeginDeclaration() noexcept;

  std::array<char, kLongestName> name_{};
  std::uint32_t blocks_ = 0;  // How many blocks are open.
  std::uint8_t nameSize_ = 0;
  std::uint8_t valueSize_ = 0;
  static_assert(kLongestValue <= UINT8_MAX && kLongestName <= UINT8_MAX);
  std::uint8_t parentheses_ = 0;  // How many parentheses are open in the value.
  bool inValue_ = false;          // Whether the declaration's colon has passed.
  bool nameEnded_ = false;        // Whether white space or a comment followed the name.
  bool splitName_ = false;        // Whether another word followed the name, so that the declaration is not valid.
  bool nameTooLong_ = false;
  bool valueTooLong_ = false;
  SvgCssString string_;
  SvgCssComments comments_;
};

}  // namespace bn::draw
