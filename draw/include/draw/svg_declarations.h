#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bn::draw {

// Tracks a quoted string across pieces of a style sheet or a style attribute.
class SvgCssString {
 public:
  bool Open() const noexcept { return quote_ != 0; }
  // True for a byte in the string, including the quotes at either end.
  bool Take(char c) noexcept;

 private:
  char quote_ = 0;
  bool escaped_ = false;
};

// Finds the comments, `/* ... */`, in CSS that arrives a byte at a time.
class SvgCssComments {
 public:
  // What a byte leaves for the caller to handle, in this order.
  struct Found {
    bool ended = false;  // A comment ended just before: it keeps the text on its two sides separate.
    bool slash = false;  // A `/` from before, held back because it could have begun a comment, and did not.
    bool byte = false;   // The byte itself: not part of a comment, nor a `/` that is now held back.
  };

  // A comment cannot begin inside a string, so the caller says whether the
  // byte is in one.
  Found Take(char c, bool inString) noexcept;

  // True inside a comment.
  bool Open() const noexcept { return place_ == Place::kInside || place_ == Place::kStar; }
  // True if the text ended with a `/` that is held back.
  bool HoldsSlash() const noexcept { return place_ == Place::kSlash; }

 private:
  enum class Place : std::uint8_t {
    kOutside,
    kSlash,   // After a `/` that may begin a comment.
    kInside,  // In a comment,
    kStar,    // and after a `*` that may end it.
    kAfter,   // Just after a comment.
  };

  Place place_ = Place::kOutside;
};

// One declaration, `name: value`.
struct SvgDeclaration {
  // In lowercase, because CSS treats a property's name the same in any case.
  std::string_view name;
  // As written, `!important` included, but without comments, and without
  // whitespace around it.
  std::string_view value;
  // The name or the value is longer than the reader holds. A name that is too
  // long is empty here, and a value that is too long is cut.
  bool tooLong = false;
};

// Parses CSS declarations: those of one rule in a drawing's own style sheet,
// or those in an element's `style` attribute. SvgSheetReader and SvgRenderer
// both read them with this class, so the same declaration means the same in
// both places.
//
// The text arrives a byte at a time. A semicolon ends a declaration, except
// inside a string or parentheses in its value; a quote before the colon is
// part of the name. A comment is not part of the declaration,
// and keeps the words on its two sides separate. The reader skips, as CSS
// does, a declaration with no colon, one whose name is two words, and one
// with a block (`{ ... }`) in it, and it reads on after the block. A block
// begins whatever parentheses are open before it, so that one that was never
// closed does not consume the rest of a sheet.
//
// The caller decides which declarations matter and what they mean. It also
// provides the memory for a value, so that the renderer can use the memory
// that it holds any attribute's value in. The object itself is 48 bytes on the
// device.
class SvgDeclarationReader {
 public:
  // The most bytes of a property's name and of a value, whitespace before and
  // after the value included.
  static constexpr std::size_t kLongestName = 32;
  static constexpr std::size_t kLongestValue = 192;
  using Room = std::array<char, kLongestValue>;

  // Handles one byte. Returns true if it ended a declaration, and returns the
  // declaration in `read`, which refers to this object and to `room` and is
  // valid until the next call. Pass the same `room`, unchanged, in every call
  // up to the one that ends the declaration.
  bool Take(char c, Room& room, SvgDeclaration& read) noexcept;

  // Handles the end of the declarations: the last needs no semicolon. Returns
  // true if there was one, in `read`, as Take() does. The object is then ready
  // for other declarations.
  bool Finish(Room& room, SvgDeclaration& read) noexcept;

  // True if the next byte is in none of a comment, a string and a block, so
  // that a `}` there ends the rule that the declarations are in.
  bool AtTopLevel() const noexcept { return !comments_.Open() && !string_.Open() && blocks_ == 0; }

 private:
  bool TakeByte(char c, Room& room, SvgDeclaration& read) noexcept;
  void TakeNameByte(char c) noexcept;
  // Ends the declaration, and returns whether there is one to report.
  bool End(const Room& room, SvgDeclaration& read) noexcept;
  void BeginDeclaration() noexcept;

  std::array<char, kLongestName> name_{};
  std::uint32_t blocks_ = 0;  // How many blocks are open.
  std::uint8_t nameSize_ = 0;
  std::uint8_t valueSize_ = 0;
  static_assert(kLongestValue <= UINT8_MAX && kLongestName <= UINT8_MAX);
  std::uint8_t parentheses_ = 0;  // How many are open in the value.
  bool inValue_ = false;          // The declaration's colon has passed.
  bool nameEnded_ = false;        // Whitespace or a comment came after the name,
  bool splitName_ = false;        // and then more of it, so it is no name.
  bool nameTooLong_ = false;
  bool valueTooLong_ = false;
  SvgCssString string_;
  SvgCssComments comments_;
};

}  // namespace bn::draw
