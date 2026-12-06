#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

// Composes a book's text as it comes: the marks after a letter put in
// Unicode's canonical order, and the letter and each mark that Unicode
// composes it with made the one character they come to, by canonical
// composition (Unicode Standard Annex #15, with the tables of
// third_party/unicode).
//
// It decomposes nothing first, as NFC does, so a character that is one
// stays as it is: U+2329 stays U+2329 where NFC makes it U+3008, which a
// book's fonts may have no glyph for; Greek with oxia stays as it is, not
// becoming Greek with tonos; U+0958 stays one character, not two. And a
// composed letter followed by a mark that would go before its own stays
// two characters (U+00EA U+0323, which NFC makes U+1EC7). Text that is all
// decomposed comes out as NFC has it: so does whatever NFC's own tests give
// in that form (NormalizationTest.txt).
//
// Text is given a piece at a time, in the order it comes, and comes out as
// views: of the piece given, where nothing in it changes, and of the
// composer's own memory, where something does. The last character of a
// piece and the marks after it are held back until more is given, since
// the next piece may begin with a mark that goes with them, or until they
// are let go of (Flush()), as where an element begins or ends: nothing is
// composed across that.
//
// A run of more than kMostMarks marks is cut after that many, as Unicode's
// stream-safe form of text cuts it (UAX #15, section 13): those after are
// not put in order among those before, nor composed with the letter. Bytes
// that are not UTF-8 come out as they went in, and compose with nothing.
//
// Work: each byte given is looked at once, and a character that may change
// anything (unicode::MayCompose()) a few times; text below U+0300, which
// cannot, at one comparison a byte. Composing what is held is
// kMostMarks + 1 characters at the most, put in order and looked up.
//
// Used by one task.

namespace bn::epub {

class MarkComposer {
 public:
  // The most marks after a letter composed with it.
  static constexpr std::size_t kMostMarks = 30;

  // Holds nothing, and has nothing given.
  void Reset() noexcept;

  // The next piece of text, which follows what was given before, and is
  // read until Next() gives nothing, so has to be there till then; the
  // piece before need no longer be. Cut anywhere, inside a character too: a
  // character cut in two is bytes that are not UTF-8.
  void Give(std::string_view text) noexcept {
    text_ = text;
    at_ = 0;
  }

  // The next stretch of composed text, or nothing once all of what was
  // given has gone, but what is held back. The text is the piece given, or
  // the composer's, and is there until the next call.
  // Here in the header, so that asking once a piece is gone through costs
  // no call.
  [[nodiscard]] std::string_view Next() noexcept { return at_ < text_.size() ? Onward() : std::string_view{}; }

  // What is held back, composed, which goes now: nothing that follows is
  // composed with it. Given once Next() gives nothing.
  // Letting go of nothing, as at most tags, costs no call.
  [[nodiscard]] std::string_view Flush() noexcept { return count_ > 0 ? Emit() : std::string_view{}; }

  // Whether anything is held back.
  bool Holding() const noexcept { return count_ > 0; }

 private:
  // Next() of a piece not yet gone through.
  std::string_view Onward() noexcept;
  // Puts the marks held in order, and composes them with the starter held,
  // if there is one. Once only, for what is held.
  void Compose() noexcept;
  // What is held, composed, as text; and then nothing is held.
  std::string_view Emit() noexcept;
  // Holds a character, a starter or a mark, as the first of what is held.
  void Hold(std::uint32_t character, bool starter) noexcept;

  // What is held back: a starter first, if there is one, and the marks
  // after it, as they came until Compose(), and composed after.
  std::array<std::uint32_t, kMostMarks + 1> held_{};
  std::size_t count_ = 0;
  bool starter_ = false;
  bool composed_ = false;
  // The piece given, and where in it Next() goes on from.
  std::string_view text_;
  std::size_t at_ = 0;
  // Where composed text is written: four bytes at the most a character.
  std::array<char, 4 * (kMostMarks + 1)> out_{};
};

}  // namespace bn::epub
