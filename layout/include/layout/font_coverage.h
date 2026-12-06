#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "epub/character_set.h"

// Which characters of a book no face of a fonts image has: what a reader
// of the book would see drawn as the glyph for what a face lacks.
//
// Of the characters of a set (epub/character_set.h), as a book's chapters
// keep those their text uses, the ones that count are those a page draws:
// not a control character (below U+0020, and U+007F to U+009F), which text
// has only as a line's end or a tab, and not one that is never drawn
// (FaceMeasure::Drawn()), such as a soft hyphen. A face has a character if
// it gives a glyph for it (draw::Face::Find()), whatever the face's role,
// style or size: so what is counted is what the whole image lacks, and a
// character the book's own face lacks and its fallback face has is not.
//
// The set is what is worked on: the characters that do not count are taken
// out of it, and then each that a face has, so that what is left is what
// the image lacks. The faces are looked in one at a time, each held while
// it is (draw::FontImage::Hold()) and then let go, so that an image read
// through a core::ByteMap holds one face at the most for this.
//
// A Step() looks at one row of the set (256 characters) in one face, or
// takes the characters that do not count out of one row: a search of the
// face's ranges for each character left in the row at the most, 256
// searches of draw::Face::kMostSteps steps.
//
// Used by one task.

namespace bn::layout {

class FontCoverage {
 public:
  // Gets ready to take out of `set` what does not count and what `fonts`
  // has. Both are the caller's, and in use until it is over. `fonts` is
  // open; one that is not has no faces, and lacks every character.
  void Begin(epub::CharacterSet& set, draw::FontImage& fonts) noexcept;

  // Does the next piece. Returns true if there is more to do, false once
  // it is over.
  [[nodiscard]] bool Step() noexcept;

  // Once it is over: how many characters of the set counted, and how many
  // of them no face has, which are those left in the set. And whether a
  // face could not be held, so that what it has was not looked at, and
  // what is said to be lacking is so much at the most.
  std::uint32_t Counted() const noexcept { return counted_; }
  std::uint32_t Lacking() const noexcept { return lacking_; }
  bool FacesUnread() const noexcept { return facesUnread_ != 0; }

  // Whether a character counts: one a page of a book's text draws.
  static bool Counts(std::uint32_t codePoint) noexcept;

 private:
  epub::CharacterSet* set_ = nullptr;
  draw::FontImage* fonts_ = nullptr;
  // Which face is being looked in, held (the characters that do not count
  // are taken out first, as though by a face before the first), and which
  // of the set's rows.
  std::size_t faceIndex_ = 0;
  draw::Face face_;
  bool sifted_ = false;
  std::size_t row_ = 0;
  bool done_ = true;
  std::uint32_t counted_ = 0;
  std::uint32_t lacking_ = 0;
  std::uint32_t facesUnread_ = 0;
};

// What a book's characters came to, as the import check and bn-bundle
// figures say it.
struct CharactersFound {
  // The characters its chapters use, the rows of 256 they are in, and
  // whether every one was kept.
  std::uint32_t count = 0;
  std::size_t rows = 0;
  bool whole = true;
  // Whether there was a fonts image to set them beside; and if there was,
  // how many of the characters a page draws, how many of those no face
  // has, and whether some faces could not be read.
  bool fonts = false;
  std::uint32_t counted = 0;
  std::uint32_t lacking = 0;
  bool facesUnread = false;
};

// The most a line of SayCharacters() is.
inline constexpr std::size_t kMostCharactersSaid = 160;

// "characters: 158 in 9 rows." where there is no fonts image, and with
// one "characters: 158 in 9 rows; 150 drawn, 2 of them in no face of the
// fonts.", with "and more with no room" after the rows where not every
// character was kept and "whose faces were not all read" after the fonts
// where some could not be: made in `room`, and given.
std::string_view SayCharacters(const CharactersFound& found, std::span<char, kMostCharactersSaid> room) noexcept;

// The characters the reader draws of its own, whatever a book's text is:
// Basic Latin, which a list's markers and the numbers of pages are made
// of; the hyphen a line that ends inside a word is shown with, U+2010
// (where a face has none, U+002D); the disc, circle and square that stand
// before an item of a list; and U+FFFD, drawn for bytes that are not
// UTF-8. Each as its first and last character.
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
