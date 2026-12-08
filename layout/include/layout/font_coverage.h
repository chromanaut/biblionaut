#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "epub/character_set.h"

// Finds which characters of a book no face of a fonts image has: the characters
// that someone reading the book would see drawn as a face's glyph for a missing
// character.
//
// Of the characters in a set (epub/character_set.h), in which a book's chapters
// record the characters that their text uses, only those that a page draws
// count: not a control character (below U+0020, and U+007F to U+009F), which
// text has only as a line end or a tab, and not a character that is never drawn
// (FaceMeasure::Drawn()), such as a soft hyphen. A face has a character if it
// returns a glyph for it (draw::Face::Find()), whatever the face's role, style
// or size. So the count is of what the whole image lacks, and a character that
// the book's own face lacks and its fallback face has is not counted.
//
// The class works on the set itself: it removes the characters that do not
// count, and then each character that a face has, so that what remains is what
// the image lacks. It looks in the faces one at a time, holding each while it
// looks (draw::FontImage::Hold()) and then releasing it, so that an image read
// through a core::ByteMap holds at most one face for this.
//
// A Step() looks at one row of the set (256 characters) in one face, or removes
// the characters that do not count from one row: at most one search of the
// face's ranges for each character left in the row, which is 256 searches of
// draw::Face::kMostSteps steps.
//
// Used by one task.

namespace bn::layout {

class FontCoverage {
 public:
  // Prepares to remove from `set` the characters that do not count and those
  // that `fonts` has. The caller owns both, and they stay in use until the work
  // is over. `fonts` is open; an image that is not open has no faces, and lacks
  // every character.
  void Begin(epub::CharacterSet& set, draw::FontImage& fonts) noexcept;

  // Does the next piece of work. Returns true if there is more to do, false
  // once the work is over.
  [[nodiscard]] bool Step() noexcept;

  // Once the work is over: how many characters of the set counted, and how many
  // of them no face has, which are the characters left in the set. And whether
  // some face could not be held, so that its characters were not checked and
  // Lacking() is an upper bound.
  std::uint32_t Counted() const noexcept { return counted_; }
  std::uint32_t Lacking() const noexcept { return lacking_; }
  bool FacesUnread() const noexcept { return facesUnread_ != 0; }

  // Whether a character counts: whether a page of a book's text draws it.
  static bool Counts(std::uint32_t codePoint) noexcept;

 private:
  epub::CharacterSet* set_ = nullptr;
  draw::FontImage* fonts_ = nullptr;
  // The face being looked in, which is held, and the current row of the set.
  // Step() removes the characters that do not count first, as though for a face
  // before the first.
  std::size_t faceIndex_ = 0;
  draw::Face face_;
  bool sifted_ = false;
  std::size_t row_ = 0;
  bool done_ = true;
  std::uint32_t counted_ = 0;
  std::uint32_t lacking_ = 0;
  std::uint32_t facesUnread_ = 0;
};

// A summary of a book's characters, as the import check and bn-bundle figures
// report it.
struct CharactersFound {
  // The characters that its chapters use, the rows of 256 that they are in, and
  // whether every one was kept.
  std::uint32_t count = 0;
  std::size_t rows = 0;
  bool whole = true;
  // Whether there was a fonts image to compare them with; and if there was, how
  // many of the characters a page draws, how many of those no face has, and
  // whether some faces could not be read.
  bool fonts = false;
  std::uint32_t counted = 0;
  std::uint32_t lacking = 0;
  bool facesUnread = false;
};

// The most bytes that a line of SayCharacters() takes.
inline constexpr std::size_t kMostCharactersSaid = 160;

// Writes into `room`, and returns, "characters: 158 in 9 rows." where there is
// no fonts image, and with one "characters: 158 in 9 rows; 150 drawn, 2 of them
// in no face of the fonts.", with "and more with no room" after the rows where
// not every character was kept, and "whose faces were not all read" after the
// fonts where some faces could not be read.
std::string_view SayCharacters(const CharactersFound& found, std::span<char, kMostCharactersSaid> room) noexcept;

// The characters that the firmware draws itself, whatever a book's text is:
// Basic Latin, which a list's markers and page numbers are made of; the hyphen
// shown at the end of a line that ends inside a word, U+2010 (U+002D where a
// face has none); the disc, circle and square that stand before an item of a
// list; and U+FFFD, drawn for bytes that are not valid UTF-8. Each run is given
// as its first and last character.
struct CharacterRun {
  std::uint32_t first = 0;
  std::uint32_t last = 0;
};
inline constexpr std::array<CharacterRun, 6> kReaderCharacters = {{{.first = 0x0020, .last = 0x007E},
                                                                   {.first = 0x2010, .last = 0x2010},
                                                                   {.first = 0x2022, .last = 0x2022},
                                                                   {.first = 0x25AA, .last = 0x25AA},
                                                                   {.first = 0x25E6, .last = 0x25E6},
                                                                   {.first = 0xFFFD, .last = 0xFFFD}}};

}  // namespace bn::layout
