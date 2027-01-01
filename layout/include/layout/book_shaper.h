#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "layout/file_capital.h"

namespace bn::layout {

// A glyph of a shaped word, in the order in which the word's glyphs are drawn.
struct ShapedGlyph {
  draw::Glyph glyph;
  // The pen position, in pixels right of the word's start and above its
  // baseline.
  std::int32_t x = 0;
  std::int32_t y = 0;
  std::uint16_t cluster = 0;  // The byte of the word at which the glyph's characters begin.
  std::int32_t advance = 0;   // Where the glyph ends, in whole pixels from the word's start.
};

// A word in a font of the shaper.
struct ShapedWord {
  std::uint16_t pixels = 0;  // Its width.
  // Its glyphs, if the caller requested them and the shaper had enough memory.
  std::span<const ShapedGlyph> ink;
  bool ready = false;  // False if the shaper declined the word.
};

// Shapes the words of a book that the reading faces cannot or should not draw:
// words in other scripts, and words for which the book has a font
// (docs/fonts.md, Embedded fonts in the book viewer). fonts::BookFonts
// implements it. Used by one task.
class BookShaper {
 public:
  // Opens the fonts of the book at `path`: call StepOpen() until it returns
  // false. An empty path closes the fonts and releases their memory.
  virtual void OpenBook(std::string_view path) noexcept = 0;
  virtual bool Opening() const noexcept = 0;
  virtual bool StepOpen() noexcept = 0;
  // Returns whether fonts of the book or the card are open.
  virtual bool Active() const noexcept = 0;
  // Returns a value that identifies the built-in script fonts and the optional
  // file for Chinese, Japanese, and Korean, or 0 if the device has neither.
  virtual std::uint32_t ScriptChecksum() const noexcept = 0;
  bool Available() const noexcept { return Active() || ScriptChecksum() != 0; }
  // Measures or draws a drop cap. Returns false if it declines the capital.
  // To measure it, the shaper uses the book's font for `family`
  // (epub::CssFamilyKey()) or a font for the capital's script, and records the
  // font in FileCapital::external. To draw it, the shaper uses that font.
  virtual bool CapitalWork(CapitalJob& job, std::uint32_t family) noexcept = 0;
  // Returns the value to pass to Shape() for a run whose style names the family
  // `key`, or 0 if the book has no font for it. `body` is whether the run's
  // ordinary text must stay in the reader's typeface. If so, the book's font
  // may draw only words in scripts that the typeface lacks.
  virtual std::uint32_t Select(std::uint32_t key, bool body) const noexcept = 0;
  // Measures `text`, a word or a part of a word, and returns its glyphs if
  // `draw` is true. `face` and `pixels` are the style and size of the run. If
  // the shaper declines the word, draw it in the run's ordinary face. The span
  // of glyphs is valid until the next call, and their bitmaps until the viewer
  // clears the page.
  virtual ShapedWord Shape(std::string_view text, std::uint32_t family, draw::FaceId face, std::uint16_t pixels,
                           bool draw) noexcept = 0;

  // A word, or the spaces between two words, in one style. Its bytes are in the
  // order of the text, not of the page.
  struct Fragment {
    std::string_view text;
    std::uint16_t style;
    std::uint8_t marks;  // LinePlacer::kMarks.
  };
  // Returns the fragments of a label on a screen, in their order on the screen.
  // Draw a fragment whose style is not 0 with Shape(), and any other fragment
  // in the interface face. Returns nothing if no part of the label needs the
  // shaper, or if the shaper cannot handle the label, for example while it
  // opens a book.
  virtual std::span<const Fragment> InterfaceLine(std::string_view text) noexcept = 0;
  // Collect the text of a line: call BeginLine(), Append() for each piece, and
  // then FinishLine(). FinishLine() returns the fragments in their order on the
  // page, or in the order of the text if `reorder` is false. Append() returns
  // false, and adds nothing, if its buffers are full. InterfaceLine() uses the
  // same buffers, so do not call it while you collect a line.
  virtual void BeginLine(bool rightToLeft) noexcept = 0;
  virtual bool Append(Fragment fragment) noexcept = 0;
  virtual std::span<const Fragment> FinishLine(bool reorder) noexcept = 0;

 protected:
  ~BookShaper() = default;
};
}  // namespace bn::layout
