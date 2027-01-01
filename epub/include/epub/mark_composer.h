#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bn::epub {

// Replaces a letter and its combining marks with the precomposed character that
// Unicode defines for them, such as `e` and U+0301 with `é`, and sorts the
// marks that remain into canonical order. docs/mark-composer.md gives the
// rules, and explains how the output differs from NFC.
//
// The caller passes the text in order, in pieces of any length. It passes each
// piece to Give(), and then calls Next() until Next() returns nothing. The
// composer holds back the end of a piece if the next piece may begin with a
// mark for it. Flush() returns the text that the composer holds, and ends the
// composition. Call Flush() where an element begins or ends, and at the end of
// the document.
//
// Bytes that are not UTF-8 pass through unchanged.
//
// Used by one task.
class MarkComposer {
 public:
  // The most marks after a letter that the composer sorts and composes. It
  // treats the marks after these as a separate run with no letter.
  static constexpr std::size_t kMostMarks = 30;

  // Discards the text that the composer holds, and the piece passed to Give().
  void Reset() noexcept;

  // Passes the next piece of text. `text` must stay valid until Next() returns
  // nothing. If a piece ends inside a character, the composer treats both parts
  // of that character as bytes that are not UTF-8.
  void Give(std::string_view text) noexcept {
    text_ = text;
    at_ = 0;
  }

  // Returns the next part of the composed text, or nothing once the piece is
  // used up. The result is a view of the piece or of the composer's memory, and
  // is valid until the next call. Inline, so that the last call for each piece
  // costs no function call.
  [[nodiscard]] std::string_view Next() noexcept { return at_ < text_.size() ? Onward() : std::string_view{}; }

  // Returns the text that the composer holds, composed, and then holds nothing.
  // Call it only after Next() has returned nothing. The result is valid until
  // the next call.
  [[nodiscard]] std::string_view Flush() noexcept { return count_ > 0 ? Emit() : std::string_view{}; }

  // Returns whether the composer holds any text.
  bool Holding() const noexcept { return count_ > 0; }

 private:
  // Does the work of Next() for a piece that is not used up.
  std::string_view Onward() noexcept;
  // Sorts the held marks, and composes them with the held starter if there is
  // one. Does nothing if composed_ is true.
  void Compose() noexcept;
  // Composes the held characters, writes them to out_ as UTF-8, and then holds
  // nothing.
  std::string_view Emit() noexcept;
  // Replaces the held characters with `character`.
  void Hold(std::uint32_t character, bool starter) noexcept;

  // The held characters: a starter (a character with the combining class 0) if
  // starter_ is true, and then marks.
  std::array<std::uint32_t, kMostMarks + 1> held_{};
  std::size_t count_ = 0;
  bool starter_ = false;
  bool composed_ = false;  // Whether Compose() has run since held_ last changed.
  // The piece passed to Give(), and the position from which Next() continues.
  std::string_view text_;
  std::size_t at_ = 0;
  // The text that Emit() returns: at most four bytes for each character.
  std::array<char, 4 * (kMostMarks + 1)> out_{};
};

}  // namespace bn::epub
