#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "epub/character_set.h"

namespace bn::layout {

// Finds the characters of a book that no face of a fonts image has. A page
// shows each of them as a face's glyph for a missing character. The import
// check reports how many there are (docs/import-check.md).
//
// A book's chapters record the characters of their text in an
// epub::CharacterSet. FontCoverage counts only the characters that a page draws
// (Counts()). A character that any face of the image has is not missing,
// whatever the face's role, style, or size.
//
// Call Begin(), and then Step() until it returns false. One step examines one
// row of the set, which has 256 characters, in one face. FontCoverage holds one
// face at a time (draw::FontImage::Hold()), and releases all of the image's
// faces after each, so do not hold other faces of the image during the work.
//
// Used by one task.
class FontCoverage {
 public:
  // Begins the work. Step() then removes the characters that a page does not
  // draw from `set`, and the characters that `fonts` has. `set` and `fonts`
  // must outlast the work. If `fonts` is not open, every character is missing.
  void Begin(epub::CharacterSet& set, draw::FontImage& fonts) noexcept;

  // Does the next step. Returns false once the work is done.
  [[nodiscard]] bool Step() noexcept;

  // Once the work is done, Counted() returns how many of the characters a page
  // draws, and Lacking() returns how many of those no face has. The set then
  // contains only the characters that no face has.
  std::uint32_t Counted() const noexcept { return counted_; }
  std::uint32_t Lacking() const noexcept { return lacking_; }
  // Returns whether FontImage::Hold() failed for a face. If so, Lacking() may
  // include characters that this face has.
  bool FacesUnread() const noexcept { return facesUnread_ != 0; }

  // Returns whether a page draws a character. A page does not draw control
  // characters, such as a line end or a tab, or the characters that
  // FaceMeasure::Drawn() excludes, such as a soft hyphen.
  static bool Counts(std::uint32_t codePoint) noexcept;

 private:
  epub::CharacterSet* set_ = nullptr;
  draw::FontImage* fonts_ = nullptr;
  // The face that Step() searches, which is held.
  std::size_t faceIndex_ = 0;
  draw::Face face_;
  // Whether Step() has removed the characters that a page does not draw from
  // every row. It does this before it searches the first face.
  bool sifted_ = false;
  std::size_t row_ = 0;
  bool done_ = true;
  std::uint32_t counted_ = 0;
  std::uint32_t lacking_ = 0;
  std::uint32_t facesUnread_ = 0;
};

// A summary of a book's characters, which the import check and `bn-bundle
// figures` report.
struct CharactersFound {
  // The number of characters that the chapters use, the number of rows of 256
  // that they are in, and whether the chapters and the set had room for all of
  // them.
  std::uint32_t count = 0;
  std::size_t rows = 0;
  bool whole = true;
  // Whether FontCoverage compared the characters with a fonts image, and if so,
  // its results.
  bool fonts = false;
  std::uint32_t counted = 0;
  std::uint32_t lacking = 0;
  bool facesUnread = false;
};

// The size of the buffer that SayCharacters() needs.
inline constexpr std::size_t kMostCharactersSaid = 160;

// Writes the summary as one line of text to `room`, and returns it. For
// example, "characters: 158 in 9 rows.", or with a fonts image, "characters:
// 158 in 9 rows; 150 drawn, 2 of them in no face of the fonts."
std::string_view SayCharacters(const CharactersFound& found, std::span<char, kMostCharactersSaid> room) noexcept;

// A range of characters, from `first` to `last`.
struct CharacterRun {
  std::uint32_t first = 0;
  std::uint32_t last = 0;
};
// The characters that the firmware draws even if a book's text does not have
// them: Basic Latin, for list markers and page numbers; U+2010, the hyphen at
// the end of a line; the disc, the square, and the circle that mark the items
// of a list; and U+FFFD, for bytes that are not valid UTF-8.
inline constexpr std::array<CharacterRun, 6> kReaderCharacters = {{{.first = 0x0020, .last = 0x007E},
                                                                   {.first = 0x2010, .last = 0x2010},
                                                                   {.first = 0x2022, .last = 0x2022},
                                                                   {.first = 0x25AA, .last = 0x25AA},
                                                                   {.first = 0x25E6, .last = 0x25E6},
                                                                   {.first = 0xFFFD, .last = 0xFFFD}}};

}  // namespace bn::layout
