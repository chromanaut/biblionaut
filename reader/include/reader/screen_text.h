#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "draw/font.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/hyphenator.h"
#include "layout/line_placer.h"
#include "layout/paragraph_setter.h"
#include "reader/glyph_panel.h"

namespace bn::reader {

// Measures and places the text of the reader's own screens, such as a menu's
// labels and a note's lines, in a glyph panel (reader/glyph_panel.h). A
// screen's text is in the faces of the fonts image, laid out by the face
// setting and the line placer that lay out a book's, with none of a book's
// styles.
//
// The text is in the image's sans (kTypeface), whatever the reader reads in, so
// that it does not look like a book's, and in the reader's typeface where the
// image has no sans. It is regular or bold, upright or italic, at any of the
// sizes that the fonts image has. A sample of a book's text and the lines around a book's page are
// in the reader's typeface instead (ReadingStyle(), SmallestReadingStyle()).
//
// A line of text goes in a room, from the room's left edge, from its right
// edge, or centered in it. A line too long for its room begins at the room's
// left edge, and is cut off where its next glyph would cross the right edge
// (Place()), or cut short at a character and ended with an ellipsis
// (PlaceShortened()). Text can also be broken into lines at its spaces, with
// as many words on a line as fit in the room (PlaceLines()). A word too long
// for a line by itself is cut off where its next glyph would cross the right
// edge.
//
// A sample of a book's text is laid out as a book's page has it instead
// (PlaceParagraph()): by the paragraph setter that lays out pages, which breaks
// words and lines as it does there, and with its lines aligned as the reader
// chose.
//
// How wide a text is counts its glyphs' pictures from its first glyph's pen: a
// text ends where its last picture does, so that a text placed from the right
// edge touches it.
//
// Each call does its work at once. A call that places a line looks up each
// of the line's glyphs a fixed number of times; PlaceLines() and CountLines()
// measure a line again for each word on it; and PlaceShortened() measures a
// text that does not fit at most ten times.
//
// Used by one task.
class ScreenText final : private layout::GlyphSink, private layout::TextLineSink {
 public:
  enum class Weight : std::uint8_t { kRegular, kBold };
  enum class Slant : std::uint8_t { kUpright, kItalic };
  enum class Align : std::uint8_t { kLeft, kCenter, kRight };

  // How text looks: the measure's number for its face (layout/face_setting.h),
  // how high its lines are, and how far the baseline is below a line's top.
  // It holds until the setting gives the number to another face, so a screen
  // asks for its styles each time it is drawn.
  struct Style {
    std::uint16_t number = 0;
    std::int32_t lineHeight = 1;
    std::int32_t baseline = 0;
  };

  // The part of the page that a line may take: from `left` up to but not
  // including `right`, in the page's pixels.
  struct Room {
    std::int32_t left = 0;
    std::int32_t right = 0;

    // The part of this room clear of both rounded corners in the given band.
    Room InBand(const GlyphPanel& panel, std::int32_t top, std::int32_t height) const noexcept;
    // The widest part of this room around the middle of a page `pageWidth`
    // wide, in which text is centered on the page.
    Room Middle(std::int32_t pageWidth) const noexcept;
  };

  // What lays out a paragraph as a page has it: the setter that lays out pages,
  // which must have no paragraph under way, and what breaks the words of the
  // text's language, or null. With no setter, as while the viewer has given up
  // the memory that it lays out pages in, a paragraph has plain lines.
  struct PageSetter {
    layout::ParagraphSetter* setter = nullptr;
    layout::Hyphenator* hyphenator = nullptr;
  };

  // The typeface of a screen's own text.
  static constexpr draw::FamilyId kTypeface{draw::FaceRole::kSans};
  // The most bytes of a text that PlaceShortened() reads; it shortens a
  // longer text whether or not it fits.
  static constexpr std::size_t kMostShortenedBytes = 160;

  // `setting` lays out text as the screen reads it, in the faces that
  // `measure` measures; both must outlast this object.
  ScreenText(layout::FaceSetting& setting, layout::FaceMeasure& measure) noexcept;

