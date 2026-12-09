#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

// Composes a book's text as it arrives. It puts the marks after a letter in
// Unicode's canonical order, and replaces the letter and each mark that Unicode
// composes with it by the single character they form, by canonical composition
// (Unicode Standard Annex #15, with the tables of third_party/unicode).
//
// Unlike NFC, it decomposes nothing first, so a precomposed character stays as
// it is. U+2329 stays U+2329, where NFC turns it into U+3008, which a book's
// fonts may have no glyph for. Greek with oxia stays as it is, and does not
// become Greek with tonos. U+0958 stays one character, not two. And a
// precomposed letter followed by a mark that canonical ordering would put
// before the letter's own mark stays two characters (U+00EA U+0323, which NFC
// turns into U+1EC7). Text that is fully decomposed comes out as NFC has it, as
// does every case in that form in NFC's own tests (NormalizationTest.txt).
//
// The caller passes the text a piece at a time, in order, and the composer
// returns it as views: of the piece passed, where nothing in it changes, and of
// the composer's own memory, where something does. The composer holds back the
// last character of a piece and the marks after it until the caller passes
// more, because the next piece may begin with a mark that belongs with them, or
// until the caller flushes them (Flush()), as where an element begins or ends.
// Nothing is composed across a flush.
//
// The composer cuts a run of more than kMostMarks marks after that many, as
// Unicode's Stream-Safe Text Format does (UAX #15, section 13). It does not put
// the marks after the cut in order among those before it, and does not compose
// them with the letter. Bytes that are not UTF-8 pass through unchanged, and
// compose with nothing.
//
// Work: the composer examines each byte given once, and a character that may
// change anything (unicode::MayCompose()) a few times. Text below U+0300, which
// cannot change, costs one comparison a byte. Composing what is held sorts and
// looks up at most kMostMarks + 1 characters.
//
// Used by one task.

namespace bn::epub {

class MarkComposer {
 public:
  // The most marks after a letter that the composer composes with it.
  static constexpr std::size_t kMostMarks = 30;

  // Clears what is held back and what was passed.
  void Reset() noexcept;

  // Passes the next piece of text, which follows what was passed before. The
  // composer reads it until Next() returns nothing, so it must stay valid until
  // then; the piece before need not. A piece may be cut anywhere, inside a
  // character too: a character cut in two counts as bytes that are not UTF-8.
  void Give(std::string_view text) noexcept {
    text_ = text;
    at_ = 0;
  }

  // Returns the next stretch of composed text, or nothing once it has returned
  // all the text passed to it, except what it holds back. The text is in the
  // piece passed or in the composer's memory, and stays valid until the next
  // call. It is defined in the header, so that a call after a piece is used up
  // costs no function call.
  [[nodiscard]] std::string_view Next() noexcept { return at_ < text_.size() ? Onward() : std::string_view{}; }

  // Returns what is held back, composed, and releases it: nothing that follows
  // is composed with it. Call it once Next() returns nothing. Flushing when
  // nothing is held, as at most tags, costs no function call.
  [[nodiscard]] std::string_view Flush() noexcept { return count_ > 0 ? Emit() : std::string_view{}; }

  // Whether anything is held back.
  bool Holding() const noexcept { return count_ > 0; }

 private:
  // Next() for a piece that is not yet used up.
  std::string_view Onward() noexcept;
  // Puts the held marks in order, and composes them with the held starter, if
  // there is one. Does this only once for what is held.
  void Compose() noexcept;
  // Returns what is held, composed, as text, and then holds nothing.
  std::string_view Emit() noexcept;
  // Holds a character, a starter or a mark, as the first of what is held.
  void Hold(std::uint32_t character, bool starter) noexcept;

  // What is held back: a starter first, if there is one, and the marks after
  // it, in the order they arrived until Compose(), and composed after it.
  std::array<std::uint32_t, kMostMarks + 1> held_{};
  std::size_t count_ = 0;
  bool starter_ = false;
  bool composed_ = false;
  // The piece given, and the position in it from which Next() continues.
  std::string_view text_;
  std::size_t at_ = 0;
  // Where composed text is written: at most four bytes a character.
  std::array<char, 4 * (kMostMarks + 1)> out_{};
};

}  // namespace bn::epub