  // The style of a screen's own text at the size nearest `size` pixels that the
  // fonts image has. It is upright where the image has no italic.
  Style StyleAt(std::uint16_t size, Weight weight, Slant slant = Slant::kUpright) noexcept;
  // The style of text in the serif or the sans as the reader chose, whatever
  // typeface the open book's body is in, at the size that the reader chose and
  // in the image's smallest size.
  Style ReadingStyle() noexcept { return ReadingStyleAt(setting_.Size()); }
  Style SmallestReadingStyle() noexcept;

  // How wide `text` is in `style`, in pixels.
  std::int32_t Width(std::string_view text, const Style& style) noexcept;

  // Places `text` as one line in `room`, with the line's top at `top`, cutting
  // it off where it does not fit. Returns where the text is across the page:
  // from its first glyph's pen to the end of its last glyph, even if that one
  // was cut off.
  Room Place(GlyphPanel& panel, std::string_view text, const Style& style, Room room, std::int32_t top,
             Align align = Align::kLeft) noexcept;
  // The same, but a text that does not fit is cut short at a character, loses
  // the spaces before the cut, and ends with an ellipsis. Places nothing where
  // not even the ellipsis fits.
  void PlaceShortened(GlyphPanel& panel, std::string_view text, const Style& style, Room room, std::int32_t top,
                      Align align = Align::kLeft) noexcept;
  // Places `text` broken into lines, each in `room`, the first line's top at
  // `top` and each line under the one before: as many lines as end at `bottom`
  // or above it. Each line fits around the corners. Returns how many it placed.
  std::int32_t PlaceLines(GlyphPanel& panel, std::string_view text, const Style& style, Room room, std::int32_t top,
                          std::int32_t bottom, Align align = Align::kLeft) noexcept;
  // Places `text` as a page of a book would have it, at the size, in the
  // typeface and with the alignment that the reader chose, where the book says
  // nothing of any of them. The setter uses one width inside `room` that
  // clears the corners for all complete lines between `top` and `bottom`.
  void PlaceParagraph(GlyphPanel& panel, std::string_view text, const PageSetter& page, Room room, std::int32_t top,
                      std::int32_t bottom) noexcept;
  // How many lines fit the given width, ignoring height and corners.
  std::int32_t CountLines(std::string_view text, const Style& style, Room room) noexcept;

 private:
  Style ReadingStyleAt(std::uint16_t size) noexcept;
  // Where the line of `text` that begins at `at` ends: its first word,
  // whatever its width, and each word after it that still fits in `width`.
  std::size_t LineEnd(std::string_view text, std::size_t at, const Style& style, std::int32_t width) noexcept;
  // As much of `text` as fits in `width`: all of it if it fits, and otherwise
  // its longest start that fits with an ellipsis after it (in cut_). Empty
  // where not even the ellipsis fits.
  std::string_view Shortened(std::string_view text, const Style& style, std::int32_t width) noexcept;
  void OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept override;
  void OnStep(const layout::GlyphSink::Step& step) noexcept override;
  // A screen's text has no pictures among its words.
  void OnPicture(std::int32_t /*pen*/, std::uint16_t /*width*/) noexcept override {}
  // Places the next line of the paragraph.
  void OnLine(const layout::TextLine& line) noexcept override;

  layout::FaceSetting& setting_;
  layout::FaceMeasure& measure_;
  layout::LinePlacer placer_;
  // How far right the line's glyphs reach, which OnGlyph() works out; and the
  // panel that it places them in, with the line's baseline and the edge that
  // no glyph passes, or null while it only measures them.
  std::int32_t reach_ = 0;
  GlyphPanel* panel_ = nullptr;
  std::int32_t baseline_ = 0;
  std::int32_t right_ = 0;
  // The paragraph that PlaceParagraph() places: its text and style, the room
  // and the bottom of its lines, the top of the next, and whether they are
  // justified.
  std::string_view paragraph_;
  Style paragraphStyle_;
  Room paragraphRoom_;
  std::int32_t paragraphTop_ = 0;
  std::int32_t paragraphBottom_ = 0;
  bool paragraphJustified_ = false;
  // A shortened text, with its ellipsis.
  std::array<char, kMostShortenedBytes + 3> cut_{};
};

}  // namespace bn::reader
